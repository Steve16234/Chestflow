# IDAPython: dump Hex-Rays pseudocode for target functions.
import os
import sys

import idaapi
import idc
import ida_hexrays
import ida_bytes

OUT = r"Q:\levilauncher-android-mod-template-main\docs\IDA_PSEUDOCODE.txt"
TARGETS = [
    0xDBA70AC,   # name() -> "ItemStackResponsePacket"
    0xDBA70CC,   # big handler around the name xref
    0xDBA7B28,   # second xref / handler
    0x10832A50,  # _tryTransfer logs
    0x108354D8,
    0x10837094,  # tryAutoPlace log
    0x10838614,  # trySplitMultiple log
]

lines = []
def w(s):
    lines.append(str(s))


def find_start(ea):
    try:
        return idaapi.get_func(ea).start_ea
    except Exception:
        return ea


w("Input: " + idc.get_input_file_path())
w("IDA kernel: " + idaapi.get_kernel_version())
w("HexRays available: " + str(ida_hexrays.init_hexrays_plugin()))

for t in TARGETS:
    w("")
    w("=" * 78)
    w("PSEUDOCODE around 0x%X" % t)
    w("=" * 78)
    start = find_start(t)
    w("function start: 0x%X" % start)
    # Try decompiling at exact target first, then at function start.
    cfunc = None
    for ea in (t, start):
        try:
            hf = ida_hexrays.hexrays_failure_t()
            cfunc = ida_hexrays.decompile(ea, hf)
        except Exception as e:
            w("decompile error at 0x%X: %r" % (ea, e))
            cfunc = None
        if cfunc:
            break
    if not cfunc:
        w("<decompilation failed>")
        continue
    try:
        printer = ida_hexrays.qstring_printer_t(cfunc, True)
        cfunc.print_func(printer)
        text = printer.s
    except Exception as e:
        text = "<print error %r>" % (e,)
    w(text)

with open(OUT, "w", encoding="utf-8") as f:
    f.write("\n".join(lines))

print("wrote " + OUT)
try:
    idc.exit()
except Exception:
    pass
