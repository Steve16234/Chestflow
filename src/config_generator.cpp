#include "mod/Config.h"

#include <filesystem>
#include <fstream>
#include <iostream>

namespace {

// Same formatting as pl::config::writeConfig (4-space indent, trailing
// newline) so generated files match what the mod writes at runtime and diffs
// stay clean.
bool writeJson(const std::filesystem::path &path, const nlohmann::ordered_json &value) {
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    if (ec) {
        std::cerr << "Failed to create " << path.parent_path() << ": " << ec.message() << '\n';
        return false;
    }

    std::ofstream stream(path, std::ios::binary | std::ios::trunc);
    if (!stream) {
        std::cerr << "Failed to open " << path << '\n';
        return false;
    }

    stream << value.dump(4) << '\n';
    if (!stream.good()) {
        std::cerr << "Failed to write " << path << '\n';
        return false;
    }
    std::cout << "Wrote " << path.string() << '\n';
    return true;
}

} // namespace

int main(int argc, char **argv) {
    if (argc != 2) {
        std::cerr << "Usage: levi_config_generator <output-config-dir>\n";
        return 2;
    }

    const std::filesystem::path outputDir = argv[1];
    if (!writeJson(outputDir / "config.json", clange_me::makeDefaultConfigJson()))
        return 1;
    if (!writeJson(outputDir / "config.schema.json", clange_me::makeConfigSchemaJson()))
        return 1;

    return 0;
}
