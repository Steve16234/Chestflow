// Runtime binding for the preloader SDK entry points.
//
// Why not link them directly: the launcher's libpreloader.so does not export
// every symbol the SDK headers declare. Linking them leaves undefined symbols in
// libchestflow.so, and one missing symbol makes the launcher's dlopen fail - the
// mod is then skipped silently, with no log and no crash. Resolving by name at
// runtime turns that into "this feature is unavailable", which we can log.
//
// The mangled names are part of the SDK's ABI, so they are spelled out here
// instead of taken from the headers (taking an address of the C++ function would
// recreate the undefined symbol).
#pragma once

#include <cstdint>
#include <string_view>

#include <pl/ModMenu.hpp>
#include <pl/memory/Hook.hpp>
#include <pl/memory/Signature.hpp>

namespace chestflow::sdk {

// True when the launcher exports `symbolName` (mangled). Diagnostic only.
[[nodiscard]] bool available(std::string_view symbolName);

// All calls below degrade instead of crashing when the symbol is missing:
// hook returns non-zero, unhook/register* return false, resolveSignature returns
// 0, unregister* do nothing.
int hook(pl::memory::FuncPtr target, pl::memory::FuncPtr detour, pl::memory::FuncPtr *originalFunc,
         pl::memory::HookPriority priority);
bool unhook(pl::memory::FuncPtr target, pl::memory::FuncPtr detour);
[[nodiscard]] uintptr_t resolveSignature(std::string_view signature, std::string_view moduleName);
bool registerModule(const pl::modmenu::ModuleInfo &info);
bool registerButton(const pl::modmenu::ButtonInfo &info);
void unregisterModule(std::string_view moduleId);
void unregisterButton(std::string_view buttonId);

// Human readable summary of which entry points resolved, for the startup log.
[[nodiscard]] std::string_view availabilityReport();

} // namespace chestflow::sdk
