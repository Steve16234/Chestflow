#include "mod/MyMod.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <dlfcn.h>

#include <pl/Mod.hpp>
#include <pl/ModMenu.hpp>
#include <pl/memory/Signature.hpp>

#include "game/PacketProbe.h"
#include "game/SdkBindings.h"
#include "util/FileLogger.h"

namespace clange_me {
namespace {

// Directory this library was loaded from. dladdr on the registered entry point
// is the one handle the preloader guarantees us, and unlike
// pl::mod::NativeMod::current() it does not depend on an exported symbol.
std::filesystem::path libraryDirectory() {
    Dl_info info{};
    if (dladdr(reinterpret_cast<void *>(&PLGetModRegistration), &info) == 0 || info.dli_fname == nullptr) {
        return {};
    }
    return std::filesystem::path(info.dli_fname).parent_path();
}

// The launcher loads mods from
//   /data/data/<launcher>/cache/native_mods/<minecraft>/mods/<Mod>/libmod.so
// while the directory it presents to the user (and the one holding config/) is
//   /storage/emulated/0/Android/media/<launcher>/minecraft/<minecraft>/mods/<Mod>
// Rebuild the second from the first so the log and the probe dump land next to
// the config the launcher actually reads.
std::filesystem::path resolveModRoot() {
    const auto libDir = libraryDirectory();
    if (libDir.empty()) {
        return std::filesystem::current_path();
    }

    const std::string plain = libDir.generic_string();
    constexpr std::string_view cacheMarker{"/cache/native_mods/"};
    constexpr std::string_view dataRoot{"/data/data/"};

    const auto markerPos = plain.find(cacheMarker);
    if (markerPos != std::string::npos && plain.rfind(dataRoot, 0) == 0) {
        const auto launcher = plain.substr(dataRoot.size(), plain.find('/', dataRoot.size()) - dataRoot.size());
        const auto rest = plain.substr(markerPos + cacheMarker.size());
        const auto candidate = std::filesystem::path{"/storage/emulated/0/Android/media/" + launcher +
                                                     "/minecraft/" + rest};
        std::error_code ec;
        if (std::filesystem::exists(candidate / "config", ec)) {
            return candidate;
        }
        if (std::filesystem::exists(candidate, ec)) {
            return candidate;
        }
    }
    return libDir;
}

// Written to rules.json when the file is missing or unparseable. Deliberately
// conservative: merge into the open chest, no rules, so a first run can never
// move anything the player did not ask for.
chestflow::core::Json defaultRulesJson() {
    chestflow::core::Json rules = chestflow::core::Json::object();
    rules["strategy"] = "collect_shared";
    rules["source_mode"] = "all_nearby";
    rules["destination_mode"] = "current_only";
    rules["include_current_container"] = true;
    rules["include_barrels"] = false;
    rules["include_shulker_boxes"] = false;
    rules["respect_whitelist"] = true;
    rules["max_moves"] = 200;
    rules["sort_keys"] = {"item_id"};
    rules["rules"] = chestflow::core::Json::array();
    return rules;
}

// Every line goes to logcat AND to a file inside the mod's storage directory,
// so logs can be read without adb. Initialised in load() once the data dir is
// known. The probe shares the same file.
chestflow::FileLogger &modLog() {
    static chestflow::FileLogger logger;
    return logger;
}

} // namespace

ClangeMeMod &ClangeMeMod::instance() {
    static ClangeMeMod instance;
    return instance;
}

ClangeMeMod::ClangeMeMod() : mModRoot(resolveModRoot()) {}

bool ClangeMeMod::load() {
    // Bring-up breadcrumb. Until the file sink is initialised logcat is the only
    // output, and this line is what distinguishes "the mod was never loaded"
    // from "it loaded but could not write its log".
    modLog().info("load() entered; modRoot={} dataDir={} configDir={}", modRoot().string(),
                  dataDir().string(), configDir().string());

    std::error_code ec;
    std::filesystem::create_directories(configDir(), ec);
    if (ec) {
        modLog().error("Failed to create config directory {}: {}", configDir().string(), ec.message());
        return false;
    }
    // The data directory is optional now: the log no longer depends on it, so a
    // launcher build that does not expose <mod>/data must not stop the mod.
    std::error_code dataEc;
    std::filesystem::create_directories(dataDir(), dataEc);
    if (dataEc) {
        modLog().warn("Could not create data directory {}: {}", dataDir().string(), dataEc.message());
    }

    // Log next to config/ instead of inside data/. That directory is created by
    // the launcher when the mod is installed, so the file is always somewhere
    // the user can reach without adb.
    const auto logFile = configDir() / "chestflow.log";
    modLog().init(displayName(), logFile);
    chestflow::probe::initLogFile(logFile);
    modLog().info("Log file: {}", logFile.string());
    // Which SDK entry points this launcher actually exports. A "MISSING" here is
    // not fatal: only the matching feature is unavailable.
    modLog().info("SDK bindings: {}", std::string{chestflow::sdk::availabilityReport()});

    // Explicit path: the SDK's default would ask NativeMod::current(), which the
    // launcher does not export (see PL_CONFIG_NO_RUNTIME in CMakeLists).
    mConfigFile.emplace(ModConfig{}, configDir() / "config.json");
    if (!mConfigFile->load()) {
        modLog().warn("Failed to load typed config");
        return false;
    }
    mConfig = mConfigFile->value();
    loadVersionProfile();
    reloadSettings();
    modLog().info("Loaded (version {}, enabled={})", mConfig.version, mConfig.enabled);
    return true;
}

bool ClangeMeMod::enable() {
    modLog().debug("Enabling chest sorter...");
    if (!mConfig.enabled) {
        modLog().info("Chest sorter disabled by config");
        return true;
    }

    reloadSettings();

    // The HUD button is what the user taps to sort. Register it first so a
    // container opened immediately after can show it.
    if (!mConfig.enableModMenu) {
        modLog().info("Mod Menu registration disabled (enableModMenu=false); no HUD button");
    } else if (!registerUi()) {
        modLog().warn("Mod Menu UI registration failed; button will not be available");
    }

    // Container open/close is the only way the mod learns that a chest is on
    // screen. Required for the button visibility, so installed regardless of
    // the debug probe switch. The callback runs on the game thread and only
    // flips an atomic + re-registers the button.
    chestflow::probe::setContainerStateCallback(&ClangeMeMod::onContainerState, nullptr);
    const auto dumpPath = configDir() /
                          (mConfig.probeDumpFile.empty() ? "packet_probe.log" : mConfig.probeDumpFile);
    const auto openSignature = mProfile.signature("containerOpen").value_or(std::string{});
    const auto openRva = mProfile.rva("containerOpen").value_or(0);
    if (!chestflow::probe::installContainerOpenProbe(dumpPath, openSignature, openRva)) {
        modLog().warn("ContainerOpen probe not installed (no containerOpen address for this version)");
    }
    const auto closeSignature = mProfile.signature("containerClose").value_or(std::string{});
    const auto closeRva = mProfile.rva("containerClose").value_or(0);
    if (!chestflow::probe::installContainerCloseProbe(dumpPath, closeSignature, closeRva)) {
        modLog().warn("ContainerClose probe not installed (no containerClose address for this version)");
    }

    if (mConfig.enablePacketProbe) {
        // Debug probes: addresses come from the version profile only. Using a
        // hardcoded RVA from a different build would hook unrelated code.
        const auto sendSignature = mProfile.signature("sendRequest").value_or(std::string{});
        const auto sendRva = mProfile.rva("sendRequest").value_or(0);
        if (!chestflow::probe::installSendProbe(dumpPath, sendSignature, sendRva)) {
            modLog().warn("Send probe not installed (no sendRequest address for this version)");
        }
        const auto responseSignature = mProfile.signature("responseHandler").value_or(std::string{});
        const auto responseRva = mProfile.rva("responseHandler").value_or(0);
        if (!chestflow::probe::installResponseProbe(dumpPath, responseSignature, responseRva)) {
            modLog().warn("Response probe not installed (no responseHandler address for this version)");
        }
        // addRequestAction: reuse the client's own append-action entry point.
        chestflow::probe::AddRequestActionShape addRequestShape;
        addRequestShape.pendingRequestOffset = mProfile.offset("pendingRequest").value_or(-1);
        addRequestShape.clientRequestIdOffset = mProfile.offset("clientRequestId").value_or(-1);
        addRequestShape.actionTypeOffset = mProfile.offset("actionType").value_or(-1);
        addRequestShape.amountFlagOffset = mProfile.offset("amountFlag").value_or(-1);
        addRequestShape.amountOffset = mProfile.offset("amount").value_or(-1);
        addRequestShape.descriptorOffset = mProfile.offset("descriptor").value_or(-1);
        addRequestShape.descriptorNetIdFlagOffset = mProfile.offset("descriptorNetIdFlag").value_or(-1);
        addRequestShape.descriptorNetIdOffset = mProfile.offset("descriptorNetId").value_or(-1);
        addRequestShape.slotOffset = mProfile.offset("slot").value_or(-1);
        addRequestShape.netIdVariantOffset = mProfile.offset("netIdVariant").value_or(-1);
        addRequestShape.secondDescriptorFlagOffset = mProfile.offset("secondDescriptorFlag").value_or(-1);
        const auto addRequestSignature = mProfile.signature("addRequestAction").value_or(std::string{});
        const auto addRequestRva = mProfile.rva("addRequestAction").value_or(0);
        if (!chestflow::probe::installAddRequestActionProbe(dumpPath, addRequestSignature, addRequestRva,
                                                             addRequestShape)) {
            modLog().warn("addRequestAction probe not installed (no address for this version)");
        }
        // _endRequest: the other end of the same request.
        const auto endRequestSignature = mProfile.signature("endRequest").value_or(std::string{});
        const auto endRequestRva = mProfile.rva("endRequest").value_or(0);
        if (!chestflow::probe::installEndRequestProbe(dumpPath, endRequestSignature, endRequestRva,
                                                       addRequestShape)) {
            modLog().warn("endRequest probe not installed (no address for this version)");
        }
    }
    return true;
}

bool ClangeMeMod::disable() {
    modLog().debug("Disabling chest sorter...");
    unregisterUi();
    chestflow::probe::removeAll();
    return true;
}

bool ClangeMeMod::unload() {
    modLog().debug("Unloading chest sorter...");
    unregisterUi();
    chestflow::probe::removeAll();
    mConfigFile.reset();
    return true;
}

void ClangeMeMod::setContainerOpen(bool open) {
    const bool previous = mContainerOpen.exchange(open);
    if (previous != open) {
        modLog().debug("Container {}; button {}", open ? "opened" : "closed", open ? "shown" : "hidden");
        refreshButtonVisibility();
    }
}

void ClangeMeMod::onContainerState(bool open, void *userData) {
    (void)userData;
    instance().setContainerOpen(open);
}

bool ClangeMeMod::registerUi() {
    if (!mModuleRegistered.exchange(true)) {
        pl::modmenu::ModuleInfo module;
        module.moduleId = "chestflow.module";
        module.displayName = "Chestflow";
        module.description = "Sort nearby containers into the open chest.";
        module.modId = modId();
        module.defaultEnabled = true;
        module.onToggle = [this](std::string_view, bool) {
            refreshButtonVisibility();
        };
        if (!chestflow::sdk::registerModule(module)) {
            mModuleRegistered = false;
            return false;
        }
    }

    if (!mButtonRegistered.exchange(true)) {
        pl::modmenu::ButtonInfo button;
        button.buttonId = mConfig.buttonId.empty() ? "chestflow.sort" : mConfig.buttonId;
        button.moduleId = "chestflow.module";
        button.displayName = "Sort Nearby Chests";
        button.modId = modId();
        button.label = mConfig.buttonLabel.empty() ? "Sort" : mConfig.buttonLabel;
        button.behavior = pl::modmenu::ButtonBehavior::Click;
        button.defaultVisible = false;
        button.stylePreset = pl::modmenu::ButtonStylePreset::Accent;
        button.onEvent = [this](std::string_view, pl::modmenu::ButtonEvent event, float) {
            if (event == pl::modmenu::ButtonEvent::Click) {
                handleSortClick();
            }
        };
        if (!chestflow::sdk::registerButton(button)) {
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
        chestflow::sdk::unregisterButton(mConfig.buttonId.empty() ? "chestflow.sort" : mConfig.buttonId);
    }
    if (mModuleRegistered.exchange(false)) {
        chestflow::sdk::unregisterModule("chestflow.module");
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
    const std::string buttonId = mConfig.buttonId.empty() ? "chestflow.sort" : mConfig.buttonId;
    chestflow::sdk::unregisterButton(buttonId);

    pl::modmenu::ButtonInfo button;
    button.buttonId = buttonId;
    button.moduleId = "chestflow.module";
    button.displayName = "Sort Nearby Chests";
    button.modId = modId();
    button.label = mConfig.buttonLabel.empty() ? "Sort" : mConfig.buttonLabel;
    button.behavior = pl::modmenu::ButtonBehavior::Click;
    button.defaultVisible = visible;
    button.stylePreset = pl::modmenu::ButtonStylePreset::Accent;
    button.onEvent = [this](std::string_view, pl::modmenu::ButtonEvent event, float) {
        if (event == pl::modmenu::ButtonEvent::Click) {
            handleSortClick();
        }
    };
    chestflow::sdk::registerButton(button);
}

void ClangeMeMod::loadVersionProfile() {
    const auto versionsDir = configDir() / "versions";
    std::string error;

    // Explicit version wins. The profile still has to exist - silently falling
    // back to another version's addresses is exactly how mods crash.
    if (!mConfig.minecraftVersion.empty()) {
        mProfile = chestflow::VersionProfile::load(configDir(),
                                                   mConfig.minecraftVersion, error);
        if (mProfile.empty()) {
            modLog().warn("Version profile: {}", error);
            return;
        }
        modLog().info("Version profile {} loaded from {}", mProfile.version(), versionsDir.string());
        logProfileGaps();
        return;
    }

    // Autodetect: a profile matches when its clientInstance signature actually
    // resolves inside the loaded game module. Byte signatures are
    // version-specific, so a false match is unlikely.
    std::error_code ec;
    std::vector<std::filesystem::path> candidates;
    for (const auto &entry : std::filesystem::directory_iterator(versionsDir, ec)) {
        if (entry.is_regular_file() && entry.path().extension() == ".json") {
            candidates.push_back(entry.path());
        }
    }
    if (ec || candidates.empty()) {
        modLog().warn("No version profiles in {}; set minecraftVersion in config.json", versionsDir.string());
        return;
    }
    std::sort(candidates.begin(), candidates.end());

    for (const auto &path : candidates) {
        std::ifstream stream(path, std::ios::binary);
        if (!stream) {
            continue;
        }

        chestflow::Json parsed;
        try {
            stream >> parsed;
        } catch (const std::exception &ex) {
            modLog().warn("Skipping {}: {}", path.filename().string(), ex.what());
            continue;
        }

        std::string parseError;
        auto candidate = chestflow::VersionProfile::parse(parsed, parseError);
        if (!parseError.empty()) {
            modLog().warn("Skipping {}: {}", path.filename().string(), parseError);
            continue;
        }

        const auto signature = candidate.signature("clientInstance");
        if (!signature) {
            modLog().info("{} has no clientInstance signature; cannot autodetect with it",
                          path.filename().string());
            continue;
        }
        if (chestflow::sdk::resolveSignature(*signature, candidate.moduleName()) == 0) {
            continue;
        }

        mProfile = std::move(candidate);
        modLog().info("Version profile {} autodetected ({})", mProfile.version(),
                      path.filename().string());
        logProfileGaps();
        return;
    }

    modLog().warn("No version profile matched this build; set minecraftVersion in config.json");
}

void ClangeMeMod::logProfileGaps() {
    const auto missingRead = mProfile.missingForRead();
    if (missingRead.empty()) {
        modLog().info("Version profile covers the read path");
    } else {
        modLog().info("Version profile still needs {} value(s) before it can read containers:",
                      missingRead.size());
        for (const auto &name : missingRead) {
            modLog().warn("  missing {}", name);
        }
    }

    const auto missingMove = mProfile.missingForMove();
    if (!missingMove.empty()) {
        modLog().info("Move path still needs {} value(s)", missingMove.size());
    }
}

void ClangeMeMod::reloadSettings() {
    std::lock_guard<std::mutex> lock(mSettingsMutex);

    chestflow::core::Json rules;
    if (mConfig.useRulesFile) {
        const auto path = configDir() / mConfig.rulesFileName;
        std::string error;
        rules = chestflow::core::loadRulesFile(path, error);
        if (!error.empty()) {
            modLog().warn("{}", error);
            rules = defaultRulesJson();
            if (const auto saveError = chestflow::core::saveRulesFile(path, rules);
                !saveError.empty()) {
                modLog().warn("{}", saveError);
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
    mSettings = chestflow::core::settingsFromJson(rules);
    mSettings.maxMoves = std::min(mSettings.maxMoves, std::max(0, mConfig.maxMovesPerClick));

    for (const auto &problem : chestflow::core::validateSettings(mSettings)) {
        modLog().warn("Rules: {}", problem);
    }
}

void ClangeMeMod::handleSortClick() {
    if (mSorting.exchange(true)) {
        modLog().warn("Sort already running");
        return;
    }
    refreshButtonVisibility();
    runSort();
    mSorting = false;
    refreshButtonVisibility();
}

void ClangeMeMod::runSort() {
    if (!mGameBridge || !mGameBridge->available()) {
        modLog().warn("No game adapter installed. The core is ready, but signatures for libminecraftpe.so still need to be implemented.");
        return;
    }

    chestflow::core::SortSettings settings;
    {
        std::lock_guard<std::mutex> lock(mSettingsMutex);
        settings = mSettings;
    }

    chestflow::core::ContainerSnapshot current;
    std::string error;
    if (!mGameBridge->getOpenContainer(current, error)) {
        modLog().warn("Cannot read open container: {}", error);
        return;
    }

    std::vector<chestflow::core::ContainerSnapshot> nearby;
    if (!mGameBridge->scanNearbyContainers(settings.radius, settings.includeBarrels,
                                           settings.includeShulkerBoxes, nearby, error)) {
        modLog().warn("Cannot scan nearby containers: {}", error);
        return;
    }

    const auto plan = chestflow::core::buildPlan(current, nearby, settings);
    modLog().info("{}", plan.summary);
    for (const auto &warning : plan.warnings) {
        modLog().warn("{}", warning);
    }

    if (mConfig.dryRun) {
        modLog().info("Dry run: no container changes applied");
        return;
    }

    int succeeded = 0;
    for (const auto &move : plan.moves) {
        if (!mGameBridge->executeMove(move, error)) {
            modLog().warn("Move failed {}:{} -> {}:{}: {}", move.fromContainerId, move.fromSlot,
                          move.toContainerId, move.toSlot, error);
            break; // Later operations depend on the simulated inventory.
        }
        ++succeeded;
    }
    modLog().info("Applied {} move(s)", succeeded);
}

} // namespace clange_me
