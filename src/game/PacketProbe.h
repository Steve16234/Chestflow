// Runtime probe for Minecraft PE 1.26.66.1 (arm64) packet send function.
// Hooks the ItemStackRequestPacket sender at 0xC71BD50 and dumps arguments
// to logcat. This avoids Frida entirely: it uses the LeviLauncher mod SDK's
// own in-process hook, which works on real devices AND on ARM-translated
// emulators like MuMu, because the hook runs inside the translated process.
#pragma once

#include <cstdint>
#include <string>

#include <pl/memory/Hook.hpp>
#include <pl/memory/Signature.hpp>

namespace chest_sorter::probe {

inline constexpr const char *kSendSignature =
    "FF 43 05 D1 FD 7B 10 A9 FC 8B 00 F9 F8 5F 12 A9 F6 57 13 A9 F4 4F 14 A9";

// Runtime VA = base + RVA. RVA for this build (1.26.66.1 arm64):
inline constexpr uintptr_t kSendRva = 0xC71BD50;

bool installSendProbe();
void removeSendProbe();

// Last captured request info (read from your mod's update loop or log).
struct CapturedRequest {
    bool captured = false;
    uintptr_t packetPtr = 0;
    uintptr_t senderPtr = 0;
    uint64_t x0 = 0, x1 = 0, x2 = 0, x3 = 0;
    std::string hexDump;
};

CapturedRequest &lastRequest();

} // namespace chest_sorter::probe
