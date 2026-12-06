#include "game/PacketProbe.h"

#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string_view>
#include <vector>

#include <fcntl.h>
#include <sys/uio.h>
#include <unistd.h>

#include "util/FileLogger.h"
#include "game/SdkBindings.h"

namespace chestflow::probe {
namespace {

// Writes to both logcat and the mod's log file. Initialised by enable() with
// the same file the mod logger uses, so all messages land in one place.
FileLogger &log() {
    static FileLogger instance;
    return instance;
}

// Only the first captures are interesting; after that a probe would just spam
// logcat every time the player touches a chest.
// Android arm64 heap pointers carry a top-byte tag (TBI). The CPU ignores that
// byte when dereferencing, but /proc/self/maps lists untagged ranges and
// pread(/proc/self/mem) takes a byte offset that is never untagged - which is
// why 0xb4000070... looked "unmapped" in the earlier logs.
constexpr uintptr_t kPointerTagMask = 0x00FFFFFFFFFFFFFFULL;

uintptr_t untag(uintptr_t pointer) { return pointer & kPointerTagMask; }

constexpr unsigned long long kMaxDumps = 16;
constexpr size_t kDumpBytes = 256;
constexpr size_t kDumpArgs = 8;

struct ProbeState {
    const char *name = "";
    std::atomic<uintptr_t> address{0};
    void *original = nullptr;
        pl::memory::FuncPtr detour = nullptr;
    bool installed = false;
    std::mutex mutex;
    CapturedRequest captured;
    std::filesystem::path dumpPath;
};

ProbeState gSend{.name = "send"};
ProbeState gResponse{.name = "response"};
ProbeState gContainerOpen{.name = "containerOpen"};
ProbeState gContainerClose{.name = "containerClose"};
ProbeState gAddRequestAction{.name = "addRequestAction"};
ProbeState gEndRequest{.name = "endRequest"};

AddRequestActionShape gAddRequestShape;

// Optional notification when a container is opened/closed. Registered by the
// mod so it can show/hide the sort button without polling.
ContainerStateCallback gContainerCallback = nullptr;
void *gContainerCallbackData = nullptr;

void notifyContainerState(bool open) {
    if (gContainerCallback) {
        gContainerCallback(open, gContainerCallbackData);
    }
}

std::mutex &captureMutex() { return gSend.mutex; } // all states share one lock

// ---------------------------------------------------------------------------
// /proc/self/maps helpers
// ---------------------------------------------------------------------------

// One parsed snapshot of /proc/self/maps. Every helper below takes it as an
// argument instead of reopening the file, because a single dump used to parse
// the whole file five times (isReadable, permsAt, nearestMappings, describe...)
// from inside a hook on the game thread.
struct MapSnapshot {
    struct Range {
        uintptr_t start;
        uintptr_t stop;
        std::string perms;
    };
    std::vector<Range> ranges;

    // Returns the mapping holding `address`, or nullptr when it is unmapped.
    const Range *find(uintptr_t address) const {
        address = untag(address);
        for (const auto &range : ranges) {
            if (address >= range.start && address < range.stop) {
                return &range;
            }
        }
        return nullptr;
    }

    // True only when [address, address+length) lies inside one readable mapping.
    bool readable(uintptr_t address, size_t length) const {
        address = untag(address);
        if (address == 0) {
            return false;
        }
        const uintptr_t end = address + length;
        if (end < address) {
            return false; // overflow
        }
        const auto *range = find(address);
        return range != nullptr && !range->perms.empty() && range->perms[0] == 'r' && end <= range->stop;
    }

    // Permission string of the mapping holding `address`, or "?" when unmapped.
    std::string permsAt(uintptr_t address) const {
        const auto *range = find(address);
        return range ? range->perms : std::string{"?"};
    }

