// IDC script: disassemble only small target regions (auto-analysis disabled).
#include <idc.idc>

static dumpRegion(t) {
    auto fh, cur, end, sz, txt, mark, cnt, made;
    fh = fopen("Q:\\levilauncher-android-mod-template-main\\docs\\IDA_OUTPUT.txt", "a");
    if (!fh) return;

    fprintf(fh, "\n==============================================================================\n");
    fprintf(fh, "REGION around 0x%X\n", t);
    fprintf(fh, "==============================================================================\n");
    cur = (t & ~0xF) - 0x50;
    end = t + 0xB0;
    cnt = 0;
    while (cur < end && cnt < 160) {
        made = create_insn(cur);
        if (!made) {
            fprintf(fh, "0x%X: .byte 0x%02X\n", cur, Byte(cur));
            cur = cur + 1;
            cnt = cnt + 1;
            continue;
        }
        txt = GetDisasm(cur);
        sz = ItemSize(cur);
        mark = "";
        if (cur == t) mark = "  <== TARGET";
        fprintf(fh, "0x%X: %s%s\n", cur, txt, mark);
        cur = cur + sz;
        if (sz <= 0) cur = cur + 4;
        cnt = cnt + 1;
    }
    fclose(fh);
}

static main() {
    auto fh;
    fh = fopen("Q:\\levilauncher-android-mod-template-main\\docs\\IDA_OUTPUT.txt", "w");
    if (fh) {
        fprintf(fh, "Input: %s\n", GetInputFilePath());
        fclose(fh);
    }

    dumpRegion(0xDBA70B0);
    dumpRegion(0xDBA7B2C);
    dumpRegion(0x10832A50);
    dumpRegion(0x10832AD8);
    dumpRegion(0x108354D8);
    dumpRegion(0x10837098);
    dumpRegion(0x10838660);

    Message("Done.\n");
    Exit(0);
}
