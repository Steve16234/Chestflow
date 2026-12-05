#pragma once

#include <string>
#include <string_view>

#include <pl/Config.hpp>

namespace clange_me {

// Reflected config (boost::pfr + magic_enum): field names below are the JSON
// keys, so renaming one is a breaking config change. Bump `version` whenever a
// field is added or removed; ConfigFile rewrites the file when it differs.
struct ModConfig {
    int version = 3;
    bool enabled = true;
    bool dryRun = false;

    std::string buttonLabel = "Chest Sort";
    std::string buttonId = "chest_sorter.sort";
    std::string moduleId = "chest_sorter.module";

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

    // libminecraftpe.so signatures for the game adapter. Empty means "not
    // reverse engineered yet"; the adapter then refuses to install.
    std::string currentContainerSignature;
    std::string nearbyContainersSignature;
    std::string moveItemSignature;
    std::string itemIdSignature;
    std::string displayNameSignature;
    std::string colorSignature;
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

        if (name == "currentContainerSignature") return {.title = "Current Container Signature", .description = "Signature of the function that returns the open container."};
        if (name == "nearbyContainersSignature") return {.title = "Nearby Containers Signature", .description = "Signature of the nearby container scan."};
        if (name == "moveItemSignature") return {.title = "Move Item Signature", .description = "Signature of the slot move function."};
        if (name == "itemIdSignature") return {.title = "Item ID Signature", .description = "Signature of the ItemStack item id accessor."};
        if (name == "displayNameSignature") return {.title = "Display Name Signature", .description = "Signature of the ItemStack display name accessor."};
        if (name == "colorSignature") return {.title = "Color Signature", .description = "Signature of the ItemStack color accessor."};
        return {};
    }
};