    // Closest mapped ranges below and above `address`, for pointers the maps
    // file does not list. Tells us whether the value is merely mistyped or
    // really lives outside this address space.
    std::string nearest(uintptr_t address) const {
        address = untag(address);
        uintptr_t bestBelow = 0;
        uintptr_t bestAbove = ~uintptr_t{0};
        for (const auto &range : ranges) {
            if (range.start < address && range.start > bestBelow) {
                bestBelow = range.start;
            }
            if (range.start > address && range.start < bestAbove) {
                bestAbove = range.start;
            }
        }
        std::ostringstream out;
        out << "prev=0x" << std::hex << bestBelow << " next=0x" << bestAbove;
        return out.str();
    }
};

MapSnapshot readMapSnapshot() {
    MapSnapshot snapshot;
    std::ifstream maps("/proc/self/maps");
    if (!maps) {
        return snapshot;
    }
    std::string line;
    while (std::getline(maps, line)) {
        std::istringstream fields(line);
        std::string range;
        std::string perms;
        if (!(fields >> range >> perms) || perms.size() < 2) {
            continue;
        }
        const auto dash = range.find('-');
        if (dash == std::string::npos) {
            continue;
        }
        snapshot.ranges.push_back({
            static_cast<uintptr_t>(std::strtoull(range.substr(0, dash).c_str(), nullptr, 16)),
            static_cast<uintptr_t>(std::strtoull(range.substr(dash + 1).c_str(), nullptr, 16)),
            perms,
        });
    }
    return snapshot;
}

// Returns true only when [address, address+length) sits inside a readable
// mapping. Dumping a bogus pointer would otherwise kill the game with a
// SIGSEGV, which is much harder to diagnose than a skipped dump.
bool isReadable(uintptr_t address, size_t length) {
    return readMapSnapshot().readable(address, length);
}

// Permission string ("rw-p", "r--p", ...) of the mapping holding `address`, or
// "?" when it is unmapped. Diagnostic only: it explains a skipped dump without
// risking a SIGSEGV.
std::string permsAt(uintptr_t address) {
    return readMapSnapshot().permsAt(address);
}

// Closest mapped ranges below and above `address`.
std::string nearestMappings(uintptr_t address) {
    return readMapSnapshot().nearest(address);
}

// Load bias of a mapped shared object: mapping start minus file offset, which
// is the value the linker used as base when relocating the ELF.
uintptr_t locateModuleBase(std::string_view moduleName) {
    if (moduleName.empty()) {
        return 0;
    }
    std::ifstream maps("/proc/self/maps");
    if (!maps) {
        return 0;
    }

    uintptr_t base = 0;
    std::string line;
    while (std::getline(maps, line)) {
        if (line.find(moduleName) == std::string::npos) {
            continue;
        }
        std::istringstream fields(line);
        std::string range;
        std::string perms;
        std::string offset;
        if (!(fields >> range >> perms >> offset)) {
            continue;
        }
        const auto dash = range.find('-');
        if (dash == std::string::npos) {
            continue;
        }
        const auto start = static_cast<uintptr_t>(std::strtoull(range.substr(0, dash).c_str(), nullptr, 16));
        const auto fileOffset = static_cast<uintptr_t>(std::strtoull(offset.c_str(), nullptr, 16));
        if (start < fileOffset) {
            continue;
        }
        const auto candidate = start - fileOffset;
        if (base == 0 || candidate < base) {
            base = candidate;
        }
    }
    return base;
}

std::string hexDumpOfBuffer(const unsigned char *bytes, size_t length, uintptr_t baseAddress) {
    std::string out;
    out.reserve(length * 3 + length / 16 * 8 + 16);
    char line[80];
    for (size_t offset = 0; offset < length; offset += 16) {
        std::snprintf(line, sizeof(line), "  +0x%03zx: ", offset);
        out += line;
        for (size_t i = 0; i < 16 && offset + i < length; ++i) {
            std::snprintf(line, sizeof(line), "%02X ", static_cast<unsigned>(bytes[offset + i]));
            out += line;
        }
        out += '\n';
    }
    (void)baseAddress;
    return out;
}

std::string hexDumpOf(uintptr_t address, size_t length) {
    std::vector<unsigned char> buffer(length);
    std::memcpy(buffer.data(), reinterpret_cast<const void *>(untag(address)), length);
    return hexDumpOfBuffer(buffer.data(), length, address);
}

// Reads memory without ever trusting the address with a plain dereference.
//
// Three strategies, cheapest first, because none of them works everywhere:
//   1. pread /proc/self/mem  - EFAULT instead of a fault, but SELinux can deny it
//      (0.2.2 shipped with only this and every dump came back empty)
//   2. process_vm_readv      - same guarantee, different permission check
//   3. /proc/self/maps gate + memcpy - what worked before; only safe when the
//      range is actually known to be readable
//
// `used` (optional) receives the strategy that produced the bytes, so a failed
// dump can say which paths were tried rather than leaving it to guesswork.
bool readMemory(uintptr_t address, void *out, size_t length, const MapSnapshot &maps,
                const char **used = nullptr) {
    address = untag(address);
    if (address == 0 || length == 0) {
        return false;
    }

    if (const int fd = ::open("/proc/self/mem", O_RDONLY); fd >= 0) {
        const auto got = ::pread(fd, out, length, static_cast<off_t>(address));
        ::close(fd);
        if (got == static_cast<ssize_t>(length)) {
            if (used) {
                *used = "proc-mem";
            }
            return true;
        }
    }

    struct iovec local{.iov_base = out, .iov_len = length};
    struct iovec remote{.iov_base = reinterpret_cast<void *>(address), .iov_len = length};
    if (::process_vm_readv(::getpid(), &local, 1, &remote, 1, 0) == static_cast<ssize_t>(length)) {
        if (used) {
            *used = "vm-readv";
        }
        return true;
    }

    if (maps.readable(address, length)) {
        std::memcpy(out, reinterpret_cast<const void *>(address), length);
        if (used) {
            *used = "memcpy";
        }
        return true;
    }
    return false;
}

// Convenience overload for callers that do not hold a snapshot yet.
bool readMemory(uintptr_t address, void *out, size_t length) {
    const auto maps = readMapSnapshot();
    return readMemory(address, out, length, maps);
}

// One-shot report of which read strategies work for `address`. /proc/self/mem
// being denied on some launcher builds is why 0.2.2 lost every dump, so the
// probe states it explicitly instead of leaving it to guesswork.
std::string describeReadStrategies(uintptr_t address, const MapSnapshot &maps) {
    address = untag(address);
    std::ostringstream out;
    unsigned char byte = 0;

    bool memOk = false;
    if (const int fd = ::open("/proc/self/mem", O_RDONLY); fd >= 0) {
        memOk = ::pread(fd, &byte, 1, static_cast<off_t>(address)) == 1;
        ::close(fd);
    }
    out << "mem=" << (memOk ? "ok" : "fail");

    struct iovec local{.iov_base = &byte, .iov_len = 1};
    struct iovec remote{.iov_base = reinterpret_cast<void *>(address), .iov_len = 1};
    const auto vmRead = ::process_vm_readv(::getpid(), &local, 1, &remote, 1, 0);
    out << " vm=" << (vmRead == 1 ? "ok" : "fail");
    out << " maps=" << (maps.readable(address, 1) ? "ok" : "fail");
    out << " err=" << std::strerror(errno);
    return out.str();
}

std::string hexDumpSafe(uintptr_t address, size_t length, const MapSnapshot &maps,
                        const char **used = nullptr) {
    std::vector<unsigned char> buffer(length);
    if (!readMemory(address, buffer.data(), length, maps, used)) {
        return {};
    }
    return hexDumpOfBuffer(buffer.data(), length, address);
}

std::string hexDumpSafe(uintptr_t address, size_t length) {
    const auto maps = readMapSnapshot();
    return hexDumpSafe(address, length, maps);
}

void appendDump(const std::filesystem::path &path, const std::string &text) {
    if (path.empty()) {
        return;
    }
    std::error_code ec;
    if (!path.parent_path().empty()) {
        std::filesystem::create_directories(path.parent_path(), ec);
    }
    std::ofstream stream(path, std::ios::binary | std::ios::app);
    if (stream) {
        stream << text;
    }
}

// ---------------------------------------------------------------------------
// Capture
// ---------------------------------------------------------------------------

void record(ProbeState &state, std::mutex &mutex, const uintptr_t (&args)[kDumpArgs]) {
    std::lock_guard<std::mutex> lock(mutex);

    auto &captured = state.captured;
    captured.captured = true;
    ++captured.count;
    captured.senderPtr = args[0];
    captured.packetPtr = args[1];
    captured.x0 = args[0];
    captured.x1 = args[1];
    captured.x2 = args[2];
    captured.x3 = args[3];
    captured.x4 = args[4];
    captured.x5 = args[5];
    captured.x6 = args[6];
    captured.x7 = args[7];

    if (captured.count > kMaxDumps) {
        return;
    }

    // x1 looks like the packet object in every call site we disassembled; dump
    // it if it is readable, otherwise fall back to x0.
    uintptr_t payload = args[1];
    if (!isReadable(payload, 64)) {
        payload = args[0];
    }
    captured.hexDump = isReadable(payload, kDumpBytes) ? hexDumpOf(payload, kDumpBytes) : std::string{};

    std::ostringstream oss;
    oss << "=== " << state.name << " probe #" << captured.count << " @0x" << std::hex
        << state.address.load() << " ===\n"
        << std::dec << "x0=0x" << std::hex << args[0] << " x1=0x" << args[1] << " x2=0x" << args[2]
        << " x3=0x" << args[3] << "\n"
        << "x4=0x" << args[4] << " x5=0x" << args[5] << " x6=0x" << args[6] << " x7=0x" << args[7] << "\n"
        << std::dec;
    if (!captured.hexDump.empty()) {
        oss << "payload@0x" << std::hex << payload << std::dec << " (first " << kDumpBytes << " bytes):\n"
            << captured.hexDump;
    } else {
        oss << "payload not readable; dump skipped\n";
    }

    log().info("{}", oss.str());
    appendDump(state.dumpPath, oss.str());
}

// The addRequestAction dump is the one that has to follow pointers, because the
// interesting state is not in the arguments but behind `this`:
//
//   this + pendingRequestOffset      -> ItemStackRequest* under construction
//   request + clientRequestIdOffset  -> int, must increase per request or the
//                                       server drops it
//   action + actionTypeOffset        -> ItemStackRequestActionType (1 byte)
//
// Only offsets present in the version profile are followed, so a profile
// without them still produces a usable raw dump.
//
// Layout of ItemStackRequestActionTransferBase on 1.26.52.3 (decompiled from the
// write() every Take/Place shares, 0xF87A058):
//
//   +0x08 u8  type        0=Take 1=Place 2=Swap (ItemStackRequestActionType)
//   +0x09 u8  hasSecond   writes a second descriptor/slot/variant block
//   +0x0A u8  hasAmount
//   +0x0B u8  amount
//   +0x10    NetworkItemStackDescriptor: +0 u8 kind, +4 u32 itemId, +8 u8 hasNetId
//   +0x1C u8  slot
//   +0x20    ItemStackNetIdVariant (int tag at +0x10 of it = 0/1/2, then net id)
//   +0x38    second descriptor (if hasSecond), +0x44 slot, +0x48 variant
//
// A "move one stack" is one Take(source slot) followed by one Place(target
// slot); both actions carry the same request id.
void recordAddRequest(const uintptr_t (&args)[kDumpArgs]) {
    std::lock_guard<std::mutex> lock(captureMutex());

    auto &captured = gAddRequestAction.captured;
    captured.captured = true;
    ++captured.count;
    captured.senderPtr = args[0];
    captured.packetPtr = args[1];
    captured.x0 = args[0];
    captured.x1 = args[1];
    captured.x2 = args[2];
    captured.x3 = args[3];
    captured.x4 = args[4];
    captured.x5 = args[5];
    captured.x6 = args[6];
    captured.x7 = args[7];

    if (captured.count > kMaxDumps) {
        return;
    }

    // One maps parse for the whole dump, instead of one per helper call.
    const auto maps = readMapSnapshot();

    std::ostringstream oss;
    oss << "=== addRequestAction probe #" << captured.count << " @0x" << std::hex
        << gAddRequestAction.address.load() << " ===\n"
        << "x0(this)=0x" << args[0] << " x1=0x" << args[1] << " x2=0x" << args[2]
        << " x3=0x" << args[3] << "\n";
    if (captured.count == 1) {
        // Which read paths this build of the launcher allows, for `this` and for
        // the action pointer: they differ, and that is exactly what broke 0.2.2.
        oss << "read strategies: this(" << describeReadStrategies(args[0], maps) << ") action("
            << describeReadStrategies(args[2], maps) << ")\n";
        oss << "maps entries=" << std::dec << maps.ranges.size() << "\n";
    }

    // Everything below reads through /proc/self/mem, so a register value that is
    // not a pointer (x2 may hold a small by-value struct) fails the read instead
    // of faulting the game.
    if (gAddRequestShape.pendingRequestOffset >= 0) {
        const auto slot = static_cast<uintptr_t>(gAddRequestShape.pendingRequestOffset);
        uintptr_t request = 0;
        const char *used = nullptr;
        if (readMemory(args[0] + slot, &request, sizeof(request), maps, &used)) {
            oss << "pending request (this+0x" << std::hex << slot << ")=0x" << request << " via "
                << (used ? used : "?") << " perms=" << maps.permsAt(request);
            int clientRequestId = 0;
            if (gAddRequestShape.clientRequestIdOffset >= 0 &&
                readMemory(request + static_cast<uintptr_t>(gAddRequestShape.clientRequestIdOffset),
                           &clientRequestId, sizeof(clientRequestId), maps)) {
                oss << " clientRequestId=" << std::dec << clientRequestId;
            }
            oss << "\n";
            const auto requestDump = hexDumpSafe(request, 0x40, maps);
            if (!requestDump.empty()) {
                oss << "pending request dump:\n" << requestDump;
            }
        } else {
            oss << "pending request (this+0x" << std::hex << slot << ") unreadable\n";
        }
    }

    // Argument roles, from disassembling the single caller at 0x10047AF4 and the
    // value-type builder at 0xF886590:
    //   x1 -> ItemStackRequestId (16 bytes: tag 0x13015DF0 at +0, int id at +8)
    //   x2 -> ItemStackRequestAction* (the object addRequestAction appends)
    {
        const auto pointer = args[1];
        const auto perms = maps.permsAt(pointer);
        oss << "requestId=0x" << std::hex << pointer << " perms=" << perms;
        int requestId = 0;
        if (readMemory(pointer + 0x08, &requestId, sizeof(requestId), maps)) {
            oss << " id=" << std::dec << requestId;
        }
        oss << "\n" << hexDumpSafe(pointer, 0x10, maps);
    }

    const auto action = args[2];
    const auto actionPerms = maps.permsAt(action);
    oss << "action=0x" << std::hex << action << " perms=" << actionPerms;
    if (actionPerms == "?") {
        oss << " (" << maps.nearest(action) << ")";
    }
    oss << "\n";

    // Decoded fields first: the raw dump stays below for anything the decoder
    // does not know yet.
    if (gAddRequestShape.actionTypeOffset >= 0) {
        unsigned char actionType = 0;
        if (readMemory(action + static_cast<uintptr_t>(gAddRequestShape.actionTypeOffset),
                       &actionType, 1, maps)) {
            oss << "  type=" << static_cast<int>(actionType);
            switch (actionType) {
            case 0: oss << " (Take)"; break;
            case 1: oss << " (Place)"; break;
            case 2: oss << " (Swap)"; break;
            case 3: oss << " (Drop)"; break;
            case 4: oss << " (Destroy)"; break;
            default: oss << " (other)"; break;
            }
            oss << "\n";
        }
    }
    if (gAddRequestShape.descriptorOffset >= 0) {
        const auto descriptor = action + static_cast<uintptr_t>(gAddRequestShape.descriptorOffset);
        unsigned char kind = 0;
        std::uint32_t itemId = 0;
        unsigned char hasNetId = 0;
        std::uint32_t netId = 0;
        readMemory(descriptor, &kind, 1, maps);
        readMemory(descriptor + 4, &itemId, sizeof(itemId), maps);
        if (gAddRequestShape.descriptorNetIdFlagOffset >= 0) {
            readMemory(descriptor + static_cast<uintptr_t>(gAddRequestShape.descriptorNetIdFlagOffset),
                       &hasNetId, 1, maps);
        }
        if (gAddRequestShape.descriptorNetIdOffset >= 0) {
            readMemory(descriptor + static_cast<uintptr_t>(gAddRequestShape.descriptorNetIdOffset),
                       &netId, sizeof(netId), maps);
        }
        oss << "  descriptor: kind=" << static_cast<int>(kind) << " itemId=" << std::hex << itemId
            << std::dec << " hasNetId=" << static_cast<int>(hasNetId) << " netId=" << netId << "\n";
    }
    if (gAddRequestShape.amountFlagOffset >= 0 && gAddRequestShape.amountOffset >= 0) {
        unsigned char hasAmount = 0;
        unsigned char amount = 0;
        readMemory(action + static_cast<uintptr_t>(gAddRequestShape.amountFlagOffset), &hasAmount, 1, maps);
        readMemory(action + static_cast<uintptr_t>(gAddRequestShape.amountOffset), &amount, 1, maps);
        oss << "  amount: present=" << static_cast<int>(hasAmount) << " value=" << static_cast<int>(amount)
            << "\n";
    }
    if (gAddRequestShape.slotOffset >= 0) {
        unsigned char slot = 0;
        if (readMemory(action + static_cast<uintptr_t>(gAddRequestShape.slotOffset), &slot, 1, maps)) {
            oss << "  slot=" << static_cast<int>(slot) << "\n";
        }
    }
    if (gAddRequestShape.secondDescriptorFlagOffset >= 0) {
        unsigned char hasSecond = 0;
        readMemory(action + static_cast<uintptr_t>(gAddRequestShape.secondDescriptorFlagOffset),
                   &hasSecond, 1, maps);
        oss << "  hasSecond=" << static_cast<int>(hasSecond);
        if (hasSecond && gAddRequestShape.slotOffset >= 0) {
            unsigned char slot2 = 0;
            readMemory(action + 0x44, &slot2, 1, maps);
            oss << " slot2=" << static_cast<int>(slot2);
        }
        oss << "\n";
    }

    const auto dump = hexDumpSafe(action, 0x60, maps);
    if (dump.empty()) {
        oss << "  (action not readable)\n";
    } else {
        oss << dump;
    }

    log().info("{}", oss.str());
    appendDump(gAddRequestAction.dumpPath, oss.str());
}

// _endRequest(this, ItemStackRequest** out) flushes the request that
// addRequestAction has been filling. Logging it next to the action dumps shows
// how many actions one user gesture produced and confirms the request id
// sequence (negative, decreasing by 2 per gesture on 1.26.52.3).
void recordEndRequest(const uintptr_t (&args)[kDumpArgs]) {
    std::lock_guard<std::mutex> lock(captureMutex());

    auto &captured = gEndRequest.captured;
    captured.captured = true;
    ++captured.count;
    captured.x0 = args[0];
    captured.x1 = args[1];
    if (captured.count > kMaxDumps) {
        return;
    }

    const auto maps = readMapSnapshot();
    std::ostringstream oss;
    oss << "=== endRequest probe #" << captured.count << " @0x" << std::hex
        << gEndRequest.address.load() << " ===\n"
        << "this=0x" << args[0] << " out=0x" << args[1] << "\n";

    if (gAddRequestShape.pendingRequestOffset >= 0) {
        uintptr_t request = 0;
        if (readMemory(args[0] + static_cast<uintptr_t>(gAddRequestShape.pendingRequestOffset),
                       &request, sizeof(request), maps)) {
            oss << "request=0x" << std::hex << request << " perms=" << maps.permsAt(request);
            int clientRequestId = 0;
            if (gAddRequestShape.clientRequestIdOffset >= 0 &&
                readMemory(request + static_cast<uintptr_t>(gAddRequestShape.clientRequestIdOffset),
                           &clientRequestId, sizeof(clientRequestId), maps)) {
                oss << " clientRequestId=" << std::dec << clientRequestId;
            }
            oss << "\n" << hexDumpSafe(request, 0x40, maps);
        } else {
            oss << "request slot unreadable\n";
        }
    }

    log().info("{}", oss.str());
    appendDump(gEndRequest.dumpPath, oss.str());
}

// function is a valid detour body for a callee of that shape. Returning
// uintptr_t keeps x0 intact for callers that use the result; void callers
// ignore it. (Structs returned by value in x0/x1 are not forwarded - none of
// the probed functions do that.)
uintptr_t sendDetour(uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3,
                     uintptr_t a4, uintptr_t a5, uintptr_t a6, uintptr_t a7) {
    const uintptr_t args[kDumpArgs] = {a0, a1, a2, a3, a4, a5, a6, a7};
    record(gSend, captureMutex(), args);

    using Fn = uintptr_t (*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t,
                             uintptr_t, uintptr_t, uintptr_t, uintptr_t);
    if (gSend.original) {
        return reinterpret_cast<Fn>(gSend.original)(a0, a1, a2, a3, a4, a5, a6, a7);
    }
    return 0;
}

uintptr_t responseDetour(uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3,
                         uintptr_t a4, uintptr_t a5, uintptr_t a6, uintptr_t a7) {
    const uintptr_t args[kDumpArgs] = {a0, a1, a2, a3, a4, a5, a6, a7};
    record(gResponse, captureMutex(), args);

    using Fn = uintptr_t (*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t,
                             uintptr_t, uintptr_t, uintptr_t, uintptr_t);
    if (gResponse.original) {
        return reinterpret_cast<Fn>(gResponse.original)(a0, a1, a2, a3, a4, a5, a6, a7);
    }
    return 0;
}

uintptr_t containerOpenDetour(uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3,
                             uintptr_t a4, uintptr_t a5, uintptr_t a6, uintptr_t a7) {
    const uintptr_t args[kDumpArgs] = {a0, a1, a2, a3, a4, a5, a6, a7};
    record(gContainerOpen, captureMutex(), args);
    notifyContainerState(true);

    using Fn = uintptr_t (*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t,
                             uintptr_t, uintptr_t, uintptr_t, uintptr_t);
    if (gContainerOpen.original) {
        return reinterpret_cast<Fn>(gContainerOpen.original)(a0, a1, a2, a3, a4, a5, a6, a7);
    }
    return 0;
}

uintptr_t containerCloseDetour(uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3,
                              uintptr_t a4, uintptr_t a5, uintptr_t a6, uintptr_t a7) {
    const uintptr_t args[kDumpArgs] = {a0, a1, a2, a3, a4, a5, a6, a7};
    record(gContainerClose, captureMutex(), args);
    notifyContainerState(false);

    using Fn = uintptr_t (*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t,
                             uintptr_t, uintptr_t, uintptr_t, uintptr_t);
    if (gContainerClose.original) {
        return reinterpret_cast<Fn>(gContainerClose.original)(a0, a1, a2, a3, a4, a5, a6, a7);
    }
    return 0;
}

uintptr_t addRequestActionDetour(uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3,
                                 uintptr_t a4, uintptr_t a5, uintptr_t a6, uintptr_t a7) {
    const uintptr_t args[kDumpArgs] = {a0, a1, a2, a3, a4, a5, a6, a7};
    recordAddRequest(args);

    using Fn = uintptr_t (*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t,
                             uintptr_t, uintptr_t, uintptr_t, uintptr_t);
    if (gAddRequestAction.original) {
        return reinterpret_cast<Fn>(gAddRequestAction.original)(a0, a1, a2, a3, a4, a5, a6, a7);
    }
    return 0;
}

uintptr_t endRequestDetour(uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3,
                            uintptr_t a4, uintptr_t a5, uintptr_t a6, uintptr_t a7) {
    const uintptr_t args[kDumpArgs] = {a0, a1, a2, a3, a4, a5, a6, a7};
    recordEndRequest(args);

    using Fn = uintptr_t (*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t,
                             uintptr_t, uintptr_t, uintptr_t, uintptr_t);
    if (gEndRequest.original) {
        return reinterpret_cast<Fn>(gEndRequest.original)(a0, a1, a2, a3, a4, a5, a6, a7);
    }
    return 0;
}

uintptr_t resolveTarget(ProbeState &state, std::string_view signature, uintptr_t rva,
                        std::string_view moduleName) {
    uintptr_t address = 0;
    if (!signature.empty()) {
        address = sdk::resolveSignature(signature, moduleName);
        if (address != 0) {
            state.address = address;
            log().info("{} probe resolved by signature: {}", state.name,
                       reinterpret_cast<const void *>(address));
            return address;
        }
        log().warn("{} probe signature did not match; falling back to module base + RVA", state.name);
    }

    const auto base = locateModuleBase(moduleName);
    if (base == 0) {
        log().warn("{} probe: {} is not mapped", state.name, std::string(moduleName));
        return 0;
    }
    address = base + rva;
    state.address = address;
    log().info("{} probe resolved by base {} + 0x{:x} = {}", state.name,
               reinterpret_cast<const void *>(base), rva, reinterpret_cast<const void *>(address));
    return address;
}

bool install(ProbeState &state, std::string_view signature, uintptr_t rva,
             std::string_view moduleName, pl::memory::FuncPtr detour,
             const std::filesystem::path &dumpPath) {
    if (state.installed) {
        return true;
    }

    state.dumpPath = dumpPath;
    const auto address = resolveTarget(state, signature, rva, moduleName);
    if (address == 0) {
        log().warn("{} probe not installed", state.name);
        return false;
    }

    state.original = nullptr;
    state.detour = detour;
    const int status = sdk::hook(reinterpret_cast<pl::memory::FuncPtr>(address), detour,
                                 reinterpret_cast<pl::memory::FuncPtr *>(&state.original),
                                 pl::memory::HookPriority::Highest);
    if (status != 0) {
        state.detour = nullptr;
        log().warn("{} probe: pl::memory::hook is unavailable ({}) at {}", state.name, status,
                   reinterpret_cast<const void *>(address));
        return false;
    }
    state.installed = true;

    log().info("{} probe installed at {}; dump -> {}", state.name,
               reinterpret_cast<const void *>(address),
               dumpPath.empty() ? std::string{"<logger only>"} : dumpPath.string());
    return true;
}

void uninstall(ProbeState &state, std::mutex &mutex) {
    if (state.installed) {
        sdk::unhook(reinterpret_cast<pl::memory::FuncPtr>(state.address.load()), state.detour);
        state.installed = false;
        state.detour = nullptr;
        log().info("{} probe removed", state.name);
    }
    state.original = nullptr;
    std::lock_guard<std::mutex> lock(mutex);
    state.captured.captured = false;
}

} // namespace

void initLogFile(const std::filesystem::path &logFile) {
    log().init("ChestProbe", logFile);
}

bool installSendProbe(const std::filesystem::path &dumpPath, std::string_view signature,
                      uintptr_t rva) {
    if (signature.empty() && rva == 0) {
        log().warn("send probe: no signature/rva in the version profile; not installed");
        return false;
    }
    return install(gSend, signature, rva, "libminecraftpe.so",
                   reinterpret_cast<pl::memory::FuncPtr>(&sendDetour), dumpPath);
}

bool installResponseProbe(const std::filesystem::path &dumpPath, std::string_view signature,
                          uintptr_t rva) {
    if (signature.empty() && rva == 0) {
        log().warn("response probe: no signature/rva in the version profile; not installed");
        return false;
    }
    return install(gResponse, signature, rva, "libminecraftpe.so",
                   reinterpret_cast<pl::memory::FuncPtr>(&responseDetour), dumpPath);
}

bool installContainerOpenProbe(const std::filesystem::path &dumpPath, std::string_view signature,
                               uintptr_t rva) {
    if (signature.empty() && rva == 0) {
        log().warn("containerOpen probe: no signature/rva in the version profile; not installed");
        return false;
    }
    return install(gContainerOpen, signature, rva, "libminecraftpe.so",
                   reinterpret_cast<pl::memory::FuncPtr>(&containerOpenDetour), dumpPath);
}

bool installContainerCloseProbe(const std::filesystem::path &dumpPath, std::string_view signature,
                                uintptr_t rva) {
    if (signature.empty() && rva == 0) {
        log().warn("containerClose probe: no signature/rva in the version profile; not installed");
        return false;
    }
    return install(gContainerClose, signature, rva, "libminecraftpe.so",
                   reinterpret_cast<pl::memory::FuncPtr>(&containerCloseDetour), dumpPath);
}

bool installAddRequestActionProbe(const std::filesystem::path &dumpPath,
                                  std::string_view signature, uintptr_t rva,
                                  AddRequestActionShape shape) {
    if (signature.empty() && rva == 0) {
        log().warn("addRequestAction probe: no signature/rva in the version profile; not installed");
        return false;
    }
    gAddRequestShape = shape;
    return install(gAddRequestAction, signature, rva, "libminecraftpe.so",
                   reinterpret_cast<pl::memory::FuncPtr>(&addRequestActionDetour), dumpPath);
}

bool installEndRequestProbe(const std::filesystem::path &dumpPath, std::string_view signature,
                             uintptr_t rva, AddRequestActionShape shape) {
    if (signature.empty() && rva == 0) {
        log().warn("endRequest probe: no signature/rva in the version profile; not installed");
        return false;
    }
    gAddRequestShape = shape;
    return install(gEndRequest, signature, rva, "libminecraftpe.so",
                   reinterpret_cast<pl::memory::FuncPtr>(&endRequestDetour), dumpPath);
}

void removeSendProbe() { uninstall(gSend, captureMutex()); }
void removeResponseProbe() { uninstall(gResponse, captureMutex()); }

void removeContainerProbes() {
    uninstall(gContainerOpen, captureMutex());
    uninstall(gContainerClose, captureMutex());
}

void removeAddRequestActionProbe() { uninstall(gAddRequestAction, captureMutex()); }

void removeEndRequestProbe() { uninstall(gEndRequest, captureMutex()); }

void setContainerStateCallback(ContainerStateCallback callback, void *userData) {
    gContainerCallback = callback;
    gContainerCallbackData = userData;
}

void removeAll() {
    removeSendProbe();
    removeResponseProbe();
    removeContainerProbes();
    removeAddRequestActionProbe();
    removeEndRequestProbe();
}

bool sendProbeInstalled() { return gSend.installed; }

bool responseProbeInstalled() { return gResponse.installed; }

bool addRequestActionProbeInstalled() { return gAddRequestAction.installed; }

CapturedRequest lastRequest() {
    std::lock_guard<std::mutex> lock(captureMutex());
    return gSend.captured;
}

CapturedRequest lastContainerOpen() {
    std::lock_guard<std::mutex> lock(captureMutex());
    return gContainerOpen.captured;
}

uintptr_t sendProbeAddress() { return gSend.address.load(); }

uintptr_t addRequestActionProbeAddress() { return gAddRequestAction.address.load(); }

} // namespace chestflow::probe
