# IDAPython: create functions around targets (auto-analysis off), then decompile with Hex-Rays.
import idaapi
import idc
import ida_bytes
import ida_funcs
import ida_hexrays

OUT = r"Q:\levilauncher-android-mod-template-main\docs\IDA_PSEUDOCODE.txt"
TARGETS = [
    0xDBA70AC, 0xDBA70CC, 0xDBA7B28,
    0x10832A50, 0x108354D8, 0x10837094, 0x10838614,
]

lines = []
def w(s):
    lines.append(str(s))


def dis(ea):
    try:
        return idc.generate_disasm_line(ea, 0) or ""
    except Exception:
        return ""


def next_insn(ea):
    sz = idc.get_item_size(ea)
    return ea + (sz if sz > 0 else 4)


def find_func_start(target, max_back=0x800):
    # Walk back looking for a prologue: STP X29, X30, [SP,...]
    ea = target
    best = target
    steps = 0
    while ea > target - max_back and steps < 600:
        txt = dis(ea)
        if "STP" in txt and "X29" in txt and "X30" in txt and "SP" in txt:
            best = ea
            break
        ea -= 4
        steps += 1
    return best


def find_func_end(start, max_fwd=0x4000):
    # Scan forward; track the last RET that appears before a new prologue.
    ea = start
    last_ret = None
    steps = 0
    seen_insn = False
    while ea < start + max_fwd and steps < 4000:
        txt = dis(ea)
        if "RET" in txt:
            last_ret = next_insn(ea)
            seen_insn = True
        elif seen_insn and "STP" in txt and "X29" in txt and "X30" in txt and "SP" in txt:
            # next function's prologue -> boundary
            return last_ret if last_ret else ea
        ea = next_insn(ea)
        steps += 1
    return last_ret if last_ret else (start + 0x400)


w("Input: " + idc.get_input_file_path())
w("IDA kernel: " + idaapi.get_kernel_version())
w("HexRays available: " + str(ida_hexrays.init_hexrays_plugin()))

for t in TARGETS:
    w("")
    w("=" * 78)
    w("PSEUDOCODE around 0x%X" % t)
    w("=" * 78)
    start = find_func_start(t)
    end = find_func_end(start)
    if end <= start:
        end = start + 0x200
    w("function: 0x%X - 0x%X (size 0x%X)" % (start, end, end - start))

    # Remove any pre-existing (bad) function, then define this one.
    try:
        ida_funcs.del_func(start)
    except Exception:
        pass
    try:
        ok = ida_funcs.create_func(idaapi.func_t(start, end))
        w("create_func: " + str(ok))
    except Exception as e:
        w("create_func error: %r" % (e,))

    cfunc = None
    try:
        hf = ida_hexrays.hexrays_failure_t()
        cfunc = ida_hexrays.decompile(start, hf)
    except Exception as e:
        w("decompile error: %r" % (e,))
    if not cfunc:
        w("<decompilation failed>")
        continue
    try:
        printer = ida_hexrays.qstring_printer_t(cfunc, True)
        cfunc.print_func(printer)
        w(printer.s)
    except Exception as e:
        w("<print error %r>" % (e,))

with open(OUT, "w", encoding="utf-8") as f:
    f.write("\n".join(lines))

print("wrote " + OUT)
try:
    idc.exit()
except Exception:
    pass
