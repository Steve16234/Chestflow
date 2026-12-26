// Host-side tests for the pure sorting core. No SDK, no Android, no network:
//   cmake -S . -B build-tests -DLEVI_BUILD_TESTS=ON
//   cmake --build build-tests && ctest --test-dir build-tests -V
#include "core/ChestflowCore.h"

#include <cstdio>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace {

int gFailures = 0;
int gChecks = 0;

void report(bool ok, const char *expr, int line, const std::string &detail = {}) {
    ++gChecks;
    if (ok) {
        return;
    }
    ++gFailures;
    std::printf("FAIL line %d: %s%s%s\n", line, expr, detail.empty() ? "" : " | ", detail.c_str());
}

#define CHECK(expr) report((expr), #expr, __LINE__)
#define CHECK_EQ(actual, expected) report((actual) == (expected), #actual " == " #expected, __LINE__)

using namespace chestflow::core;

ItemStack makeItem(std::string id, int count, int slot, std::string color = {},
                   std::string display = {}, int maxStack = 64) {
    ItemStack item;
    item.itemId = std::move(id);
    item.count = count;
    item.slot = slot;
    item.color = std::move(color);
    item.displayName = std::move(display);
    item.maxStackSize = maxStack;
    return item;
}

ContainerSnapshot makeContainer(std::string id, std::vector<ItemStack> items,
                                std::string type = "chest", bool isCurrent = false,
                                bool whitelisted = true) {
    ContainerSnapshot container;
    container.id = std::move(id);
    container.type = std::move(type);
    container.items = std::move(items);
    container.isCurrent = isCurrent;
    container.whitelisted = whitelisted;
    return container;
}

Json baseRules() {
    Json rules = Json::object();
    rules["strategy"] = "merge_into_current";
    rules["source_mode"] = "all_nearby";
    rules["destination_mode"] = "current_only";
    rules["sort_keys"] = Json::array({"item_id"});
    rules["rules"] = Json::array();
    return rules;
}

// --------------------------------------------------------------------------
// Defaults and JSON round-trip
// --------------------------------------------------------------------------

void testDefaults() {
    const auto settings = settingsFromJson(Json::object());
    CHECK(settings.strategy == Strategy::MergeIntoCurrent);
    CHECK(settings.sourceMode == SourceMode::AllNearby);
    CHECK(settings.destinationMode == DestinationMode::CurrentOnly);
    CHECK_EQ(settings.sortKeys.size(), size_t{1});
    CHECK(settings.sortKeys.front() == SortKey::ItemId);
    CHECK(settings.rules.empty());
    CHECK(settings.includeCurrentContainer);
}

void testRoundTrip() {
    Json rules = baseRules();
    rules["strategy"] = "distribute_by_key";
    rules["source_mode"] = "only_whitelisted";
    rules["destination_mode"] = "allow_any";
    rules["radius"] = 12.5f;
    rules["max_moves"] = 42;
    rules["sort_keys"] = Json::array({"color", "count_desc"});
    rules["rules"] = Json::array({{
        {"id", "wool"},
        {"match_type", "color"},
        {"pattern", "red"},
        {"destination_container_id", "red_buffer"},
        {"sort_by", "color"},
        {"priority", 5},
    }});

    const auto settings = settingsFromJson(rules);
    const auto dumped = settingsToJson(settings);

    CHECK_EQ(dumped.value("strategy", std::string{}), std::string{"distribute_by_key"});
    CHECK_EQ(dumped.value("source_mode", std::string{}), std::string{"only_whitelisted"});
    CHECK_EQ(dumped.value("destination_mode", std::string{}), std::string{"allow_any"});
    CHECK_EQ(dumped.value("max_moves", 0), 42);
    CHECK_EQ(dumped.at("sort_keys").size(), size_t{2});
    CHECK_EQ(dumped.at("rules").at(0).value("id", std::string{}), std::string{"wool"});

    // Re-parsing the dump must be a fixed point.
    CHECK(settingsToJson(settingsFromJson(dumped)) == dumped);
}

