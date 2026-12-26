#include <pl/Mod.hpp>
#include <dlfcn.h>
#include <fstream>
#include <unistd.h>
#include "payload.h"
namespace fs = std::filesystem;

static bool install(const fs::path& home) {
    if (!fs::is_directory(home/"minecraftWorlds") && !fs::is_directory(home/"behavior_packs")) return false;
    auto target = home/"behavior_packs"/"ChestflowSingle_028";
    if (fs::exists(target)) return fs::is_regular_file(target/"manifest.json");
    fs::create_directories(target.parent_path());
    auto stage = home/(".ChestflowSingle_028.tmp-" + std::to_string(getpid()));
    if (!fs::create_directory(stage)) return false;
    fs::create_directory(stage/"scripts");
    for (auto [name, data] : payload) {
        std::ofstream out;
        out.exceptions(std::ios::failbit | std::ios::badbit);
        out.open(stage/name, std::ios::binary);
        out << data;
        out.close();
    }
    fs::rename(stage, target);
    __android_log_print(ANDROID_LOG_INFO,"Chestflow","Installed at %s",target.c_str());
    return true;
}

struct Single {
    bool load() { return true; }
    bool enable() {
        try {
            Dl_info info{};
            if (!dladdr(reinterpret_cast<void*>(&PLGetModRegistration), &info) || !info.dli_fname) return false;
            fs::path lib(info.dli_fname);
            auto root = lib.parent_path().parent_path().parent_path();
            auto app = root.parent_path().parent_path().parent_path();
            std::string pkg = app.filename();
            for (auto path : {root, fs::path("/storage/emulated/0/Android/media")/pkg/"minecraft"/root.filename(),
                              fs::path("/storage/emulated/0/Android/data")/pkg/"files", app/"files"}) {
                for (auto suffix : {"games/com.mojang","com.mojang",""}) {
                    if (install(path/suffix)) return true;
                }
            }
            __android_log_print(ANDROID_LOG_WARN,"Chestflow","No active storage found. Import the mcpack manually.");
        } catch (const std::exception& e) {
            __android_log_print(ANDROID_LOG_ERROR,"Chestflow","Install error: %s",e.what());
        }
        return false;
    }
    bool disable() { return true; }
    bool unload() { return true; }
};
static Single single;
PL_REGISTER_MOD(Single, single);

