// Runtime probe implementation. Uses only public SDK APIs (pl::memory::hook).
#include "game/PacketProbe.h"

#include <cstdio>
#include <sstream>

#include <pl/Logger.hpp>

// AArch64 calling convention: x0-x7 are arguments. We build a raw detour in
// inline asm by defining a normal C++ function; the compiler passes args in
// x0-x7, so our function signature with 8 uintptr_t params maps to x0-x7.
namespace chest_sorter::probe {
namespace {

pl::log::Logger &log() { return pl::log::Logger::getOrCreate("ChestProbe"); }

CapturedRequest gLast;
void *gOriginal = nullptr;
pl::memory::HookHandle gHook;
bool gInstalled = false;

uintptr_t gSendAddr = 0;

void dumpMemory(uintptr_t ptr, size_t len, std::string &out) {
    char line[64];
    for (size_t off = 0; off < len; off += 16) {
        std::snprintf(line, sizeof(line), "  +0x%03zx: ", off);
        out += line;
        for (size_t i = 0; i < 16 && off + i < len; i++) {
            unsigned char b = *reinterpret_cast<const unsigned char *>(ptr + off + i);
            std::snprintf(line, sizeof(line), "%02X ", b);
            out += line;
        }
        out += '\n';
    }
}

// Detour: x0..x7 are the original function's arguments.
void detour(uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3,
            uintptr_t a4, uintptr_t a5, uintptr_t a6, uintptr_t a7) {
    (void)a5;
    (void)a6;
    (void)a7;

    gLast.captured = true;
    gLast.senderPtr = a0;
    gLast.packetPtr = a1;
    gLast.x0 = a0;
    gLast.x1 = a1;
    gLast.x2 = a2;
    gLast.x3 = a3;

    // a1 is likely the packet object. Dump its first 128 bytes.
    std::ostringstream oss;
    oss << "\n=== ItemStackRequest send hooked @0x" << std::hex << gSendAddr << " ===\n";
    oss << "x0=" << a0 << " x1=" << a1 << " x2=" << a2 << " x3=" << a3 << "\n";
    oss << "x4=" << a4 << " (packet type string ptr often here)\n";
    if (a1) {
        oss << "packet@0x" << a1 << " first 128 bytes:\n";
        std::string dump;
        dumpMemory(a1, 128, dump);
        oss << dump;
    }
    log().info("{}", oss.str());

    // Call the original function with all 8 args.
    using Fn = void (*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t,
                        uintptr_t, uintptr_t, uintptr_t, uintptr_t);
    if (gOriginal) {
        reinterpret_cast<Fn>(gOriginal)(a0, a1, a2, a3, a4, a5, a6, a7);
    }
}

} // namespace

bool installSendProbe() {
    if (gInstalled) return true;

    // 1) Try signature resolution first (works across small version drift).
    uintptr_t addr = pl::memory::resolveSignature(kSendSignature, "libminecraftpe.so");

    // 2) Fallback: module base + fixed RVA for this exact build.
    if (addr == 0) {
        // resolveSignature can also accept a symbol name; the fixed RVA
        // fallback needs the module base. Use GlossHook's lib mapping helper
        // via resolveSignature with a wildcard is unreliable, so require the
        // signature here. Adjust kSendRva/base lookup if your SDK exposes one.
        (void)kSendRva;
    }
    if (addr == 0) {
        log().warn("Send probe signature not found; probe not installed");
        return false;
    }

    gSendAddr = addr;
    gOriginal = nullptr;
    gHook = pl::memory::HookHandle(
        reinterpret_cast<pl::memory::FuncPtr>(addr),
        reinterpret_cast<pl::memory::FuncPtr>(&detour),
        reinterpret_cast<pl::memory::FuncPtr *>(&gOriginal),
        pl::memory::HookPriority::Highest);
    gInstalled = gHook.installed();
    if (gInstalled) {
        log().info("Send probe installed at 0x{}", static_cast<const void *>(addr));
    } else {
        log().warn("Failed to install send probe at 0x{}", static_cast<const void *>(addr));
    }
    return gInstalled;
}

bool removeSendProbe() {
    if (!gInstalled) return true;
    gHook.reset();
    gOriginal = nullptr;
    gInstalled = false;
    return true;
}

CapturedRequest &lastRequest() { return gLast; }

} // namespace chest_sorter::probe
