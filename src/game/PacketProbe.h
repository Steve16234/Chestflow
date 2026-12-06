// Runtime probe for the Minecraft PE item-stack request path.
//
// Why this exists: the sorter needs to know *how* the client sends a slot move
// before it can perform one. The SDK has no such API, so we hook the packet
// sender, dump the arguments of a real, player-made move, and use that as the
// template for the move path.
//
// The hook runs in-process through the SDK (pl::memory::hook), so it also works
// on ARM-translated emulators where Frida/ptrace cannot attach.
//
// IMPORTANT: there are no built-in addresses here on purpose. Every address
// comes from the version profile (config/versions/<version>.json) because the
// RVAs differ between builds - the ones for 1.26.66.1 are not valid for
// 1.26.52.3. Without a profile entry the probe refuses to install.
#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

#include <pl/memory/Hook.hpp>
#include <pl/memory/Signature.hpp>

namespace chestflow::probe {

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

// Installs the send probe. `signature` is a byte pattern from the version
// profile; `rva` is the fallback module-relative address (0 = none). Both empty
// means "this build was not mapped yet" and the probe stays uninstalled.
bool installSendProbe(const std::filesystem::path &dumpPath, std::string_view signature,
                      uintptr_t rva);

// Installs the ItemStackResponsePacket probe (success/failure of a request).
bool installResponseProbe(const std::filesystem::path &dumpPath, std::string_view signature,
                          uintptr_t rva);

// Installs the ContainerOpenPacket / ContainerClosePacket probes. These are how
// the mod learns that a container was opened: the packet handler sees the
// window id, container type and block position. Until the ABI is confirmed the
// probes only log the incoming arguments.
bool installContainerOpenProbe(const std::filesystem::path &dumpPath, std::string_view signature,
                               uintptr_t rva);
bool installContainerCloseProbe(const std::filesystem::path &dumpPath, std::string_view signature,
                                uintptr_t rva);

// Offsets the addRequestAction dump uses to interpret the captured objects.
// All -1 = dump raw pointers only. They come from the version profile so no
// structure layout is baked into the binary.
struct AddRequestActionShape {
    int pendingRequestOffset = -1;  // this + N     -> ItemStackRequest* being built
    int clientRequestIdOffset = -1; // request + N  -> int (must increase per request)
    int actionTypeOffset = -1;      // action + N   -> uint8_t ItemStackRequestActionType
    // ItemStackRequestActionTransferBase layout, verified by decompiling the
    // shared write() at 0xF87A058 on 1.26.52.3 (see docs/RE_1.26.52.3.md):
    int amountFlagOffset = -1;      // action + N   -> bool "has amount"
    int amountOffset = -1;          // action + N   -> uint8_t amount
    int descriptorOffset = -1;      // action + N   -> NetworkItemStackDescriptor
    int descriptorNetIdFlagOffset = -1; // descriptor + N -> bool "has net id"
    int descriptorNetIdOffset = -1; // descriptor + N -> uint32 ItemStackNetId
    int slotOffset = -1;            // action + N   -> uint8_t slot
    int netIdVariantOffset = -1;    // action + N   -> ItemStackNetIdVariant
    int secondDescriptorFlagOffset = -1; // action + N -> bool "has second half"
};

// Installs the ItemStackNetManagerClient::addRequestAction probe: the point where
// the client appends one action to the request it is building. This is the path
// the sorter reuses instead of serialising an ItemStackRequestPacket itself:
// the client owns clientRequestId sequencing and the server-side constraints.
bool installAddRequestActionProbe(const std::filesystem::path &dumpPath,
                                  std::string_view signature, uintptr_t rva,
                                  AddRequestActionShape shape);

// Installs the ItemStackNetManagerClient::_endRequest probe: the point where the
// finished request is handed to the packet sender. Logging both ends of a move
// shows the clientRequestId sequence and how many actions one user gesture makes.
bool installEndRequestProbe(const std::filesystem::path &dumpPath, std::string_view signature,
                             uintptr_t rva, AddRequestActionShape shape);

void removeSendProbe();
void removeResponseProbe();
void removeContainerProbes();
void removeAddRequestActionProbe();
void removeEndRequestProbe();
void removeAll();

bool sendProbeInstalled();
bool responseProbeInstalled();
bool addRequestActionProbeInstalled();

// Called from the container open/close hooks on the game thread when a real
// ContainerOpenPacket/ContainerClosePacket is observed. `open` is true on open.
// Keep the callback short and non-blocking: it runs inside a detour.
using ContainerStateCallback = void (*)(bool open, void *userData);
void setContainerStateCallback(ContainerStateCallback callback, void *userData);

// Last captured request. Safe to read from another thread.
CapturedRequest lastRequest();
CapturedRequest lastContainerOpen();

// Address the send probe resolved to (0 when unresolved) - handy in logs.
uintptr_t sendProbeAddress();
uintptr_t addRequestActionProbeAddress();

} // namespace chestflow::probe