// --------------------------------------------------------------------------
// Matching
// --------------------------------------------------------------------------

void testGlobAndRegex() {
    const auto item = makeItem("minecraft:iron_ore", 1, 0, "gray", "Iron Ore");

    Rule glob;
    glob.id = "ores";
    glob.matchType = "item_id";
    glob.pattern = "*ore*";
    CHECK(itemMatches(item, glob));

    glob.pattern = "minecraft:*_ore";
    CHECK(itemMatches(item, glob));

    glob.pattern = "minecraft:gold_ore";
    CHECK(!itemMatches(item, glob));

    Rule byName;
    byName.id = "name";
    byName.matchType = "display_name";
    byName.pattern = "iron*";
    CHECK(itemMatches(item, byName));

    Rule regex;
    regex.id = "regex";
    regex.matchType = "regex:name";
    regex.pattern = ".*ore.*";
    CHECK(itemMatches(item, regex));

    // Case-insensitive on both sides.
    Rule upper;
    upper.id = "upper";
    upper.matchType = "item_id";
    upper.pattern = "MINECRAFT:IRON_ORE";
    CHECK(itemMatches(item, upper));

    // Unknown match types must never match (validateSettings flags them).
    Rule bogus;
    bogus.matchType = "nonsense";
    bogus.pattern = "*";
    CHECK(!itemMatches(item, bogus));

    // An accidentally empty pattern must never match, or one typo would move
    // the entire chest.
    Rule empty;
    empty.matchType = "item_id";
    CHECK(!itemMatches(item, empty));
}

void testPriorityAndDisabled() {
    Json rules = baseRules();
    rules["rules"] = Json::array({
        {{"id", "low"}, {"match_type", "item_id"}, {"pattern", "minecraft:*"}, {"priority", 90}},
        {{"id", "high"}, {"match_type", "item_id"}, {"pattern", "minecraft:dirt"}, {"priority", 10}},
        {{"id", "off"},
         {"match_type", "item_id"},
         {"pattern", "minecraft:dirt"},
         {"priority", 1},
         {"enabled", false}},
    });
    const auto settings = settingsFromJson(rules);

    const auto match = findMatch(makeItem("minecraft:dirt", 1, 0), settings);
    CHECK(match.has_value());
    CHECK_EQ(match->rule->id, std::string{"high"}); // disabled p1 skipped, p10 beats p90
}

// --------------------------------------------------------------------------
// Planning
// --------------------------------------------------------------------------

void testMergeIntoSameItemSlot() {
    const auto current = makeContainer("current", {makeItem("minecraft:stone", 1, 0)}, "chest", true);
    const auto nearby = makeContainer("nearby", {makeItem("minecraft:stone", 10, 3)});

    const auto plan = buildPlan(current, {nearby}, settingsFromJson(baseRules()));
    CHECK_EQ(plan.moves.size(), size_t{1});
    CHECK_EQ(plan.moves.at(0).fromContainerId, std::string{"nearby"});
    CHECK_EQ(plan.moves.at(0).toContainerId, std::string{"current"});
    CHECK_EQ(plan.moves.at(0).toSlot, 0);
    CHECK_EQ(plan.moves.at(0).count, 10);
    CHECK_EQ(plan.moves.at(0).reason, std::string{"default"});
}

void testRespectsStackLimit() {
    // Destination holds 60/64 stone: only 4 fit, the other 6 are reported.
    const auto current = makeContainer("current", {makeItem("minecraft:stone", 60, 0)}, "chest", true);
    const auto nearby = makeContainer("nearby", {makeItem("minecraft:stone", 10, 0)});

    const auto plan = buildPlan(current, {nearby}, settingsFromJson(baseRules()));
    CHECK_EQ(plan.moves.size(), size_t{1});
    CHECK_EQ(plan.moves.at(0).count, 4);
    CHECK_EQ(plan.warnings.size(), size_t{1});
    CHECK(plan.warnings.at(0).find("minecraft:stone") != std::string::npos);
}

