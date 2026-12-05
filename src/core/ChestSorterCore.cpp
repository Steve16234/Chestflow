#include "core/ChestSorterCore.h"

#include <fstream>
#include <sstream>

namespace chest_sorter::core {
namespace {

bool readText(const std::filesystem::path &path, std::string &out) {
    std::ifstream stream(path, std::ios::binary);
    if (!stream) {
        return false;
    }
    std::ostringstream buffer;
    buffer << stream.rdbuf();
    out = buffer.str();
    return true;
}

} // namespace

Json loadRulesFile(const std::filesystem::path &path, std::string &error) {
    error.clear();

    std::string text;
    if (!readText(path, text)) {
        error = "Cannot read rules file: " + path.string();
        return Json::object();
    }
    if (detail::trim(text).empty()) {
        error = "Rules file is empty: " + path.string();
        return Json::object();
    }

    try {
        auto parsed = Json::parse(text);
        if (!parsed.is_object()) {
            error = "Rules file must contain a JSON object: " + path.string();
            return Json::object();
        }
        return parsed;
    } catch (const std::exception &ex) {
        error = std::string("Invalid rules JSON in ") + path.string() + ": " + ex.what();
        return Json::object();
    }
}

std::string saveRulesFile(const std::filesystem::path &path, const Json &rules) {
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    if (ec) {
        return "Cannot create directory: " + ec.message();
    }

    // Write to a temp file first so a crash mid-write cannot leave a truncated
    // rules.json behind (the mod would then reset the user's rules).
    const auto tempPath = path.string() + ".tmp";
    {
        std::ofstream stream(tempPath, std::ios::binary | std::ios::trunc);
        if (!stream) {
            return "Cannot open rules file: " + tempPath;
        }
        stream << rules.dump(2) << '\n';
        if (!stream.good()) {
            return "Failed to write rules file: " + tempPath;
        }
    }

    std::filesystem::rename(tempPath, path, ec);
    if (!ec) {
        return {};
    }

    std::error_code removeError;
    std::filesystem::remove(path, removeError);
    ec.clear();
    std::filesystem::rename(tempPath, path, ec);
    if (ec) {
        std::filesystem::remove(tempPath, removeError);
        return "Cannot replace rules file: " + path.string();
    }
    return {};
}

} // namespace chest_sorter::core
