#pragma once

// Pure sorting core: no SDK, no Android, no filesystem side effects beyond the
// rules-file helpers at the bottom. Everything here is host-testable (see
// tests/test_main.cpp), which keeps the risky game-side code (GameBridge)
// isolated from the logic that decides *what* to move.

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <limits>
#include <map>
#include <optional>
#include <regex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

namespace chestflow::core {

// ordered_json keeps rules.json key order stable when it is written back out,
// and keeps every translation unit on a single JSON type (the SDK config API
// in pl/Config.hpp also speaks ordered_json).
using Json = nlohmann::ordered_json;

enum class Strategy {
    CollectShared,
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
    bool swapSlots = false; // Exchange both complete stacks atomically.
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
    if (key == "collect_shared") return Strategy::CollectShared;
    if (key == "merge_into_current") return Strategy::MergeIntoCurrent;
    if (key == "balance_by_key") return Strategy::BalanceByKey;
    if (key == "distribute_by_key") return Strategy::DistributeByKey;
    return std::nullopt;
}

inline std::optional<SortKey> sortKeyFrom(std::string_view value) {
    const auto key = lower(trim(value));
    if (key == "item_id" || key == "id") return SortKey::ItemId;
    if (key == "display_name" || key == "name") return SortKey::DisplayName;
    if (key == "color") return SortKey::Color;
    if (key == "count_desc") return SortKey::CountDescending;
    if (key == "durability_desc") return SortKey::DurabilityDescending;
    if (key == "enchantment_count" || key == "enchant") return SortKey::EnchantmentCount;
    return std::nullopt;
}

inline std::string sortKeyName(SortKey value) {
    switch (value) {
    case SortKey::ItemId: return "item_id";
    case SortKey::DisplayName: return "display_name";
    case SortKey::Color: return "color";
    case SortKey::CountDescending: return "count_desc";
    case SortKey::DurabilityDescending: return "durability_desc";
    case SortKey::EnchantmentCount: return "enchantment_count";
    }
    return "item_id";
}

inline std::string strategyName(Strategy value) {
    switch (value) {
    case Strategy::CollectShared: return "collect_shared";
    case Strategy::MergeIntoCurrent: return "merge_into_current";
    case Strategy::BalanceByKey: return "balance_by_key";
    case Strategy::DistributeByKey: return "distribute_by_key";
    }
    return "merge_into_current";
}

inline std::string sourceModeName(SourceMode value) {
    switch (value) {
    case SourceMode::AllNearby: return "all_nearby";
    case SourceMode::OnlyWhitelisted: return "only_whitelisted";
    case SourceMode::OnlyMatchingRules: return "only_matching_rules";
    }
    return "all_nearby";
}

inline std::string destinationModeName(DestinationMode value) {
    switch (value) {
    case DestinationMode::CurrentOnly: return "current_only";
    case DestinationMode::AllowAnyAllowedContainer: return "allow_any";
    }
    return "current_only";
}

inline bool isKnownMatchType(std::string_view value) {
    const auto type = lower(std::string(value));
    if (type == "item_id" || type == "id") return true;
    if (type == "display_name" || type == "name") return true;
    if (type == "color") return true;
    if (type == "nbt_hash" || type == "nbt") return true;
    if (type.rfind("regex", 0) == 0) {
        const auto field = type.substr(5);
        return field.empty() || field == ":id" || field == ":item_id" || field == ":name" ||
               field == ":display_name" || field == ":color" || field == ":nbt" ||
               field == ":nbt_hash";
    }
    return false;
}

} // namespace detail

inline Json strategyOptionsJson() {
    return Json::array({"collect_shared", "merge_into_current", "balance_by_key", "distribute_by_key"});
}

inline Json sortKeyOptionsJson() {
    return Json::array({"item_id", "display_name", "color", "count_desc",
                        "durability_desc", "enchantment_count"});
}

inline Json matchTypeOptionsJson() {
    return Json::array({"item_id", "display_name", "color", "nbt_hash",
                        "regex:id", "regex:name", "regex:color", "regex:nbt"});
}