void testFillsEmptySlot() {
    ItemStack emptySlot; // default ItemStack is an empty slot with maxStackSize 64
    emptySlot.slot = 1;
    const auto current = makeContainer("current",
                                       {makeItem("minecraft:stone", 1, 0), emptySlot}, "chest", true);
    const auto nearby = makeContainer("nearby", {makeItem("minecraft:dirt", 5, 0)});

    const auto plan = buildPlan(current, {nearby}, settingsFromJson(baseRules()));
    CHECK_EQ(plan.moves.size(), size_t{1});
    CHECK_EQ(plan.moves.at(0).toSlot, 1);
    CHECK_EQ(plan.moves.at(0).count, 5);
}

void testTwoSourcesDoNotOverflowOneSlot() {
    // Each source has 40 dirt, the destination has one empty slot (64):
    // 40 + 24 must be planned, never 40 + 40.
    ItemStack emptySlot;
    emptySlot.slot = 0;
    const auto current = makeContainer("current", {emptySlot}, "chest", true);
    const auto sourceA = makeContainer("a", {makeItem("minecraft:dirt", 40, 0)});
    const auto sourceB = makeContainer("b", {makeItem("minecraft:dirt", 40, 0)});

    const auto plan = buildPlan(current, {sourceA, sourceB}, settingsFromJson(baseRules()));
    int total = 0;
    for (const auto &move : plan.moves) {
        total += move.count;
    }
    CHECK_EQ(total, 64);
    CHECK(!plan.warnings.empty());
}

void testMaxMoves() {
    ItemStack emptySlot;
    emptySlot.slot = 1;
    const auto current = makeContainer("current", {emptySlot}, "chest", true);
    const auto nearby = makeContainer("nearby", {
                                                   makeItem("minecraft:dirt", 1, 0),
                                                   makeItem("minecraft:stone", 1, 1),
                                               });

    Json rules = baseRules();
    rules["max_moves"] = 1;
    const auto plan = buildPlan(current, {nearby}, settingsFromJson(rules));
    CHECK_EQ(plan.moves.size(), size_t{1});
    CHECK(!plan.warnings.empty());
    CHECK(plan.warnings.back().find("max_moves") != std::string::npos);
}

void testFilters() {
    const auto current = makeContainer("current",
                                       {makeItem("minecraft:stone", 0, 0), ItemStack{}}, "chest", true);

    const auto barrel = makeContainer("barrel", {makeItem("minecraft:dirt", 3, 0)}, "barrel");
    const auto shulker = makeContainer("shulker", {makeItem("minecraft:dirt", 3, 0)}, "shulker_box");
    const auto locked = makeContainer("locked", {makeItem("minecraft:dirt", 3, 0)}, "chest", false, false);

    auto settings = settingsFromJson(baseRules());
    CHECK(buildPlan(current, {barrel, shulker, locked}, settings).moves.empty());

    settings.includeBarrels = true;
    CHECK_EQ(buildPlan(current, {barrel}, settings).moves.size(), size_t{1});

    settings.includeShulkerBoxes = true;
    CHECK_EQ(buildPlan(current, {shulker}, settings).moves.size(), size_t{1});

    settings.respectWhitelist = false;
    CHECK_EQ(buildPlan(current, {locked}, settings).moves.size(), size_t{1});

    // include_current_container=false drops the open container entirely.
    settings = settingsFromJson(baseRules());
    settings.includeCurrentContainer = false;
    const auto plan = buildPlan(current, {barrel}, settings);
    CHECK(plan.moves.empty());
    CHECK(!plan.warnings.empty());
}

void testStrategySkipsCurrentAsSource() {
    // merge_into_current never drains the open container, even when the scan
    // result contains it too.
    const auto current = makeContainer("current",
                                       {makeItem("minecraft:stone", 10, 0), ItemStack{}}, "chest", true);
    CHECK(buildPlan(current, {current}, settingsFromJson(baseRules())).moves.empty());
}

