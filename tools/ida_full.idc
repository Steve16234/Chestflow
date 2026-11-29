// IDC script: disassemble linear windows around each target (no auto-analysis needed).
#include <idc.idc>

static dumpRange(label, t, before, after) {
    auto fh, cur, end, sz, txt, cnt;
    fh = fopen("Q:\\levilauncher-android-mod-template-main\\docs\\IDA_FULL.txt", "a");
    if (!fh) return;
    fprintf(fh, "\n// ===== %s @ 0x%X =====\n", label, t);
    cur = t - before;
    end = t + after;
    cnt = 0;
    while (cur < end && cnt < 4000) {
        create_insn(cur);
        txt = GetDisasm(cur);
        sz = ItemSize(cur);
        fprintf(fh, "0x%X: %s\n", cur, txt);
        cur = cur + sz;
        if (sz <= 0) cur = cur + 4;
        cnt = cnt + 1;
    }
    fclose(fh);
}

static main() {
    auto fh;
    fh = fopen("Q:\\levilauncher-android-mod-template-main\\docs\\IDA_FULL.txt", "w");
    if (fh) { fprintf(fh, "Input: %s\n", GetInputFilePath()); fclose(fh); }

    dumpRange("ItemStackResponsePacket-name-func", 0xDBA70AC, 0x40, 0x1200);
    dumpRange("ItemStackResponsePacket-handler", 0xDBA70CC, 0x20, 0x1400);
    dumpRange("ItemStackResponsePacket-xref2", 0xDBA7B28, 0x400, 0x400);
    dumpRange("tryTransfer-log1", 0x10832A50, 0x300, 0x400);
    dumpRange("tryTransfer-log2", 0x108354D8, 0x300, 0x300);
    dumpRange("tryAutoPlace", 0x10837094, 0x300, 0x300);
    dumpRange("trySplitMultiple", 0x10838614, 0x300, 0x300);

    Message("Done full linear disasm.\n");
    Exit(0);
}
