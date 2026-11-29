#pragma once

#include <string>
#include <string_view>

#include <pl/Config.hpp>

namespace clange_me {

struct ModConfig {
    int version = 2;
    bool enabled = true;
    std::string buttonLabel = "Chest Sort";
    std::string buttonId = "chest_sorter.sort";
    std::string moduleId = "chest_sorter";
    float radius = 6.0f;
    bool includeBarrels = false;
    bool includeShulkerBoxes = false;
    bool respectWhitelist = true;
    int maxMovesPerClick = 200;
    bool useRulesFile = true;
    std::string rulesFileName = "rules.json";
    bool dryRun = false;
    bool enablePacketProbe = false;
    std::string itemIdSignature;
    std::string displayNameSignature;
    std::string colorSignature;
    std::string currentContainerSignature;
    std::string nearbyContainersSignature;
    std::string moveItemSignature;
};

nlohmann::json makeDefaultConfigJson();
nlohmann::json makeConfigSchemaJson();

} // namespace clange_me

template <> struct pl::config::Schema<clange_me::ModConfig> {
    static constexpr std::string_view title = "Chest Sorter Config";
    static constexpr std::string_view description =
        "Overlay button and game-adapter settings for nearby chest sorting.";

    static constexpr FieldSchema field(std::string_view name) {
        if (name == "version") return {.title = "Version", .readOnly = true};
        if (name == "enabled") return {.title = "Enabled", .description = "Master switch."};
        if (name == "buttonLabel") return {.title = "Button Label", .description = "Text shown on the overlay button."};
        if (name == "buttonId") return {.title = "Button ID", .description = "Unique Mod Menu button id."};
        if (name == "moduleId") return {.title = "Module ID", .description = "Unique Mod Menu module id."};
        if (name == "radius") return {.title = "Radius", .description = "Search radius in blocks.", .minimum = 1.0, .maximum = 64.0};
        if (name == "includeBarrels") return {.title = "Include Barrels"};
        if (name == "includeShulkerBoxes") return {.title = "Include Shulker Boxes"};
        if (name == "respectWhitelist") return {.title = "Respect Whitelist"};
        if (name == "maxMovesPerClick") return {.title = "Max Moves Per Click", .minimum = 1, .maximum = 1000};
        if (name == "useRulesFile") return {.title = "Use Rules File"};
        if (name == "rulesFileName") return {.title = "Rules File Name"};
        if (name == "dryRun") return {.title = "Dry Run", .description = "Log the plan without changing containers."};
        if (name == "enablePacketProbe") return {.title = "Enable Packet Probe", .description = "Hook the packet sender and log ItemStackRequest data (dev only)."};
        if (name == "itemIdSignature") return {.title = "Item ID Signature", .description = "libminecraftpe.so signature for item id access."};
        if (name == "displayNameSignature") return {.title = "Display Name Signature"};
        if (name == "colorSignature") return {.title = "Color Signature"};
        if (name == "currentContainerSignature") return {.title = "Current Container Signature"};
        if (name == "nearbyContainersSignature") return {.title = "Nearby Containers Signature"};
        if (name == "moveItemSignature") return {.title = "Move Item Signature"};
        return {};
    }
};