void testDestinationRouting() {
    Json rules = baseRules();
    rules["destination_mode"] = "allow_any";
    rules["rules"] = Json::array({{
        {"id", "red"},
        {"match_type", "color"},
        {"pattern", "red"},
        {"destination_container_id", "red_buffer"},
        {"priority", 10},
    }});

    const auto current = makeContainer("current", {ItemStack{}}, "chest", true);
    ItemStack bufferSlot;
    bufferSlot.slot = 0;
    const auto redBuffer = makeContainer("red_buffer", {bufferSlot});
    const auto nearby = makeContainer("nearby", {makeItem("minecraft:red_wool", 4, 2, "red")});

    const auto plan = buildPlan(current, {nearby, redBuffer}, settingsFromJson(rules));
    CHECK_EQ(plan.moves.size(), size_t{1});
    CHECK_EQ(plan.moves.at(0).toContainerId, std::string{"red_buffer"});
    CHECK_EQ(plan.moves.at(0).reason, std::string{"red"});
    CHECK_EQ(plan.moves.at(0).count, 4);
}

void testMissingDestinationWarns() {
    Json rules = baseRules();
    rules["destination_mode"] = "allow_any";
    rules["rules"] = Json::array({{
        {"id", "ghost"},
        {"match_type", "item_id"},
        {"pattern", "minecraft:dirt"},
        {"destination_container_id", "not_there"},
    }});

    const auto current = makeContainer("current", {ItemStack{}}, "chest", true);
    const auto nearby = makeContainer("nearby", {makeItem("minecraft:dirt", 2, 0)});

    const auto plan = buildPlan(current, {nearby}, settingsFromJson(rules));
    CHECK_EQ(plan.moves.size(), size_t{1}); // falls back to the current container
    CHECK_EQ(plan.moves.at(0).toContainerId, std::string{"current"});
    bool sawWarning = false;
    for (const auto &warning : plan.warnings) {
        sawWarning = sawWarning || warning.find("not_there") != std::string::npos;
    }
    CHECK(sawWarning);
}

void testRuleSortByOverridesKey() {
    Json rules = baseRules();
    rules["rules"] = Json::array({{
        {"id", "wool"},
        {"match_type", "item_id"},
        {"pattern", "minecraft:*_wool"},
        {"sort_by", "color"},
    }});

    const auto current = makeContainer("current",
                                       {makeItem("minecraft:red_wool", 0, 0, "red"), ItemStack{}},
                                       "chest", true);
    const auto nearby = makeContainer("nearby", {
                                                   makeItem("minecraft:red_wool", 30, 0, "red"),
                                                   makeItem("minecraft:blue_wool", 30, 1, "blue"),
                                               });

    const auto plan = buildPlan(current, {nearby}, settingsFromJson(rules));
    CHECK_EQ(plan.moves.size(), size_t{2});
    for (const auto &move : plan.moves) {
        CHECK_EQ(move.reason, std::string{"wool"});
    }
}

// --------------------------------------------------------------------------
// Validation and rules file I/O
// --------------------------------------------------------------------------

void testValidate() {
    Json rules = baseRules();
    rules["rules"] = Json::array({
        {{"id", "ok"}, {"match_type", "item_id"}, {"pattern", "minecraft:dirt"}},
        {{"id", "ok"}, {"match_type", "item_id"}, {"pattern", "minecraft:stone"}}, // duplicate id
        {{"id", "empty"}, {"match_type", "item_id"}, {"pattern", ""}},             // never matches
        {{"id", "weird"}, {"match_type", "colour"}, {"pattern", "*"}},             // unknown type
        {{"id", "badregex"}, {"match_type", "regex:id"}, {"pattern", "a["}},       // invalid regex
        {{"id", "badsort"},
         {"match_type", "item_id"},
         {"pattern", "*"},
         {"sort_by", "nonsense"}},                                                  // unknown sort key
    });

    const auto problems = validateSettings(settingsFromJson(rules));
    CHECK_EQ(problems.size(), size_t{5});
}

