# IDAPython script: disassemble only a few target regions without auto-analysis.
# Run: idat.exe -A -a -L<log> -S<this script> <so>
import os
import sys

OUT = r"Q:\levilauncher-android-mod-template-main\docs\IDA_OUTPUT.txt"
TARGETS = [
    0xDBA70B0,   # xref to "ItemStackResponsePacket"
    0xDBA7B2C,   # xref to "ItemStackResponsePacket"
    0x10832A50,  # "invalid source container enum name" xref
    0x10832AD8,
    0x108354D8,
    0x10837098,
    0x10838660,
]

lines = []


def w(s):
    lines.append(str(s))


try:
    import idaapi
    import idc
    import ida_bytes
    import ida_ida
    w("IDA kernel version : " + idaapi.get_kernel_version())
    w("IDA is64bit        : " + str(idaapi.is_ida64()))
    w("Input file         : " + idc.get_input_file_path())
except Exception as e:
    w("IMPORT ERROR: " + repr(e))
    with open(OUT, "w", encoding="utf-8") as f:
        f.write("\n".join(lines))
    os._exit(2)

try:
    w("Inf procname       : " + str(ida_ida.inf_get_procname()))
except Exception:
    pass

for t in TARGETS:
    w("")
    w("=" * 78)
    w("REGION around 0x%X" % t)
    w("=" * 78)
    try:
        fn = idc.get_func_name(t)
        w("func name         : %s" % (fn if fn else "<none> (auto-analysis disabled)"))
    except Exception as e:
        w("func name error   : " + repr(e))

    cur = (t & ~0xF) - 0x50
    end = t + 0xB0
    count = 0
    while cur < end and count < 160:
        try:
            made = idc.create_insn(cur)
        except Exception as e:
            w("0x%X: create_insn error %s" % (cur, repr(e)))
            cur += 4
            count += 1
            continue
        if not made:
            b = ida_bytes.get_byte(cur)
            w("0x%X: .byte 0x%02X" % (cur, b if b is not None else 0))
            cur += 1
            count += 1
            continue
        try:
            txt = idc.generate_disasm_line(cur, 0)
        except Exception as e:
            txt = "<disasm error %s>" % repr(e)
        sz = idc.get_item_size(cur)
        mark = "  <== TARGET" if cur == t else ""
        w("0x%X: %s%s" % (cur, txt, mark))
        cur += sz if sz > 0 else 4
        count += 1

with open(OUT, "w", encoding="utf-8") as f:
    f.write("\n".join(lines))

w("Done. wrote " + OUT)

try:
    idc.exit()
except Exception:
    os._exit(0)
