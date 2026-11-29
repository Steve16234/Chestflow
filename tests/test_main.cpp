#include "core/ChestSorterCore.h"

#include <cassert>
#include <iostream>

int main() {
    using namespace chest_sorter::core;

    Json rules = Json::object();
    rules["strategy"] = "merge_into_current";
    rules["sort_keys"] = Json::array({"item_id"});
    rules["rules"] = Json::array();
    auto settings = settingsFromJson(rules);

    ContainerSnapshot current;
    current.id = "current";
    current.isCurrent = true;
    current.items = {{"minecraft:stone", "Stone", "", 1, 64, 0, 0, "", 0, false}};

    ContainerSnapshot nearby;
    nearby.id = "nearby";
    nearby.items = {{"minecraft:stone", "Stone", "", 10, 64, 0, 0, "", 0, false},
                    {"minecraft:dirt", "Dirt", "", 3, 64, 0, 0, "", 1, false}};

    auto plan = buildPlan(current, {nearby}, settings);
    assert(plan.moves.size() == 2);
    assert(plan.moves[0].toContainerId == "current");
    assert(plan.moves[0].count == 10);
    assert(plan.moves[1].toContainerId == "current");
    assert(plan.moves[1].count == 3);

    Json redRule = Json::object();
    redRule["id"] = "red";
    redRule["match_type"] = "color";
    redRule["pattern"] = "red";
    redRule["destination_container_id"] = "red_buffer";
    rules["rules"] = Json::array({redRule});
    rules["destination_mode"] = "allow_any";
    rules["sort_keys"] = Json::array({"color", "item_id"});
    settings = settingsFromJson(rules);

    ContainerSnapshot redBuffer;
    redBuffer.id = "red_buffer";
    redBuffer.items = {ItemStack{}};

    ItemStack redWool;
    redWool.itemId = "minecraft:red_wool";
    redWool.color = "red";
    redWool.count = 4;
    redWool.slot = 2;
    nearby.items = {redWool};

    plan = buildPlan(current, {nearby, redBuffer}, settings);
    assert(plan.moves.size() == 1);
    assert(plan.moves[0].toContainerId == "red_buffer");
    assert(plan.moves[0].count == 4);

    // Regex match on display name.
    Json regexRule = Json::object();
    regexRule["id"] = "regex_name";
    regexRule["match_type"] = "regex:name";
    regexRule["pattern"] = ".*stone.*";
    rules["rules"] = Json::array({regexRule});
    rules["destination_mode"] = "current_only";
    settings = settingsFromJson(rules);
    ItemStack stone;
    stone.itemId = "minecraft:stone";
    stone.displayName = "Smooth Stone";
    stone.count = 2;
    stone.slot = 0;
    nearby.items = {stone};
    plan = buildPlan(current, {nearby}, settings);
    assert(plan.moves.size() == 1);
    assert(plan.moves[0].reason == "regex_name");

    std::cout << "core tests passed\n";
    return 0;
}