inline SortSettings settingsFromJson(const Json &value) {
    SortSettings settings;
    if (!value.is_object()) {
        return settings;
    }

    if (const auto strategy = detail::strategyFrom(value.value("strategy", "merge_into_current"))) {
        settings.strategy = *strategy;
    }

    const auto sourceMode = detail::lower(value.value("source_mode", std::string{"all_nearby"}));
    if (sourceMode == "only_whitelisted") {
        settings.sourceMode = SourceMode::OnlyWhitelisted;
    } else if (sourceMode == "only_matching_rules") {
        settings.sourceMode = SourceMode::OnlyMatchingRules;
    } else {
        settings.sourceMode = SourceMode::AllNearby;
    }

    settings.destinationMode =
        detail::lower(value.value("destination_mode", std::string{"current_only"})) == "allow_any"
            ? DestinationMode::AllowAnyAllowedContainer
            : DestinationMode::CurrentOnly;

    settings.radius = std::clamp(value.value("radius", 6.0f), 0.0f, 128.0f);
    settings.includeCurrentContainer = value.value("include_current_container", true);
    settings.includeBarrels = value.value("include_barrels", false);
    settings.includeShulkerBoxes = value.value("include_shulker_boxes", false);
    settings.respectWhitelist = value.value("respect_whitelist", true);
    settings.maxMoves = std::max(0, value.value("max_moves", 200));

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
            rule.sortBy = detail::lower(entry.value("sort_by", std::string{"item_id"}));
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
        keys.push_back(detail::sortKeyName(key));
    }

    return {
        {"strategy", detail::strategyName(settings.strategy)},
        {"source_mode", detail::sourceModeName(settings.sourceMode)},
        {"destination_mode", detail::destinationModeName(settings.destinationMode)},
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

// Reports rule problems that would otherwise fail silently at runtime (an
// unknown match_type never matches, a bad glob never matches either). The mod
// logs these once per rules reload instead of dropping the whole file.
inline std::vector<std::string> validateSettings(const SortSettings &settings) {
    std::vector<std::string> problems;

    if (settings.rules.empty()) {
        // Not an error: an empty rule set just means "sort by key only".
        return problems;
    }

    std::unordered_map<std::string, int> seenIds;
    for (const auto &rule : settings.rules) {
        const std::string label = rule.id.empty() ? std::string{"<unnamed rule>"} : rule.id;

        if (rule.id.empty()) {
            problems.push_back("Rule without id; it cannot be referenced as a destination.");
        } else if (++seenIds[rule.id] > 1) {
            problems.push_back("Duplicate rule id '" + rule.id + "'.");
        }

        if (rule.pattern.empty()) {
            problems.push_back("Rule '" + label + "' has an empty pattern and never matches.");
        }

        if (!detail::isKnownMatchType(rule.matchType)) {
            problems.push_back("Rule '" + label + "' has unknown match_type '" + rule.matchType + "'.");
        } else if (rule.matchType.rfind("regex", 0) == 0) {
            try {
                std::regex probe(rule.pattern);
                (void)probe;
            } catch (const std::exception &ex) {
                problems.push_back("Rule '" + label + "' has an invalid regex: " + ex.what());
            }
        }

        if (!detail::sortKeyFrom(rule.sortBy)) {
            problems.push_back("Rule '" + label + "' has unknown sort_by '" + rule.sortBy + "'.");
        }
    }

    return problems;
}

inline bool itemMatches(const ItemStack &item, const Rule &rule) {
    if (rule.pattern.empty()) {
        return false;
    }

    std::string_view text;
    const std::string type = detail::lower(rule.matchType);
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
            return false;
        }
    } else if (type == "display_name" || type == "name") {
        text = item.displayName;
    } else if (type == "color") {
        text = item.color;
    } else if (type == "nbt_hash" || type == "nbt") {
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
        // Lower priority number wins; equal priorities keep file order.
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
        std::snprintf(buffer, sizeof(buffer), "%010d",
                      std::max(0, std::numeric_limits<int>::max() - item.count));
        return buffer;
    }
    case SortKey::DurabilityDescending: {
        char buffer[32]{};
        std::snprintf(buffer, sizeof(buffer), "%010d",
                      std::max(0, std::numeric_limits<int>::max() - item.durability));
        return buffer;
    }
    case SortKey::EnchantmentCount: {
        char buffer[32]{};
        std::snprintf(buffer, sizeof(buffer), "%010d",
                      std::max(0, std::numeric_limits<int>::max() - item.enchantmentCount));
        return buffer;
    }
    }
    return {};
}

// \x1f separators keep composite keys unambiguous (item ids never contain them).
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
    const auto type = detail::lower(container.type);
    if (!settings.includeShulkerBoxes && type.find("shulker") != std::string::npos) {
        return false;
    }
    if (!settings.includeBarrels && type.find("barrel") != std::string::npos) {
        return false;
    }
    return true;
}