void testRulesFileRoundTrip() {
    namespace fs = std::filesystem;
    const auto dir = fs::temp_directory_path() / "chestflow_core_test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    const auto path = dir / "rules.json";

    std::string error;
    const auto missing = loadRulesFile(path, error);
    CHECK(!error.empty());
    CHECK(missing.is_object());

    Json rules = settingsToJson(settingsFromJson(baseRules()));
    rules["rules"] = Json::array({{{"id", "x"}, {"pattern", "*"}, {"match_type", "item_id"}}});
    CHECK(saveRulesFile(path, rules).empty());
    CHECK(fs::exists(path));

    error.clear();
    const auto loaded = loadRulesFile(path, error);
    CHECK(error.empty());
    CHECK_EQ(loaded.at("rules").size(), size_t{1});

    // Malformed JSON is reported, not silently swallowed.
    fs::create_directories(dir, ec);
    const auto badPath = dir / "bad.json";
    if (std::FILE *file = std::fopen(badPath.string().c_str(), "wb")) {
        std::fputs("{ this is not json", file);
        std::fclose(file);
    }
    error.clear();
    CHECK(loadRulesFile(badPath, error).is_object());
    CHECK(!error.empty());

    fs::remove_all(dir, ec);
}

} // namespace

void testCollectShared() {
    auto settings = settingsFromJson(Json{{"strategy", "collect_shared"}});
    auto target = makeContainer("open", {makeItem("z", 60, 0), makeItem("", 0, 1)}, "chest", true);
    auto a = makeContainer("a", {makeItem("a", 3, 0), makeItem("unique", 2, 1)});
    auto b = makeContainer("b", {makeItem("a", 4, 0), makeItem("z", 8, 1)});
    CHECK(buildPlan(target, {a, a}, settings).moves.empty());
    b.dimensionId = "nether";
    CHECK(buildPlan(target, {a, b}, settings).moves.empty());
    b.dimensionId.clear();
    auto plan = buildPlan(target, {a, b}, settings);
    CHECK_EQ(plan.moves.size(), size_t{4});
    CHECK_EQ(plan.moves.at(0).toSlot, 1);
    CHECK_EQ(plan.moves.at(1).toSlot, 1);
    CHECK_EQ(plan.moves.at(2).count, 4);
    CHECK(plan.moves.back().swapSlots);
    CHECK_EQ(plan.moves.back().count, 7);
    CHECK_EQ(plan.warnings.size(), size_t{1});
    a.items[0].nbtHash = "custom";
    plan = buildPlan(target, {a, b}, settings);
    CHECK_EQ(plan.warnings.size(), size_t{2});
    CHECK_EQ(plan.moves.back().count, 4);
    settings.maxMoves = 1;
    CHECK_EQ(buildPlan(target, {a, b}, settings).moves.size(), size_t{1});
    settings.maxMoves = 20;
    target.items = {makeItem("z", 12, 0), makeItem("z", 8, 1)};
    for (auto &s : target.items) s.maxStackSize = 16;
    plan = buildPlan(target, {}, settings);
    CHECK_EQ(plan.moves.size(), size_t{1});
    CHECK_EQ(plan.moves.front().count, 4);
}

int main() {
    testCollectShared();
    testDefaults();
    testRoundTrip();
    testGlobAndRegex();
    testPriorityAndDisabled();
    testMergeIntoSameItemSlot();
    testRespectsStackLimit();
    testFillsEmptySlot();
    testTwoSourcesDoNotOverflowOneSlot();
    testMaxMoves();
    testFilters();
    testStrategySkipsCurrentAsSource();
    testDestinationRouting();
    testMissingDestinationWarns();
    testRuleSortByOverridesKey();
    testValidate();
    testRulesFileRoundTrip();

    if (gFailures == 0) {
        std::printf("core tests passed (%d checks)\n", gChecks);
        return 0;
    }
    std::printf("core tests FAILED: %d of %d checks\n", gFailures, gChecks);
    return 1;
}
