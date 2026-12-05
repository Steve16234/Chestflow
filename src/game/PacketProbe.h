// Runtime probe for the Minecraft PE (arm64) item-stack request path.
//
// Why this exists: the sorter needs to know *how* the client sends a slot move
// before it can perform one. The SDK has no such API, so we hook the packet
// sender we located during static analysis
// (docs/REQUEST_PATH_1.26.66.1.md), dump the arguments of a real, player-made
// move, and use that as the template for GameBridge::executeMove.
//
// The hook runs in-process through the SDK (pl::memory::hook), so it also works
// on ARM-translated emulators (MuMu & friends) where Frida/ptrace cannot attach.
// It is dev-only: gated behind ModConfig::enablePacketProbe.
#pragma once

#include <cstdint>
#include <filesystem>
#include <string>

#include <pl/memory/Hook.hpp>
#include <pl/memory/Signature.hpp>

namespace chest_sorter::probe {

// Prologue of the sender in 1.26.66.1 arm64 (see docs/IDA_REQUEST.txt).
inline constexpr const char *kSendSignature =
    "FF 43 05 D1 FD 7B 10 A9 FC 8B 00 F9 F8 5F 12 A9 F6 57 13 A9 F4 4F 14 A9";

// Runtime VA = module base + RVA. Used as a fallback when the signature no
// longer matches (small updates still keep the layout).
inline constexpr uintptr_t kSendRva = 0xC71BD50;

// ItemStackResponsePacket handler: lets us confirm whether the local server
// accepted a request. Only hooked when a response signature is supplied.
inline constexpr uintptr_t kResponseRva = 0xDBA70CC;

struct CapturedRequest {
    bool captured = false;
    unsigned long long count = 0;
    uintptr_t packetPtr = 0;
    uintptr_t senderPtr = 0;
    uint64_t x0 = 0, x1 = 0, x2 = 0, x3 = 0;
    uint64_t x4 = 0, x5 = 0, x6 = 0, x7 = 0;
    std::string hexDump;

    void reset() { *this = CapturedRequest{}; }
};

// Initialises the probe logger to append to `logFile` as well as logcat. Call
// this once during mod load so probe messages land in the same file as the
// mod's own log.
void initLogFile(const std::filesystem::path &logFile);

// Installs the send probe. `dumpPath` receives an appended text dump of every
// capture (pass an empty path to only log through the SDK logger).
bool installSendProbe(const std::filesystem::path &dumpPath = {});

// Installs the ItemStackResponsePacket probe (success/failure of a request).
bool installResponseProbe(const std::filesystem::path &dumpPath = {});

void removeSendProbe();
void removeResponseProbe();
void removeAll();

bool sendProbeInstalled();
bool responseProbeInstalled();

// Last captured request. Safe to read from another thread.
CapturedRequest lastRequest();

// Address the send probe resolved to (0 when unresolved) - handy in logs.
uintptr_t sendProbeAddress();

} // namespace chest_sorter::probe
