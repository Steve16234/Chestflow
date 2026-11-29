#include "mod/Config.h"

#include "core/ChestSorterCore.h"

namespace clange_me {

nlohmann::json makeDefaultConfigJson() {
    auto json = pl::config::defaultJson(ModConfig{});
    json["rules"] = chest_sorter::core::Json{
        {"strategy", "merge_into_current"},
        {"source_mode", "all_nearby"},
        {"destination_mode", "current_only"},
        {"include_current_container", true},
        {"sort_keys", chest_sorter::core::Json::array({"item_id"})},
        {"rules", chest_sorter::core::Json::array()},
    };
    return json;
}

nlohmann::json makeConfigSchemaJson() {
    auto schema = pl::config::schema(ModConfig{});
    schema["properties"]["rules"] = {
        {"type", "object"},
        {"title", "Sorting Rules"},
        {"description", "Rules loaded from rulesFileName override these defaults."},
        {"properties", {
            {"strategy", {{"type", "string"}, {"enum", chest_sorter::core::strategyOptionsJson()}}},
            {"source_mode", {{"type", "string"}, {"enum", {"all_nearby", "only_whitelisted", "only_matching_rules"}}}},
            {"destination_mode", {{"type", "string"}, {"enum", {"current_only", "allow_any"}}}},
            {"sort_keys", {{"type", "array"}, {"items", {{"type", "string"}, {"enum", chest_sorter::core::sortKeyOptionsJson()}}}}},
        }},
    };
    return schema;
}

} // namespace clange_me
