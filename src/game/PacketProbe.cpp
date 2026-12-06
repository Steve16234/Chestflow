#include "game/PacketProbe.h"

#include <atomic>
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

AddRequestActionShape gAddRequestShape;

std::mutex &captureMutex() { return gSend.mutex; } // all states share one lock

// ---------------------------------------------------------------------------
// /proc/self/maps helpers
// ---------------------------------------------------------------------------

// Returns true only when [address, address+length) sits inside a readable
// mapping. Dumping a bogus pointer would otherwise kill the game with a
// SIGSEGV, which is much harder to diagnose than a skipped dump.
bool isReadable(uintptr_t address, size_t length) {
    address = untag(address);
    if (address == 0) {
        return false;
    }
    std::ifstream maps("/proc/self/maps");
    if (!maps) {
        return false;
    }
    const uintptr_t end = address + length;
    if (end < address) {
        return false; // overflow
    }

    std::string line;
    while (std::getline(maps, line)) {
        std::istringstream fields(line);
        std::string range;
        std::string perms;
        if (!(fields >> range >> perms) || perms.size() < 2) {
            continue;
        }
        if (perms[0] != 'r') {
            continue;
        }
        const auto dash = range.find('-');
        if (dash == std::string::npos) {
            continue;
        }
        const auto start = static_cast<uintptr_t>(std::strtoull(range.substr(0, dash).c_str(), nullptr, 16));
        const auto stop = static_cast<uintptr_t>(std::strtoull(range.substr(dash + 1).c_str(), nullptr, 16));
        if (address >= start && end <= stop) {
            return true;
        }
    }
    return false;
}

// Permission string ("rw-p", "r--p", ...) of the mapping holding `address`, or
// "?" when it is unmapped. Diagnostic only: it explains a skipped dump without
// risking a SIGSEGV.
std::string permsAt(uintptr_t address) {
    address = untag(address);
    std::ifstream maps("/proc/self/maps");
    if (!maps) {
        return "?";
    }
    std::string line;
    while (std::getline(maps, line)) {
        std::istringstream fields(line);
        std::string range;
        std::string perms;
        if (!(fields >> range >> perms)) {
            continue;
        }
        const auto dash = range.find('-');
        if (dash == std::string::npos) {
            continue;
        }
        const auto start = static_cast<uintptr_t>(std::strtoull(range.substr(0, dash).c_str(), nullptr, 16));
        const auto stop = static_cast<uintptr_t>(std::strtoull(range.substr(dash + 1).c_str(), nullptr, 16));
        if (address >= start && address < stop) {
            return perms;
        }
    }
    return "?";
}

