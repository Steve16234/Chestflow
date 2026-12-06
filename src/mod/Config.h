#pragma once

#include <string>
#include <string_view>

#include <pl/Config.hpp>

namespace clange_me {

// Reflected config (boost::pfr + magic_enum): field names below are the JSON
// keys, so renaming one is a breaking config change. Bump `version` whenever a
// field is added or removed; ConfigFile rewrites the file when it differs.
struct ModConfig {
    int version = 5;
    bool enabled = true;
    bool dryRun = false;

    // Which config/versions/<name>.json to load. Empty = autodetect by trying
    // each profile's signatures against the loaded libminecraftpe.so.
    // All game addresses live in that profile, not here, because they change
    // with every Minecraft update.
    std::string minecraftVersion;

    std::string buttonLabel = "Chest Sort";
    std::string buttonId = "chestflow.sort";
    std::string moduleId = "chestflow.module";

    float radius = 6.0f;
    bool includeBarrels = false;
    bool includeShulkerBoxes = false;
    bool respectWhitelist = true;
    int maxMovesPerClick = 200;

    bool useRulesFile = true;
    std::string rulesFileName = "rules.json";

    // Dev / bring-up switches.
    bool enablePacketProbe = false;
    std::string probeDumpFile = "packet_probe.log";

    // HUD button / Mod Menu registration. Off by default: the sorter does not
    // need the overlay to work, and on some launcher builds
    // pl::modmenu::registerModule faults inside libpreloader (SIGSEGV at 0x10
    // from the Mod Menu bridge). Turn it on only once the bridge is verified
    // against the installed launcher.
    bool enableModMenu = false;
};

nlohmann::ordered_json makeDefaultConfigJson();
nlohmann::ordered_json makeConfigSchemaJson();

} // namespace clange_me

template <> struct pl::config::Schema<clange_me::ModConfig> {
    static constexpr std::string_view title = "Chestflow Config";
    static constexpr std::string_view description =
        "Overlay button, sorting rules and game-adapter settings for nearby chest sorting.";

    static constexpr FieldSchema field(std::string_view name) {
        if (name == "version") return {.title = "Version", .readOnly = true};
        if (name == "enabled") return {.title = "Enabled", .description = "Master switch."};
        if (name == "dryRun") return {.title = "Dry Run", .description = "Log the plan without changing containers."};

        if (name == "buttonLabel") return {.title = "Button Label", .description = "Text shown on the overlay button."};
        if (name == "buttonId") return {.title = "Button ID", .description = "Unique Mod Menu button id."};
        if (name == "moduleId") return {.title = "Module ID", .description = "Unique Mod Menu module id."};

        if (name == "radius") return {.title = "Radius", .description = "Search radius in blocks.", .minimum = 1.0, .maximum = 64.0};
        if (name == "includeBarrels") return {.title = "Include Barrels"};
        if (name == "includeShulkerBoxes") return {.title = "Include Shulker Boxes"};
        if (name == "respectWhitelist") return {.title = "Respect Whitelist", .description = "Skip containers the adapter marks as not whitelisted."};
        if (name == "maxMovesPerClick") return {.title = "Max Moves Per Click", .minimum = 1, .maximum = 1000};

        if (name == "useRulesFile") return {.title = "Use Rules File", .description = "Read sorting rules from rulesFileName next to this config."};
        if (name == "rulesFileName") return {.title = "Rules File Name"};

        if (name == "enablePacketProbe") return {.title = "Enable Packet Probe", .description = "Dev only: hook the ItemStackRequest sender and dump arguments."};
        if (name == "probeDumpFile") return {.title = "Probe Dump File", .description = "Probe output file, relative to the mod data directory."};
        if (name == "enableModMenu") return {.title = "Enable Mod Menu UI", .description = "Register the HUD button. Leave off if the launcher's Mod Menu bridge faults on registration."};

        if (name == "minecraftVersion") return {.title = "Minecraft Version", .description = "Which versions/<name>.json to load. Empty = autodetect from signatures."};
        return {};
    }
};
