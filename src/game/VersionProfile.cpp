#include "game/VersionProfile.h"

#include <fstream>
#include <string>

namespace chestflow {
namespace {

// Every offset the read path touches, in the order it is walked:
//
//   ClientInstance*            (address "clientInstance")
//     + offsets["localPlayer"] -> LocalPlayer*
//     + offsets["containerManager"] -> ContainerManager*
//     + offsets["currentContainer"] -> ContainerModel*   (open window)
//        + offsets["containerItems"] -> ItemStack array
//        + offsets["containerSize"]  -> slot count (int)
//           + index * offsets["itemStride"]
//              + offsets["itemCount"]  -> int
//              + offsets["itemIdPtr"]  -> Item*  (then item id string)
//
// if any of these is absent the read path cannot run, so the mod reports
// exactly which name is missing.
const std::vector<std::string_view> kReadOffsets{
    "localPlayer", "containerManager", "currentContainer",
    "containerItems", "containerSize", "itemStride", "itemCount", "itemIdPtr",
};

const std::vector<std::string_view> kMoveOffsets{
    "itemNetId",
};

const std::vector<std::string_view> kAddresses{
    "clientInstance",  // returns ClientInstance* (or a global holding it)
    "moveItem",        // ContainerManager::moveItem or the UI quick-move
    "pushScreen",      // used later to suppress the container screen
};

std::optional<int> readInt(const Json &value, std::string_view key) {
    const auto it = value.find(std::string(key));
    if (it == value.end() || it->is_null()) {
        return std::nullopt;
    }
    if (it->is_number_integer()) {
        return it->get<int>();
    }
    if (it->is_string()) {
        // Accept "0x1A8" style values, which is how IDA shows offsets.
        try {
            return static_cast<int>(std::stoul(it->get<std::string>(), nullptr, 0));
        } catch (...) {
            return std::nullopt;
        }
    }
    return std::nullopt;
}

} // namespace

std::optional<int> VersionProfile::offset(std::string_view name) const {
    const auto it = mOffsets.find(std::string(name));
    if (it == mOffsets.end()) {
        return std::nullopt;
    }
    return it->second;
}

std::optional<uintptr_t> VersionProfile::rva(std::string_view name) const {
    const auto it = mRvas.find(std::string(name));
    if (it == mRvas.end()) {
        return std::nullopt;
    }
    return it->second;
}

std::optional<std::string> VersionProfile::signature(std::string_view name) const {
    const auto it = mSignatures.find(std::string(name));
    if (it == mSignatures.end() || it->second.empty()) {
        return std::nullopt;
    }
    return it->second;
}

std::vector<std::string_view> VersionProfile::readRequirementNames() { return kReadOffsets; }

std::vector<std::string_view> VersionProfile::addressRequirementNames() { return kAddresses; }

std::vector<std::string> VersionProfile::missingForRead() const {
    std::vector<std::string> missing;
    for (const auto name : kReadOffsets) {
        if (!offset(name)) {
            missing.emplace_back(std::string{"offsets."} + std::string{name});
        }
    }
    // "clientInstance" is needed to start the walk; moveItem/pushScreen are not.
    if (!signature("clientInstance") && !rva("clientInstance")) {
        missing.emplace_back("signatures.clientInstance or rvas.clientInstance");
    }
    return missing;
}

std::vector<std::string> VersionProfile::missingForMove() const {
    std::vector<std::string> missing = missingForRead();
    for (const auto name : kMoveOffsets) {
        if (!offset(name)) {
            missing.emplace_back(std::string{"offsets."} + std::string{name});
        }
    }
    if (!signature("moveItem") && !rva("moveItem")) {
        missing.emplace_back("signatures.moveItem or rvas.moveItem");
    }
    return missing;
}

VersionProfile VersionProfile::parse(const Json &value, std::string &error) {
    VersionProfile profile;
    error.clear();

    if (!value.is_object()) {
        error = "version profile must be a JSON object";
        return profile;
    }

    profile.mVersion = value.value("version", std::string{});
    profile.mModuleName = value.value("module", std::string{"libminecraftpe.so"});
    if (profile.mModuleName.empty()) {
        profile.mModuleName = "libminecraftpe.so";
    }

    if (const auto it = value.find("offsets"); it != value.end() && it->is_object()) {
        for (const auto &[key, entry] : it->items()) {
            if (const auto parsed = readInt(*it, key)) {
                profile.mOffsets[key] = *parsed;
            }
        }
    }

    if (const auto it = value.find("rvas"); it != value.end() && it->is_object()) {
        for (const auto &[key, entry] : it->items()) {
            if (entry.is_number_unsigned()) {
                profile.mRvas[key] = static_cast<uintptr_t>(entry.get<uint64_t>());
            } else if (entry.is_string()) {
                try {
                    profile.mRvas[key] = static_cast<uintptr_t>(
                        std::stoull(entry.get<std::string>(), nullptr, 0));
                } catch (...) {
                }
            }
        }
    }

    if (const auto it = value.find("signatures"); it != value.end() && it->is_object()) {
        for (const auto &[key, entry] : it->items()) {
            if (entry.is_string()) {
                const auto text = entry.get<std::string>();
                if (!text.empty()) {
                    profile.mSignatures[key] = text;
                }
            }
        }
    }

    if (profile.mVersion.empty()) {
        error = "version profile is missing the \"version\" field";
    }
    return profile;
}

VersionProfile VersionProfile::load(const std::filesystem::path &dir, std::string_view version,
                                    std::string &error) {
    error.clear();

    std::error_code ec;
    std::ifstream stream(dir / (std::string{"versions/"} + std::string{version} + ".json"),
                         std::ios::binary);
    if (!stream) {
        error = "no version profile for Minecraft " + std::string(version) + " (looked in " +
                (dir / "versions").string() + ")";
        return {};
    }

    try {
        Json parsed;
        stream >> parsed;
        return parse(parsed, error);
    } catch (const std::exception &ex) {
        error = std::string("invalid version profile JSON: ") + ex.what();
        return {};
    }
}

} // namespace chestflow
