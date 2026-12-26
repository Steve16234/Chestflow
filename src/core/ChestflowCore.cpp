#include "core/ChestflowCore.h"

#include <fstream>
#include <sstream>

namespace chestflow::core {
namespace {

bool readText(const std::filesystem::path &path, std::string &out) {
    std::ifstream stream(path, std::ios::binary);
    if (!stream) {
        return false;
    }
    std::ostringstream buffer;
    buffer << stream.rdbuf();
    out = buffer.str();
    return true;
}

} // namespace

Json loadRulesFile(const std::filesystem::path &path, std::string &error) {
    error.clear();

    std::string text;
    if (!readText(path, text)) {
        error = "Cannot read rules file: " + path.string();
        return Json::object();
    }
    if (detail::trim(text).empty()) {
        error = "Rules file is empty: " + path.string();
        return Json::object();
    }

    try {
        auto parsed = Json::parse(text);
        if (!parsed.is_object()) {
            error = "Rules file must contain a JSON object: " + path.string();
            return Json::object();
        }
        return parsed;
    } catch (const std::exception &ex) {
        error = std::string("Invalid rules JSON in ") + path.string() + ": " + ex.what();
        return Json::object();
    }
}

std::string saveRulesFile(const std::filesystem::path &path, const Json &rules) {
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    if (ec) {
        return "Cannot create directory: " + ec.message();
    }

    // Write to a temp file first so a crash mid-write cannot leave a truncated
    // rules.json behind (the mod would then reset the user's rules).
    const auto tempPath = path.string() + ".tmp";
    {
        std::ofstream stream(tempPath, std::ios::binary | std::ios::trunc);
        if (!stream) {
            return "Cannot open rules file: " + tempPath;
        }
        stream << rules.dump(2) << '\n';
        if (!stream.good()) {
            return "Failed to write rules file: " + tempPath;
        }
    }

    std::filesystem::rename(tempPath, path, ec);
    if (!ec) {
        return {};
    }

    std::error_code removeError;
    std::filesystem::remove(path, removeError);
    ec.clear();
    std::filesystem::rename(tempPath, path, ec);
    if (ec) {
        std::filesystem::remove(tempPath, removeError);
        return "Cannot replace rules file: " + path.string();
    }
    return {};
}

} // namespace chestflow::core

namespace chestflow::core {

Plan collectShared(const ContainerSnapshot &current, const std::vector<ContainerSnapshot> &nearby,
                   const SortSettings &settings) {
    Plan plan;
    auto slots = current.items;
    auto valid = [](const ContainerSnapshot &box) {
        std::map<int, bool> seen;
        for (const auto &s : box.items) {
            if (s.slot < 0 || !seen.emplace(s.slot, true).second) return false;
            if (!s.itemId.empty() && (s.count <= 0 || s.count > s.maxStackSize)) return false;
        }
        return !box.id.empty();
    };
    if (!valid(current)) {
        plan.warnings.emplace_back("Invalid open container snapshot.");
        return plan;
    }
    std::sort(slots.begin(), slots.end(), [](auto &a, auto &b) { return a.slot < b.slot; });
    auto compatible = [](const ItemStack &a, const ItemStack &b) {
        return a.itemId == b.itemId && a.maxStackSize == b.maxStackSize &&
               a.nbtHash == b.nbtHash && a.displayName == b.displayName &&
               a.color == b.color && a.durability == b.durability &&
               a.enchanted == b.enchanted && a.enchantmentCount == b.enchantmentCount;
    };
    auto less = [&](const ItemStack &a, const ItemStack &b) {
        if (a.itemId.empty() || b.itemId.empty()) return !a.itemId.empty();
        const auto ka = groupKey(a, settings), kb = groupKey(b, settings);
        if (ka != kb) return ka < kb;
        if (a.itemId != b.itemId) return a.itemId < b.itemId;
        if (a.nbtHash != b.nbtHash) return a.nbtHash < b.nbtHash;
        return a.count > b.count;
    };
    std::map<std::string, std::string> firstBox;
    std::map<std::string, bool> shared;
    std::map<std::string, bool> visited;
    struct Source { std::string id; ItemStack item; };
    std::vector<Source> sources;
    for (const auto &s : slots)
        if (!s.itemId.empty()) firstBox[s.itemId] = current.id;
    for (const auto &box : nearby) {
        if (box.isCurrent || box.id == current.id || box.dimensionId != current.dimensionId ||
            !passesFilters(box, settings) || !valid(box) ||
            (settings.sourceMode == SourceMode::OnlyWhitelisted && !box.whitelisted) ||
            !visited.emplace(box.id, true).second) continue;
        for (const auto &s : box.items) {
            if (s.itemId.empty()) continue;
            if (settings.sourceMode == SourceMode::OnlyMatchingRules && !findMatch(s, settings)) continue;
            if (firstBox.emplace(s.itemId, box.id).first->second != box.id) shared[s.itemId] = true;
            sources.push_back({box.id, s});
        }
    }
    std::stable_sort(sources.begin(), sources.end(), [&](const Source &a, const Source &b) {
        return less(a.item, b.item);
    });
    const auto limit = static_cast<size_t>(std::max(0, settings.maxMoves));
    bool truncated = false;
    auto transfer = [&](const std::string &id, ItemStack &src, ItemStack &dst) {
        if (src.itemId.empty() || (!dst.itemId.empty() && !compatible(src, dst))) return;
        const int space = dst.itemId.empty() ? src.maxStackSize : slotCapacity(dst);
        const int n = std::min(space, src.count);
        if (n <= 0) return;
        if (plan.moves.size() >= limit) { truncated = true; return; }
        plan.moves.push_back({id, src.slot, current.id, dst.slot, n, "collect_shared"});
        if (dst.itemId.empty()) {
            const int index = dst.slot;
            dst = src;
            dst.slot = index;
            dst.count = 0;
        }
        dst.count += n;
        src.count -= n;
        if (!src.count) src.itemId.clear();
    };
    // Free space by packing compatible stacks already in the open chest.
    for (size_t i = 0; i < slots.size(); ++i)
        for (size_t j = i + 1; j < slots.size() && !slots[i].itemId.empty(); ++j)
            transfer(current.id, slots[j], slots[i]);

    for (auto &source : sources) {
        auto &s = source.item;
        if (!shared[s.itemId]) continue;
        for (auto &dst : slots)
            if (!dst.itemId.empty()) transfer(source.id, s, dst);
        for (auto &dst : slots)
            if (dst.itemId.empty()) transfer(source.id, s, dst);
        if (truncated) break;
        if (s.count) plan.warnings.push_back("No space for " + s.itemId + " x" + std::to_string(s.count));
    }
    // Select the next stack in physical slot order, including when the chest is full.
    for (auto it = slots.begin(); it != slots.end() && !truncated; ++it) {
        auto best = std::min_element(it, slots.end(), less);
        if (best == it) continue;
        if (plan.moves.size() >= limit) { truncated = true; break; }
        plan.moves.push_back({current.id, best->slot, current.id, it->slot, best->count,
                              "sort", !it->itemId.empty()});
        std::swap(*it, *best);
        std::swap(it->slot, best->slot);
    }
    if (truncated) plan.warnings.emplace_back("Reached max_moves. Rescan before continuing.");
    plan.summary = "Planned " + std::to_string(plan.moves.size()) + " move(s).";
    return plan;
}

} // namespace chestflow::core
