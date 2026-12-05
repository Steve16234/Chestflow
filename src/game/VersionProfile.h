#pragma once

// Version profile: everything about libminecraftpe.so that changes when
// Minecraft updates, kept in JSON instead of compiled in.
//
// Supporting a new MC version must never require touching C++ again:
//   1. run tools/build_profile.py for the new binary to get address hints
//   2. fill config/versions/<version>.json (fields documented in
//      config/versions/README.md)
//   3. drop it into the package; the mod reads it at load time
//
// Nothing here guesses. A field that is absent stays absent, and callers must
// refuse to run rather than reuse an address from another build: 1.26.52.3 and
// 1.26.66.1 lay out the binary differently, so a stale address is a crash, not
// a graceful fallback.

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <nlohmann/json.hpp>

namespace chestflow {

using Json = nlohmann::ordered_json;

class VersionProfile {
public:
    // "offsets": byte distance from a structure base.
    [[nodiscard]] std::optional<int> offset(std::string_view name) const;
    // "rvа"/"signatures": module-relative address or byte signature; either may
    // provide an address, signatures win because they survive small updates.
    [[nodiscard]] std::optional<uintptr_t> rva(std::string_view name) const;
    [[nodiscard]] std::optional<std::string> signature(std::string_view name) const;

    [[nodiscard]] const std::string &version() const noexcept { return mVersion; }
    [[nodiscard]] const std::string &moduleName() const noexcept { return mModuleName; }
    [[nodiscard]] bool empty() const noexcept { return mOffsets.empty() && mRvas.empty() && mSignatures.empty(); }

    // Offsets the read-only bridge needs before it can dump a container.
    static std::vector<std::string_view> readRequirementNames();
    // Address names it needs; satisfied by an rva or a signature.
    static std::vector<std::string_view> addressRequirementNames();

    // Human-readable list of what is still missing, so the mod can say exactly
    // which field to look up instead of "adapter unavailable".
    [[nodiscard]] std::vector<std::string> missingForRead() const;
    [[nodiscard]] std::vector<std::string> missingForMove() const;

    static VersionProfile parse(const Json &value, std::string &error);
    static VersionProfile load(const std::filesystem::path &dir, std::string_view version,
                               std::string &error);

private:
    std::string mVersion;
    std::string mModuleName = "libminecraftpe.so";
    std::unordered_map<std::string, int> mOffsets;
    std::unordered_map<std::string, uintptr_t> mRvas;
    std::unordered_map<std::string, std::string> mSignatures;
};

} // namespace chestflow
