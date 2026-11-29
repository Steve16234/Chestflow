#include <algorithm>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <limits>
#include <optional>
#include <regex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

namespace chest_sorter::core {

using Json = nlohmann::json;

enum class Strategy {
    MergeIntoCurrent,
    BalanceByKey,
    DistributeByKey,
};

enum class SortKey {
    ItemId,
    DisplayName,
    Color,
    CountDescending,
    DurabilityDescending,
    EnchantmentCount,
};

enum class SourceMode {
    AllNearby,
    OnlyWhitelisted,
    OnlyMatchingRules,
};

enum class DestinationMode {
    CurrentOnly,
    AllowAnyAllowedContainer,
};

struct Rule {
    std::string id;
    std::string name;
    bool enabled = true;
    std::string matchType = "item_id";
    std::string pattern;
    std::string destinationContainerId;
    std::string sortBy = "item_id";
    bool descending = false;
    int priority = 100;
};

struct ItemStack {
    std::string itemId;
    std::string displayName;
    std::string color;
    int count = 1;
    int maxStackSize = 64;
    int durability = 0;
    int enchantmentCount = 0;
    std::string nbtHash;
    int slot = -1;
    bool enchanted = false;
};

struct ContainerSnapshot {
    std::string id;
    std::string type;
    std::string displayName;
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    std::string dimensionId;
    std::vector<ItemStack> items;
    bool whitelisted = true;
    bool isCurrent = false;
};

struct Move {
    std::string fromContainerId;
    int fromSlot = -1;
    std::string toContainerId;
    int toSlot = -1;
    int count = 0;
    std::string reason;
};

struct Plan {
    std::vector<Move> moves;
    std::vector<std::string> warnings;
    std::string summary;
};

struct SortSettings {
    Strategy strategy = Strategy::MergeIntoCurrent;
    SourceMode sourceMode = SourceMode::AllNearby;
    DestinationMode destinationMode = DestinationMode::CurrentOnly;
    float radius = 6.0f;
    bool includeCurrentContainer = true;
    bool includeBarrels = false;
    bool includeShulkerBoxes = false;
    bool respectWhitelist = true;
    int maxMoves = 200;
    std::vector<SortKey> sortKeys = {SortKey::ItemId};
    std::vector<Rule> rules;
};

namespace detail {

inline std::string lower(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return value;
}

inline std::string trim(std::string_view value) {
    const auto first = value.find_first_not_of(" \t\r\n");
    if (first == std::string_view::npos) {
        return {};
    }
    const auto last = value.find_last_not_of(" \t\r\n");
    return std::string(value.substr(first, last - first + 1));
}

inline std::vector<std::string> split(std::string_view value, char delimiter) {
    std::vector<std::string> result;
    size_t start = 0;
    while (start <= value.size()) {
        const auto end = value.find(delimiter, start);
        if (end == std::string_view::npos) {
            result.emplace_back(value.substr(start));
            break;
        }
        result.emplace_back(value.substr(start, end - start));
        start = end + 1;
    }
    return result;
}

inline bool globMatch(std::string_view text, std::string_view pattern) {
    size_t t = 0;
    size_t p = 0;
    size_t star = std::string_view::npos;
    size_t match = 0;

    while (t < text.size()) {
        if (p < pattern.size() && (pattern[p] == '?' || pattern[p] == text[t])) {
            ++p;
            ++t;
        } else if (p < pattern.size() && pattern[p] == '*') {
            star = p++;
            match = t;
        } else if (star != std::string_view::npos) {
            p = star + 1;
            t = ++match;
        } else {
            return false;
        }
    }
    while (p < pattern.size() && pattern[p] == '*') {
        ++p;
    }
    return p == pattern.size();
}

inline std::optional<Strategy> strategyFrom(std::string_view value) {
    const auto key = lower(std::string(value));
    if (key == "merge_into_current") return Strategy::MergeIntoCurrent;
    if (key == "balance_by_key") return Strategy::BalanceByKey;
    if (key == "distribute_by_key") return Strategy::DistributeByKey;
    return std::nullopt;
}

inline std::optional<SortKey> sortKeyFrom(std::string_view value) {
    const auto key = lower(std::string(value));
    if (key == "item_id" || key == "id") return SortKey::ItemId;
    if (key == "display_name" || key == "name") return SortKey::DisplayName;
    if (key == "color") return SortKey::Color;
    if (key == "count_desc") return SortKey::CountDescending;
    if (key == "durability_desc") return SortKey::DurabilityDescending;
    if (key == "enchantment_count" || key == "enchant") return SortKey::EnchantmentCount;
    return std::nullopt;
}

inline std::string strategyName(Strategy value) {
    switch (value) {
    case Strategy::MergeIntoCurrent: return "merge_into_current";
    case Strategy::BalanceByKey: return "balance_by_key";
    case Strategy::DistributeByKey: return "distribute_by_key";
    }
    return "merge_into_current";
}

} // namespace detail

inline Json strategyOptionsJson() {
    return Json::array({"merge_into_current", "balance_by_key", "distribute_by_key"});
}

inline Json sortKeyOptionsJson() {
    return Json::array({"item_id", "display_name", "color", "count_desc",
                        "durability_desc", "enchantment_count"});
}

inline SortSettings settingsFromJson(const Json &value) {
    SortSettings settings;
    if (!value.is_object()) {
        return settings;
    }

    if (const auto strategy = detail::strategyFrom(value.value("strategy", "merge_into_current"))) {
        settings.strategy = *strategy;
    }
    settings.sourceMode = value.value("source_mode", "all_nearby") == "only_whitelisted"
                              ? SourceMode::OnlyWhitelisted
                              : (value.value("source_mode", "all_nearby") == "only_matching_rules"
                                     ? SourceMode::OnlyMatchingRules
                                     : SourceMode::AllNearby);
    settings.destinationMode = value.value("destination_mode", "current_only") == "allow_any"
                                   ? DestinationMode::AllowAnyAllowedContainer
                                   : DestinationMode::CurrentOnly;
    settings.radius = value.value("radius", 6.0f);
    settings.includeCurrentContainer = value.value("include_current_container", true);
    settings.includeBarrels = value.value("include_barrels", false);
    settings.includeShulkerBoxes = value.value("include_shulker_boxes", false);
    settings.respectWhitelist = value.value("respect_whitelist", true);
    settings.maxMoves = value.value("max_moves", 200);

    settings.sortKeys.clear();
    if (const auto keysIt = value.find("sort_keys"); keysIt != value.end() && keysIt->is_array()) {
        for (const auto &entry : *keysIt) {
            if (!entry.is_string()) continue;
            if (const auto key = detail::sortKeyFrom(entry.get<std::string>())) {
                settings.sortKeys.push_back(*key);
            }
        }
    }
    if (settings.sortKeys.empty()) {
        settings.sortKeys = {SortKey::ItemId};
    }

    settings.rules.clear();
    if (const auto rulesIt = value.find("rules"); rulesIt != value.end() && rulesIt->is_array()) {
        for (const auto &entry : *rulesIt) {
            if (!entry.is_object()) continue;
            Rule rule;
            rule.id = entry.value("id", std::string{});
            rule.name = entry.value("name", std::string{});
            rule.enabled = entry.value("enabled", true);
            rule.matchType = detail::lower(entry.value("match_type", std::string{"item_id"}));
            rule.pattern = entry.value("pattern", std::string{});
            rule.destinationContainerId = entry.value("destination_container_id", std::string{});
            rule.sortBy = entry.value("sort_by", std::string{"item_id"});
            rule.descending = entry.value("descending", false);
            rule.priority = entry.value("priority", 100);
            settings.rules.push_back(std::move(rule));
        }
    }
    return settings;
}

inline Json settingsToJson(const SortSettings &settings) {
    Json rules = Json::array();
    for (const auto &rule : settings.rules) {
        rules.push_back({
            {"id", rule.id},
            {"name", rule.name},
            {"enabled", rule.enabled},
            {"match_type", rule.matchType},
            {"pattern", rule.pattern},
            {"destination_container_id", rule.destinationContainerId},
            {"sort_by", rule.sortBy},
            {"descending", rule.descending},
            {"priority", rule.priority},
        });
    }

    Json keys = Json::array();
    for (const auto key : settings.sortKeys) {
        switch (key) {
        case SortKey::ItemId: keys.push_back("item_id"); break;
        case SortKey::DisplayName: keys.push_back("display_name"); break;
        case SortKey::Color: keys.push_back("color"); break;
        case SortKey::CountDescending: keys.push_back("count_desc"); break;
        case SortKey::DurabilityDescending: keys.push_back("durability_desc"); break;
        case SortKey::EnchantmentCount: keys.push_back("enchantment_count"); break;
        }
    }

    return {
        {"strategy", detail::strategyName(settings.strategy)},
        {"source_mode", settings.sourceMode == SourceMode::OnlyWhitelisted
                            ? "only_whitelisted"
                            : (settings.sourceMode == SourceMode::OnlyMatchingRules ? "only_matching_rules" : "all_nearby")},
        {"destination_mode", settings.destinationMode == DestinationMode::AllowAnyAllowedContainer ? "allow_any" : "current_only"},
        {"radius", settings.radius},
        {"include_current_container", settings.includeCurrentContainer},
        {"include_barrels", settings.includeBarrels},
        {"include_shulker_boxes", settings.includeShulkerBoxes},
        {"respect_whitelist", settings.respectWhitelist},
        {"max_moves", settings.maxMoves},
        {"sort_keys", keys},
        {"rules", rules},
    };
}

inline bool itemMatches(const ItemStack &item, const Rule &rule) {
    if (rule.pattern.empty()) {
        return false;
    }

    std::string_view text;
    std::string type = detail::lower(rule.matchType);
    bool useRegex = false;
    if (type.rfind("regex", 0) == 0) {
        useRegex = true;
        const auto field = type.substr(5);
        if (field.empty() || field == ":id" || field == ":item_id") {
            text = item.itemId;
        } else if (field == ":name" || field == ":display_name") {
            text = item.displayName;
        } else if (field == ":color") {
            text = item.color;
        } else if (field == ":nbt" || field == ":nbt_hash") {
            text = item.nbtHash;
        } else {
            text = item.itemId;
        }
    } else if (type == "display_name" || type == "name") {
        text = item.displayName;
    } else if (type == "color") {
        text = item.color;
    } else if (type == "nbt_hash") {
        text = item.nbtHash;
    } else if (type == "item_id" || type == "id") {
        text = item.itemId;
    } else {
        return false;
    }

    if (useRegex) {
        try {
            return std::regex_match(std::string(text), std::regex(rule.pattern, std::regex::icase));
        } catch (...) {
            return false;
        }
    }
    return detail::globMatch(detail::lower(std::string(text)), detail::lower(rule.pattern));
}

struct RuleMatch {
    const Rule *rule = nullptr;
    std::optional<std::string> destinationId;
};

inline std::optional<RuleMatch> findMatch(const ItemStack &item, const SortSettings &settings) {
    const Rule *best = nullptr;
    for (const auto &rule : settings.rules) {
        if (!rule.enabled || !itemMatches(item, rule)) {
            continue;
        }
        if (!best || rule.priority < best->priority) {
            best = &rule;
        }
    }
    if (!best) {
        return std::nullopt;
    }
    RuleMatch result;
    result.rule = best;
    if (!best->destinationContainerId.empty()) {
        result.destinationId = best->destinationContainerId;
    }
    return result;
}

inline std::string sortValue(const ItemStack &item, SortKey key) {
    switch (key) {
    case SortKey::ItemId: return detail::lower(item.itemId);
    case SortKey::DisplayName: return detail::lower(item.displayName);
    case SortKey::Color: return detail::lower(item.color);
    case SortKey::CountDescending: {
        char buffer[32]{};
        std::snprintf(buffer, sizeof(buffer), "%010d", std::max(0, std::numeric_limits<int>::max() - item.count));
        return buffer;
    }
    case SortKey::DurabilityDescending: {
        char buffer[32]{};
        std::snprintf(buffer, sizeof(buffer), "%010d", std::max(0, std::numeric_limits<int>::max() - item.durability));
        return buffer;
    }
    case SortKey::EnchantmentCount: {
        char buffer[32]{};
        std::snprintf(buffer, sizeof(buffer), "%010d", std::max(0, std::numeric_limits<int>::max() - item.enchantmentCount));
        return buffer;
    }
    }
    return {};
}

inline std::string groupKey(const ItemStack &item, const SortSettings &settings) {
    std::string key;
    for (const auto sortKey : settings.sortKeys) {
        key.append(1, '\x1f');
        key.append(sortValue(item, sortKey));
    }
    return key;
}

inline bool passesFilters(const ContainerSnapshot &container, const SortSettings &settings) {
    if (!container.whitelisted && settings.respectWhitelist) {
        return false;
    }
    if (container.isCurrent && !settings.includeCurrentContainer) {
        return false;
    }
    if (!settings.includeShulkerBoxes && detail::lower(container.type).find("shulker") != std::string::npos) {
        return false;
    }
    if (!settings.includeBarrels && detail::lower(container.type).find("barrel") != std::string::npos) {
        return false;
    }
    return true;
}

inline Plan buildPlan(const ContainerSnapshot &current,
                      const std::vector<ContainerSnapshot> &nearby,
                      const SortSettings &settings) {
    Plan plan;
    if (!passesFilters(current, settings)) {
        plan.warnings.push_back("Current container is filtered out.");
        return plan;
    }

    struct Entry {
        const ContainerSnapshot *container;
        const ItemStack *item;
        std::string key;
        std::optional<RuleMatch> match;
    };

    std::vector<Entry> entries;
    for (const auto &container : nearby) {
        if (!passesFilters(container, settings)) {
            continue;
        }
        if (settings.sourceMode == SourceMode::OnlyWhitelisted && !container.whitelisted) {
            continue;
        }
        for (const auto &item : container.items) {
            if (item.count <= 0) {
                continue;
            }
            auto match = findMatch(item, settings);
            if (settings.sourceMode == SourceMode::OnlyMatchingRules && !match) {
                continue;
            }
            if (settings.strategy == Strategy::MergeIntoCurrent && container.isCurrent) {
                continue;
            }
            entries.push_back({&container, &item, groupKey(item, settings), match});
        }
    }

    std::stable_sort(entries.begin(), entries.end(), [](const Entry &lhs, const Entry &rhs) {
        if (lhs.key != rhs.key) return lhs.key < rhs.key;
        if (lhs.match && rhs.match) return lhs.match->rule->priority < rhs.match->rule->priority;
        return bool(lhs.match) > bool(rhs.match);
    });

    std::unordered_map<std::string, const ContainerSnapshot *> destinations;
    for (const auto &container : nearby) {
        if (passesFilters(container, settings)) {
            destinations.emplace(container.id, &container);
        }
    }
    destinations[current.id] = &current;

    auto resolveDestination = [&](const Entry &entry) -> const ContainerSnapshot * {
        if (settings.destinationMode == DestinationMode::CurrentOnly) {
            return &current;
        }
        if (entry.match && entry.match->destinationId) {
            const auto it = destinations.find(*entry.match->destinationId);
            if (it != destinations.end()) {
                return it->second;
            }
            plan.warnings.push_back("Rule destination not found: " + *entry.match->destinationId);
        }
        return &current;
    };

    std::unordered_map<std::string, int> placed;
    for (const auto &entry : entries) {
        if (plan.moves.size() >= static_cast<size_t>(std::max(0, settings.maxMoves))) {
            plan.warnings.push_back("Reached max_moves; remaining items were skipped.");
            break;
        }

        const auto *destination = resolveDestination(entry);
        const auto *source = entry.container;
        if (destination->id == source->id) {
            continue;
        }

        int remaining = entry.item->count;
        for (const auto &slot : destination->items) {
            if (remaining <= 0) break;
            if (!slot.itemId.empty() && slot.itemId != entry.item->itemId) continue;
            if (groupKey(slot, settings) != entry.key) continue;
            const int capacity = std::max(0, slot.maxStackSize - slot.count);
            if (capacity <= 0) continue;
            const int amount = std::min(capacity, remaining);
            plan.moves.push_back({source->id, entry.item->slot, destination->id, slot.slot, amount,
                                  entry.match ? entry.match->rule->id : "default"});
            placed[destination->id + ":" + std::to_string(slot.slot)] += amount;
            remaining -= amount;
        }

        if (remaining > 0) {
            for (const auto &slot : destination->items) {
                if (!slot.itemId.empty()) continue;
                plan.moves.push_back({source->id, entry.item->slot, destination->id, slot.slot, remaining,
                                      entry.match ? entry.match->rule->id : "default"});
                placed[destination->id + ":" + std::to_string(slot.slot)] += remaining;
                remaining = 0;
                break;
            }
        }
        if (remaining > 0) {
            plan.warnings.push_back("No free/merge slot for " + entry.item->itemId + " in " + destination->id);
        }
    }

    plan.summary = "Planned " + std::to_string(plan.moves.size()) + " move(s).";
    return plan;
}

Json loadRulesFile(const std::filesystem::path &path, std::string &error);
std::string saveRulesFile(const std::filesystem::path &path, const Json &rules);

} // namespace chest_sorter::core