// Closest mapped ranges below and above `address`, for pointers that the maps
// file does not list. Tells us whether the value is merely mistyped or really
// lives outside this address space.
std::string nearestMappings(uintptr_t address) {
    address = untag(address);
    std::ifstream maps("/proc/self/maps");
    if (!maps) {
        return "maps unreadable";
    }
    uintptr_t bestBelow = 0;
    uintptr_t bestAbove = ~uintptr_t{0};
    std::string line;
    while (std::getline(maps, line)) {
        std::istringstream fields(line);
        std::string range;
        if (!(fields >> range)) {
            continue;
        }
        const auto dash = range.find('-');
        if (dash == std::string::npos) {
            continue;
        }
        const auto start = static_cast<uintptr_t>(std::strtoull(range.substr(0, dash).c_str(), nullptr, 16));
        if (start < address && start > bestBelow) {
            bestBelow = start;
        }
        if (start > address && start < bestAbove) {
            bestAbove = start;
        }
    }
    std::ostringstream out;
    out << "prev=0x" << std::hex << bestBelow << " next=0x" << bestAbove;
    return out.str();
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
bool readMemory(uintptr_t address, void *out, size_t length) {
    address = untag(address);
    if (address == 0 || length == 0) {
        return false;
    }

    if (const int fd = ::open("/proc/self/mem", O_RDONLY); fd >= 0) {
        const auto got = ::pread(fd, out, length, static_cast<off_t>(address));
        ::close(fd);
        if (got == static_cast<ssize_t>(length)) {
            return true;
        }
    }

    struct iovec local{.iov_base = out, .iov_len = length};
    struct iovec remote{.iov_base = reinterpret_cast<void *>(address), .iov_len = length};
    if (::process_vm_readv(::getpid(), &local, 1, &remote, 1, 0) == static_cast<ssize_t>(length)) {
        return true;
    }

    return isReadable(address, length) &&
           (std::memcpy(out, reinterpret_cast<const void *>(address), length), true);
}

// One-shot report of which read strategies work for `address`. /proc/self/mem
// being denied on some launcher builds is why 0.2.2 lost every dump, so the
// probe states it explicitly instead of leaving it to guesswork.
std::string describeReadStrategies(uintptr_t address) {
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
    out << " maps=" << (isReadable(address, 1) ? "ok" : "fail");
    return out.str();
}

std::string hexDumpSafe(uintptr_t address, size_t length) {
    std::vector<unsigned char> buffer(length);
    if (!readMemory(address, buffer.data(), length)) {
        return {};
    }
    return hexDumpOfBuffer(buffer.data(), length, address);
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

    std::ostringstream oss;
    oss << "=== addRequestAction probe #" << captured.count << " @0x" << std::hex
        << gAddRequestAction.address.load() << " ===\n"
        << "x0(this)=0x" << args[0] << " x1=0x" << args[1] << " x2=0x" << args[2]
        << " x3=0x" << args[3] << "\n";
    if (captured.count == 1) {
        // Which read paths this build of the launcher allows, for `this` and for
        // a stack pointer: they differ, and that is exactly what broke 0.2.2.
        oss << "read strategies: this(" << describeReadStrategies(args[0]) << ") arg1("
            << describeReadStrategies(args[1]) << ")\n";
    }

    // Everything below reads through /proc/self/mem, so a register value that is
    // not a pointer (x2 may hold a small by-value struct) fails the read instead
    // of faulting the game.
    if (gAddRequestShape.pendingRequestOffset >= 0) {
        const auto slot = static_cast<uintptr_t>(gAddRequestShape.pendingRequestOffset);
        uintptr_t request = 0;
        if (readMemory(args[0] + slot, &request, sizeof(request))) {
            oss << "pending request (this+0x" << std::hex << slot << ")=0x" << request;
            int clientRequestId = 0;
            if (gAddRequestShape.clientRequestIdOffset >= 0 &&
                readMemory(request + static_cast<uintptr_t>(gAddRequestShape.clientRequestIdOffset),
                           &clientRequestId, sizeof(clientRequestId))) {
                oss << " clientRequestId=" << std::dec << clientRequestId;
            }
            oss << "\n";
            const auto requestDump = hexDumpSafe(request, 0x40);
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
    //   x2 -> third argument; whether it is an action pointer or an inline struct
    //         is what this dump is meant to settle
    for (int index = 1; index <= 2; ++index) {
        const auto pointer = args[index];
        const auto perms = permsAt(pointer);
        oss << "arg" << index << "=0x" << std::hex << pointer << " perms=" << perms;
        if (perms == "?") {
            oss << " (" << nearestMappings(pointer) << ")";
        }
        unsigned char typeByte = 0;
        if (readMemory(pointer + 0x08, &typeByte, 1)) {
            oss << " byte(+0x8)=" << std::dec << static_cast<int>(typeByte);
        }
        oss << "\n";
        const auto dump = hexDumpSafe(pointer, 0x40);
        if (dump.empty()) {
            oss << "  (not a readable pointer)\n";
        } else {
            oss << dump;
        }
    }

    log().info("{}", oss.str());
    appendDump(gAddRequestAction.dumpPath, oss.str());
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

void removeSendProbe() { uninstall(gSend, captureMutex()); }
void removeResponseProbe() { uninstall(gResponse, captureMutex()); }

void removeContainerProbes() {
    uninstall(gContainerOpen, captureMutex());
    uninstall(gContainerClose, captureMutex());
}

void removeAddRequestActionProbe() { uninstall(gAddRequestAction, captureMutex()); }

void removeAll() {
    removeSendProbe();
    removeResponseProbe();
    removeContainerProbes();
    removeAddRequestActionProbe();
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
