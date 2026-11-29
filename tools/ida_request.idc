// IDC: dump linear windows around ItemStackRequest construction sites.
#include <idc.idc>

static dumpRange(label, t, before, after) {
    auto fh, cur, end, sz, txt, cnt;
    fh = fopen("Q:\\levilauncher-android-mod-template-main\\docs\\IDA_REQUEST.txt", "a");
    if (!fh) return;
    fprintf(fh, "\n// ===== %s @ 0x%X =====\n", label, t);
    cur = t - before;
    end = t + after;
    cnt = 0;
    while (cur < end && cnt < 3000) {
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
    fh = fopen("Q:\\levilauncher-android-mod-template-main\\docs\\IDA_REQUEST.txt", "w");
    if (fh) { fprintf(fh, "Input: %s\n", GetInputFilePath()); fclose(fh); }

    dumpRange("req-slotinfo-xref1", 0xC646134, 0x500, 0x500);
    dumpRange("req-slotinfo-xref2", 0xC6462E4, 0x300, 0x300);
    dumpRange("req-slotinfo-xref3", 0xC646F18, 0x400, 0x400);

    Message("Done request disasm.\n");
    Exit(0);
}
