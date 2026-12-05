#pragma once

#include <atomic>
#include <mutex>
#include <optional>
#include <string>

#include "core/ChestflowCore.h"
#include "game/GameBridge.h"
#include "game/VersionProfile.h"
#include "mod/Config.h"

#include <pl/Mod.hpp>

namespace clange_me {

class ClangeMeMod {
public:
    static ClangeMeMod &instance();

    ClangeMeMod();

    [[nodiscard]] ll::mod::NativeMod &getSelf() const { return mSelf; }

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

private:
    bool registerUi();
    void unregisterUi();
    void refreshButtonVisibility();
    void reloadSettings();
    void handleSortClick();
    void runSort();
    void loadVersionProfile();
    void logProfileGaps();

    ll::mod::NativeMod &mSelf;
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
