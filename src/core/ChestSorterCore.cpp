#include "core/ChestSorterCore.h"

#include <fstream>
#include <sstream>

namespace chest_sorter::core {

inline bool readText(const std::filesystem::path &path, std::string &out) {
    std::ifstream stream(path, std::ios::binary);
    if (!stream) {
        return false;
    }
    std::ostringstream buffer;
    buffer << stream.rdbuf();
    out = buffer.str();
    return true;
}

Json loadRulesFile(const std::filesystem::path &path, std::string &error) {
    std::string text;
    if (!readText(path, text)) {
        error = "Cannot read rules file: " + path.string();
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
        error = std::string("Invalid rules JSON: ") + ex.what();
        return Json::object();
    }
}

std::string saveRulesFile(const std::filesystem::path &path, const Json &rules) {
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    if (ec) {
        return "Cannot create directory: " + ec.message();
    }
    std::ofstream stream(path, std::ios::binary | std::ios::trunc);
    if (!stream) {
        return "Cannot open rules file: " + path.string();
    }
    stream << rules.dump(2) << '\n';
    return stream.good() ? std::string{} : std::string("Failed to write rules file");
}

} // namespace chest_sorter::core
