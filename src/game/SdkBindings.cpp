#include "game/SdkBindings.h"

#include <dlfcn.h>

#include <string>

namespace chestflow::sdk {
namespace {

constexpr const char *kHookSymbol = "_ZN2pl6memory4hookEPvS1_PS1_NS0_12HookPriorityE";
constexpr const char *kUnhookSymbol = "_ZN2pl6memory6unhookEPvS1_";
constexpr const char *kResolveSignatureSymbol =
    "_ZN2pl6memory16resolveSignatureENSt6__ndk117basic_string_viewIcNS1_11char_traitsIcEEEES5_";
constexpr const char *kRegisterModuleSymbol = "_ZN2pl7modmenu14registerModuleERKNS0_10ModuleInfoE";
constexpr const char *kRegisterButtonSymbol = "_ZN2pl7modmenu14registerButtonERKNS0_10ButtonInfoE";
constexpr const char *kUnregisterModuleSymbol =
    "_ZN2pl7modmenu16unregisterModuleENSt6__ndk117basic_string_viewIcNS1_11char_traitsIcEEEE";
constexpr const char *kUnregisterButtonSymbol =
    "_ZN2pl7modmenu16unregisterButtonENSt6__ndk117basic_string_viewIcNS1_11char_traitsIcEEEE";

using HookFn = int (*)(pl::memory::FuncPtr, pl::memory::FuncPtr, pl::memory::FuncPtr *,
                       pl::memory::HookPriority);
using UnhookFn = bool (*)(pl::memory::FuncPtr, pl::memory::FuncPtr);
using ResolveSignatureFn = uintptr_t (*)(std::string_view, std::string_view);
using RegisterModuleFn = bool (*)(const pl::modmenu::ModuleInfo &);
using RegisterButtonFn = bool (*)(const pl::modmenu::ButtonInfo &);
using UnregisterFn = void (*)(std::string_view);

// The launcher already has libpreloader.so mapped; dlopen only bumps the
// reference count and hands back the same handle, which works even when the
// launcher loaded it privately (dlsym(RTLD_DEFAULT) would not see it then).
void *preloaderHandle() {
    static void *handle = dlopen("libpreloader.so", RTLD_NOW | RTLD_GLOBAL);
    return handle;
}

void *lookup(const char *symbol) {
    if (void *handle = preloaderHandle()) {
        return dlsym(handle, symbol);
    }
    return nullptr;
}

template <typename Fn>
Fn typed(const char *symbol) {
    static_assert(sizeof(Fn) == sizeof(void *), "function pointer size");
    return reinterpret_cast<Fn>(lookup(symbol));
}

} // namespace

bool available(std::string_view symbolName) {
    const std::string name{symbolName};
    return lookup(name.c_str()) != nullptr;
}

int hook(pl::memory::FuncPtr target, pl::memory::FuncPtr detour, pl::memory::FuncPtr *originalFunc,
         pl::memory::HookPriority priority) {
    static const auto fn = typed<HookFn>(kHookSymbol);
    if (fn == nullptr) {
        return -1;
    }
    return fn(target, detour, originalFunc, priority);
}

bool unhook(pl::memory::FuncPtr target, pl::memory::FuncPtr detour) {
    static const auto fn = typed<UnhookFn>(kUnhookSymbol);
    if (fn == nullptr) {
        return false;
    }
    return fn(target, detour);
}

uintptr_t resolveSignature(std::string_view signature, std::string_view moduleName) {
    static const auto fn = typed<ResolveSignatureFn>(kResolveSignatureSymbol);
    if (fn == nullptr) {
        return 0;
    }
    return fn(signature, moduleName);
}

bool registerModule(const pl::modmenu::ModuleInfo &info) {
    static const auto fn = typed<RegisterModuleFn>(kRegisterModuleSymbol);
    if (fn == nullptr) {
        return false;
    }
    return fn(info);
}

bool registerButton(const pl::modmenu::ButtonInfo &info) {
    static const auto fn = typed<RegisterButtonFn>(kRegisterButtonSymbol);
    if (fn == nullptr) {
        return false;
    }
    return fn(info);
}

void unregisterModule(std::string_view moduleId) {
    static const auto fn = typed<UnregisterFn>(kUnregisterModuleSymbol);
    if (fn != nullptr) {
        fn(moduleId);
    }
}

void unregisterButton(std::string_view buttonId) {
    static const auto fn = typed<UnregisterFn>(kUnregisterButtonSymbol);
    if (fn != nullptr) {
        fn(buttonId);
    }
}

std::string_view availabilityReport() {
    static const std::string report = [] {
        std::string out;
        const auto add = [&out](const char *label, const char *symbol) {
            out += label;
            out += (lookup(symbol) != nullptr) ? "=ok " : "=MISSING ";
        };
        add("hook", kHookSymbol);
        add("unhook", kUnhookSymbol);
        add("resolveSignature", kResolveSignatureSymbol);
        add("registerModule", kRegisterModuleSymbol);
        add("registerButton", kRegisterButtonSymbol);
        add("unregisterModule", kUnregisterModuleSymbol);
        add("unregisterButton", kUnregisterButtonSymbol);
        return out;
    }();
    return report;
}

} // namespace chestflow::sdk
