#pragma once

#include <atomic>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>

#include "core/ChestflowCore.h"
#include "game/GameBridge.h"
#include "game/VersionProfile.h"
#include "mod/Config.h"

namespace clange_me {

class ClangeMeMod {
public:
    static ClangeMeMod &instance();

    ClangeMeMod();

    // Paths are derived from where this library was loaded from instead of
    // asking the SDK: pl::mod::NativeMod::current() is not exported by every
    // launcher build, and one missing symbol fails the whole dlopen.
    [[nodiscard]] const std::filesystem::path &modRoot() const { return mModRoot; }
    [[nodiscard]] std::filesystem::path dataDir() const { return mModRoot / "data"; }
    [[nodiscard]] std::filesystem::path configDir() const { return mModRoot / "config"; }
    [[nodiscard]] std::string modId() const { return "chestflow"; }
    [[nodiscard]] std::string displayName() const { return "Chestflow"; }

    // Install a real Minecraft adapter. Passing nullptr restores the stub.
    void setGameBridge(chestflow::GameBridge *bridge) {
        mGameBridge = bridge ? bridge : &mStubBridge;
    }

    bool load();
    bool enable();
    bool disable();
    bool unload();

    // A future libminecraftpe.so adapter should call this from its
    // container-open/container-close hooks. The SDK has no direct runtime
    // visibility setter, so the button is registered/unregistered on demand.
    void setContainerOpen(bool open);

    // Static trampoline installed into the packet probe: it runs on the game
    // thread and forwards to the singleton's setContainerOpen().
    static void onContainerState(bool open, void *userData);

private:
    bool registerUi();
    void unregisterUi();
    void refreshButtonVisibility();
    void reloadSettings();
    void handleSortClick();
    void runSort();
    void loadVersionProfile();
    void logProfileGaps();

    std::filesystem::path mModRoot;
    ModConfig mConfig;
    std::optional<pl::config::ConfigFile<ModConfig>> mConfigFile;
    chestflow::VersionProfile mProfile;

    chestflow::StubGameBridge mStubBridge;
    chestflow::GameBridge *mGameBridge = &mStubBridge;
    chestflow::core::SortSettings mSettings;

    std::mutex mUiMutex;
    std::mutex mSettingsMutex;
    std::atomic_bool mSorting{false};
    std::atomic_bool mModuleRegistered{false};
    std::atomic_bool mButtonRegistered{false};
    std::atomic_bool mContainerOpen{false};
};

} // namespace clange_me
