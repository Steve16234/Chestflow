#include "mod/Config.h"

#include "core/ChestSorterCore.h"

namespace clange_me {

// config.json is generated from the reflected struct (see Config.h) so it can
// never drift from the fields the mod actually reads. Sorting rules live in
// their own file (rules.json, see core::loadRulesFile) and are intentionally
// not duplicated here: extra keys would be dropped on the next rewrite.
nlohmann::ordered_json makeDefaultConfigJson() {
    return pl::config::defaultJson(ModConfig{});
}

// config.schema.json is the same reflected schema; it is shipped in the
// .levipack so the launcher can render a settings UI without the mod running.
nlohmann::ordered_json makeConfigSchemaJson() {
    return pl::config::schema(ModConfig{});
}

} // namespace clange_me
