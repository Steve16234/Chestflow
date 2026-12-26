export function sortChest(box) {
    if (!box || box.size !== 27) throw Error("仅支持 27 格普通单箱");
    const items = Array.from({length: 27}, (_, i) => box.getItem(i));
    let merges = 0, swaps = 0;
    for (let i = 0; i < items.length; ++i) {
        const dst = items[i];
        if (!dst || dst.amount === dst.maxAmount) continue;
        for (let j = i + 1; j < items.length && dst.amount < dst.maxAmount; ++j) {
            const src = items[j];
            if (!src || !dst.isStackableWith(src)) continue;
            const n = Math.min(src.amount, dst.maxAmount - dst.amount);
            const old = src.clone();
            if (n === src.amount) items[j] = undefined;
            else src.amount -= n;
            dst.amount += n;
            box.setItem(j, items[j]);
            try {
                box.setItem(i, dst);
            } catch (err) {
                box.setItem(j, old);
                throw err;
            }
            ++merges;
        }
    }
    // Swap entire stacks through the game so named and enchanted items survive.
    for (let i = 0; i < items.length; ++i) {
        let best = i;
        for (let j = i + 1; j < items.length; ++j) {
            const a = items[j], b = items[best];
            if (a && (!b || a.typeId < b.typeId ||
                (a.typeId === b.typeId && a.amount > b.amount))) best = j;
        }
        if (best === i) continue;
        box.swapItems(best, i, box);
        [items[i], items[best]] = [items[best], items[i]];
        ++swaps;
    }
    return {merges, swaps};
}
