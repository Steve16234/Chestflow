// GameBridge is the adapter between the pure sorting core and Minecraft BE.
// The preloader SDK does not expose Level/Player/BlockActor/ItemStack APIs, so
// this adapter stays deliberately small: fill in the functions when you have
// version-specific signatures for libminecraftpe.so.
#pragma once

#include <string>
#include <vector>

#include "core/ChestSorterCore.h"

namespace chest_sorter {

class GameBridge {
public:
    virtual ~GameBridge() = default;

    virtual bool available() const = 0;

    virtual bool getOpenContainer(core::ContainerSnapshot &out, std::string &error) = 0;

    virtual bool scanNearbyContainers(float radius,
                                      bool includeBarrels,
                                      bool includeShulkerBoxes,
                                      std::vector<core::ContainerSnapshot> &out,
                                      std::string &error) = 0;

    virtual bool executeMove(const core::Move &move, std::string &error) = 0;
};

class StubGameBridge : public GameBridge {
public:
    bool available() const override { return false; }

    bool getOpenContainer(core::ContainerSnapshot &, std::string &error) override {
        error = "No game adapter installed. Configure libminecraftpe.so signatures first.";
        return false;
    }

    bool scanNearbyContainers(float, bool, bool, std::vector<core::ContainerSnapshot> &,
                              std::string &error) override {
        error = "No game adapter installed. Configure libminecraftpe.so signatures first.";
        return false;
    }

    bool executeMove(const core::Move &, std::string &error) override {
        error = "No game adapter installed. Configure libminecraftpe.so signatures first.";
        return false;
    }
};

} // namespace chest_sorter
