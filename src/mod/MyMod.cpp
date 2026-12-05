#include "mod/MyMod.h"

#include <algorithm>
#include <filesystem>
#include <vector>

#include <pl/Mod.hpp>
#include <pl/ModMenu.hpp>

#include "game/PacketProbe.h"

namespace clange_me {
namespace {

// Written to rules.json when the file is missing or unparseable. Deliberately
// conservative: merge into the open chest, no rules, so a first run can never
// move anything the player did not ask for.
chest_sorter::core::Json defaultRulesJson() {
    chest_sorter::core::Json rules = chest_sorter::core::Json::object();
    rules["strategy"] = "merge_into_current";
    rules["source_mode"] = "all_nearby";
    rules["destination_mode"] = "current_only";
    rules["include_current_container"] = true;
    rules["include_barrels"] = false;
    rules["include_shulker_boxes"] = false;
    rules["respect_whitelist"] = true;
    rules["max_moves"] = 200;
    rules["sort_keys"] = {"item_id"};
    rules["rules"] = chest_sorter::core::Json::array();
    return rules;
}

} // namespace


ClangeMeMod &ClangeMeMod::instance() {
    static ClangeMeMod instance;
    return instance;
}

ClangeMeMod::ClangeMeMod() : mSelf(*ll::mod::NativeMod::current()) {}

bool ClangeMeMod::load() {
    auto &self = getSelf();
    self.getLogger().debug("Loading chest sorter...");

    std::error_code ec;
    std::filesystem::create_directories(self.getDataDir(), ec);
    if (ec) {
        self.getLogger().error("Failed to create data directory {}: {}", self.getDataDir().string(), ec.message());
        return false;
    }
    std::filesystem::create_directories(self.getConfigDir(), ec);
    if (ec) {
        self.getLogger().error("Failed to create config directory {}: {}", self.getConfigDir().string(), ec.message());
        return false;
    }

    mConfigFile.emplace();
    if (!mConfigFile->load()) {
        self.getLogger().warn("Failed to load typed config");
        return false;
    }
    mConfig = mConfigFile->value();
    reloadSettings();
    return true;
}

bool ClangeMeMod::enable() {
    auto &self = getSelf();
    self.getLogger().debug("Enabling chest sorter...");
    if (!mConfig.enabled) {
        self.getLogger().info("Chest sorter disabled by config");
        return true;
    }

    reloadSettings();
    if (!registerUi()) {
        self.getLogger().warn("Mod Menu UI registration failed; button will not be available");
    }
    if (mConfig.enablePacketProbe) {
        // Dump next to the mod's data files so it can be pulled off the device
        // without adb (docs/IMPLEMENTATION_PLAN.md step P1).
        const auto dumpPath = self.getDataDir() /
                              (mConfig.probeDumpFile.empty() ? "packet_probe.log" : mConfig.probeDumpFile);
        if (!chest_sorter::probe::installSendProbe(dumpPath)) {
            self.getLogger().warn("Send probe could not be installed");
        }
        // The response probe tells us whether the local server accepted a
        // request, which is the acceptance criterion for the move path.
        if (!chest_sorter::probe::installResponseProbe(dumpPath)) {
            self.getLogger().warn("Response probe could not be installed");
        }
    }
    return true;
}

bool ClangeMeMod::disable() {
    getSelf().getLogger().debug("Disabling chest sorter...");
    unregisterUi();
    chest_sorter::probe::removeAll();
    return true;
}

bool ClangeMeMod::unload() {
    getSelf().getLogger().debug("Unloading chest sorter...");
    unregisterUi();
    chest_sorter::probe::removeAll();
    mConfigFile.reset();
    return true;
}

void ClangeMeMod::setContainerOpen(bool open) {
    const bool previous = mContainerOpen.exchange(open);
    if (previous != open) {
        refreshButtonVisibility();
    }
}

bool ClangeMeMod::registerUi() {
    auto &self = getSelf();

    if (!mModuleRegistered.exchange(true)) {
        pl::modmenu::ModuleInfo module;
        module.moduleId = "chest_sorter.module";
        module.displayName = "Chestflow";
        module.description = "Sort nearby containers into the open chest.";
        module.modId = self.getId();
        module.defaultEnabled = true;
        module.onToggle = [this](std::string_view, bool) {
            refreshButtonVisibility();
        };
        if (!pl::modmenu::registerModule(module)) {
            mModuleRegistered = false;
            return false;
        }
    }

    if (!mButtonRegistered.exchange(true)) {
        pl::modmenu::ButtonInfo button;
        button.buttonId = mConfig.buttonId.empty() ? "chest_sorter.sort" : mConfig.buttonId;
        button.moduleId = "chest_sorter.module";
        button.displayName = "Sort Nearby Chests";
        button.modId = self.getId();
        button.label = mConfig.buttonLabel.empty() ? "Sort" : mConfig.buttonLabel;
        button.behavior = pl::modmenu::ButtonBehavior::Click;
        button.defaultVisible = false;
        button.stylePreset = pl::modmenu::ButtonStylePreset::Accent;
        button.onEvent = [this](std::string_view, pl::modmenu::ButtonEvent event, float) {
            if (event == pl::modmenu::ButtonEvent::Click) {
                handleSortClick();
            }
        };
        if (!pl::modmenu::registerButton(button)) {
            mButtonRegistered = false;
            return false;
        }
    }

    refreshButtonVisibility();
    return true;
}

void ClangeMeMod::unregisterUi() {
    std::lock_guard<std::mutex> lock(mUiMutex);
    if (mButtonRegistered.exchange(false)) {
        pl::modmenu::unregisterButton(mConfig.buttonId.empty() ? "chest_sorter.sort" : mConfig.buttonId);
    }
    if (mModuleRegistered.exchange(false)) {
        pl::modmenu::unregisterModule("chest_sorter.module");
    }
}

void ClangeMeMod::refreshButtonVisibility() {
    const bool visible = mConfig.enabled && mContainerOpen.load();
    // The SDK has no runtime show/hide call. Re-registering the button with
    // defaultVisible toggles visibility after a UI refresh. Do not do it
    // while a sort is running, to avoid reentrant callbacks.
    if (mSorting.load() || !mButtonRegistered.load()) {
        return;
    }
    std::lock_guard<std::mutex> lock(mUiMutex);
    const std::string buttonId = mConfig.buttonId.empty() ? "chest_sorter.sort" : mConfig.buttonId;
    pl::modmenu::unregisterButton(buttonId);

    pl::modmenu::ButtonInfo button;
    button.buttonId = buttonId;
    button.moduleId = "chest_sorter.module";
    button.displayName = "Sort Nearby Chests";
    button.modId = getSelf().getId();
    button.label = mConfig.buttonLabel.empty() ? "Sort" : mConfig.buttonLabel;
    button.behavior = pl::modmenu::ButtonBehavior::Click;
    button.defaultVisible = visible;
    button.stylePreset = pl::modmenu::ButtonStylePreset::Accent;
    button.onEvent = [this](std::string_view, pl::modmenu::ButtonEvent event, float) {
        if (event == pl::modmenu::ButtonEvent::Click) {
            handleSortClick();
        }
    };
    pl::modmenu::registerButton(button);
}

void ClangeMeMod::reloadSettings() {
    std::lock_guard<std::mutex> lock(mSettingsMutex);
    auto &logger = getSelf().getLogger();

    chest_sorter::core::Json rules;
    if (mConfig.useRulesFile) {
        const auto path = getSelf().getConfigDir() / mConfig.rulesFileName;
        std::string error;
        rules = chest_sorter::core::loadRulesFile(path, error);
        if (!error.empty()) {
            logger.warn("{}", error);
            rules = defaultRulesJson();
            if (const auto saveError = chest_sorter::core::saveRulesFile(path, rules);
                !saveError.empty()) {
                logger.warn("{}", saveError);
            }
        }
    } else {
        rules = defaultRulesJson();
    }

    // config.json wins for these knobs: they are exposed in the launcher's
    // settings UI, so a value set there must not be silently overridden by a
    // stale rules.json.
    rules["radius"] = mConfig.radius;
    rules["include_barrels"] = mConfig.includeBarrels;
    rules["include_shulker_boxes"] = mConfig.includeShulkerBoxes;
    rules["respect_whitelist"] = mConfig.respectWhitelist;
    mSettings = chest_sorter::core::settingsFromJson(rules);
    mSettings.maxMoves = std::min(mSettings.maxMoves, std::max(0, mConfig.maxMovesPerClick));

    for (const auto &problem : chest_sorter::core::validateSettings(mSettings)) {
        logger.warn("Rules: {}", problem);
    }
}

void ClangeMeMod::handleSortClick() {
    if (mSorting.exchange(true)) {
        getSelf().getLogger().warn("Sort already running");
        return;
    }
    refreshButtonVisibility();
    runSort();
    mSorting = false;
    refreshButtonVisibility();
}

void ClangeMeMod::runSort() {
    auto &logger = getSelf().getLogger();
    if (!mGameBridge || !mGameBridge->available()) {
        logger.warn("No game adapter installed. The core is ready, but signatures for libminecraftpe.so still need to be implemented.");
        return;
    }

    chest_sorter::core::SortSettings settings;
    {
        std::lock_guard<std::mutex> lock(mSettingsMutex);
        settings = mSettings;
    }

    chest_sorter::core::ContainerSnapshot current;
    std::string error;
    if (!mGameBridge->getOpenContainer(current, error)) {
        logger.warn("Cannot read open container: {}", error);
        return;
    }

    std::vector<chest_sorter::core::ContainerSnapshot> nearby;
    if (!mGameBridge->scanNearbyContainers(settings.radius, settings.includeBarrels,
                                           settings.includeShulkerBoxes, nearby, error)) {
        logger.warn("Cannot scan nearby containers: {}", error);
        return;
    }

    const auto plan = chest_sorter::core::buildPlan(current, nearby, settings);
    logger.info("{}", plan.summary);
    for (const auto &warning : plan.warnings) {
        logger.warn("{}", warning);
    }

    if (mConfig.dryRun) {
        logger.info("Dry run: no container changes applied");
        return;
    }

    int succeeded = 0;
    for (const auto &move : plan.moves) {
        if (!mGameBridge->executeMove(move, error)) {
            logger.warn("Move failed {}:{} -> {}:{}: {}", move.fromContainerId, move.fromSlot,
                        move.toContainerId, move.toSlot, error);
            continue;
        }
        ++succeeded;
    }
    logger.info("Applied {} move(s)", succeeded);
}

} // namespace clange_me