inline int slotCapacity(const ItemStack &slot) {
    if (slot.itemId.empty()) {
        return slot.maxStackSize > 0 ? slot.maxStackSize : 64;
    }
    return std::max(0, slot.maxStackSize - slot.count);
}

Plan collectShared(const ContainerSnapshot &current, const std::vector<ContainerSnapshot> &nearby,
                   const SortSettings &settings);

inline Plan buildPlan(const ContainerSnapshot &current,
                      const std::vector<ContainerSnapshot> &nearby,
                      const SortSettings &settings) {
    Plan plan;
    if (!passesFilters(current, settings)) {
        plan.warnings.push_back("Current container is filtered out.");
        return plan;
    }

    if (settings.strategy == Strategy::CollectShared) return collectShared(current, nearby, settings);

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
        // Merge-into-current never drains the container the player has open:
        // that would shuffle the GUI the player is looking at for no gain.
        if (settings.strategy == Strategy::MergeIntoCurrent && container.isCurrent) {
            continue;
        }
        for (const auto &item : container.items) {
            // An empty slot has no item id. Its default count is 1, so checking
            // count alone would turn every empty slot into a phantom source
            // item. Never move slots that hold no item.
            if (item.itemId.empty() || item.count <= 0) {
                continue;
            }
            auto match = findMatch(item, settings);
            if (settings.sourceMode == SourceMode::OnlyMatchingRules && !match) {
                continue;
            }
            // A matched rule may override the grouping key with its own sort_by
            // field, so rule-specific buckets stay together.
            std::string key = groupKey(item, settings);
            if (match) {
                if (const auto ruleKey = detail::sortKeyFrom(match->rule->sortBy)) {
                    key.assign(1, '\x1f');
                    key.append(sortValue(item, *ruleKey));
                }
            }
            entries.push_back({&container, &item, std::move(key), std::move(match)});
        }
    }

    std::stable_sort(entries.begin(), entries.end(), [](const Entry &lhs, const Entry &rhs) {
        if (lhs.key != rhs.key) return lhs.key < rhs.key;
        const int lhsPriority = lhs.match ? lhs.match->rule->priority : std::numeric_limits<int>::max();
        const int rhsPriority = rhs.match ? rhs.match->rule->priority : std::numeric_limits<int>::max();
        return lhsPriority < rhsPriority;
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

    // Amounts already promised to a slot during this plan. The snapshots are
    // static, so without this two entries could both fill the same slot.
    std::unordered_map<std::string, int> reserved;

    const int maxMoves = std::max(0, settings.maxMoves);
    for (const auto &entry : entries) {
        if (static_cast<int>(plan.moves.size()) >= maxMoves) {
            plan.warnings.push_back("Reached max_moves (" + std::to_string(maxMoves) +
                                    "); remaining items were skipped.");
            break;
        }

        const auto *destination = resolveDestination(entry);
        const auto *source = entry.container;
        if (destination->id == source->id) {
            continue;
        }

        int remaining = entry.item->count;

        auto tryPlaceInto = [&](const ItemStack &slot, bool matchItemOnly) {
            if (remaining <= 0) {
                return;
            }
            if (matchItemOnly && slot.itemId != entry.item->itemId) {
                return;
            }
            if (!matchItemOnly && !slot.itemId.empty()) {
                return;
            }
            const auto reservationKey = destination->id + "#" + std::to_string(slot.slot);
            const int alreadyReserved = reserved[reservationKey];
            const int capacity = slotCapacity(slot) - alreadyReserved;
            if (capacity <= 0) {
                return;
            }
            const int amount = std::min(capacity, remaining);
            plan.moves.push_back({source->id, entry.item->slot, destination->id, slot.slot, amount,
                                  entry.match ? entry.match->rule->id : "default"});
            reserved[reservationKey] = alreadyReserved + amount;
            remaining -= amount;
        };

        // First top up partial stacks of the same item, then use empty slots.
        for (const auto &slot : destination->items) {
            tryPlaceInto(slot, true);
        }
        for (const auto &slot : destination->items) {
            tryPlaceInto(slot, false);
        }

        if (remaining > 0) {
            plan.warnings.push_back("No free/merge slot for " + entry.item->itemId + " in " +
                                    destination->id + " (" + std::to_string(remaining) +
                                    " item(s) left).");
        }
    }

    plan.summary = "Planned " + std::to_string(plan.moves.size()) + " move(s).";
    return plan;
}

Json loadRulesFile(const std::filesystem::path &path, std::string &error);
std::string saveRulesFile(const std::filesystem::path &path, const Json &rules);

} // namespace chestflow::core
