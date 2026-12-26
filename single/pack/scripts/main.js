import {world, system} from "@minecraft/server";
import {sortChest} from "./sort.js";

world.beforeEvents.playerInteractWithBlock.subscribe(event => {
    const {player, block} = event;
    if (event.itemStack || !player.isSneaking || block.typeId !== "minecraft:chest") return;
    event.cancel = true;
    if (event.isFirstEvent === false) return;
    const dimension = block.dimension, pos = block.location;
    system.run(() => {
        if (!player.isValid || player.dimension.id !== dimension.id) return;
        try {
            const chest = dimension.getBlock(pos);
            if (chest?.typeId !== "minecraft:chest") return;
            const {merges, swaps} = sortChest(chest.getComponent("minecraft:inventory")?.container);
            player.onScreenDisplay.setActionBar("§aChestflow §f合并 " + merges + " 次，换位 " + swaps + " 次");
        } catch (err) {
            player.sendMessage("§eChestflow 已停止：" + err.message);
        }
    });
});
