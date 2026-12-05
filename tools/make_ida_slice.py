"""Build a tiny IDA-friendly ELF that maps selected virtual address ranges of
libminecraftpe.so at their original addresses.

Why: libminecraftpe.so is ~313 MB and IDA's autoanalysis never finishes on it.
The few functions worth decompiling (packet constructors, ItemStackNetManager)
live in small windows. This tool emits a valid arm64 ELF whose PT_LOAD segments
copy just those windows, keeping the original VAs, so:

  - IDA opens it in a second instead of hours
  - every address in the slice matches the real library, so notes and offsets
    transfer 1:1
  - ADRP references to pages outside the windows stay unresolved, which only
    costs annotations, not correctness

Usage:
  python tools/make_ida_slice.py libminecraftpe.so slice.so \
      --range 0xC250000-0xC260000 --range 0xBFE0000-0xBFE9000 \
      --range 0xF880000-0xF8A0000 \
      --rdata 0x23B0000-0x23C0000 --rdata 0x27A8000-0x27AB000

Ranges are [start, stop) virtual addresses. --range maps as RX (code),
--rdata as R (read-only data). Segments are 4 KiB aligned as ELF requires.
"""
import argparse
import struct
import sys

EM_AARCH64 = 183
ET_DYN = 3
PT_LOAD = 1
PF_X, PF_W, PF_R = 1, 2, 4
PAGE = 0x1000


def parse_sections(mm):
    data = mm[:64]
    if data[:4] != b"\x7fELF":
        raise SystemExit("not an ELF file")
    if data[4] != 2:
        raise SystemExit("only 64-bit ELF is supported")
    e_shoff = struct.unpack_from("<Q", data, 0x28)[0]
    e_shentsize = struct.unpack_from("<H", data, 0x3A)[0]
    e_shnum = struct.unpack_from("<H", data, 0x3C)[0]
    e_shstrndx = struct.unpack_from("<H", data, 0x3E)[0]

    raw = mm[e_shoff:e_shoff + e_shentsize * e_shnum]
    secs = []
    for i in range(e_shnum):
        o = i * e_shentsize
        secs.append({
            "nameoff": struct.unpack_from("<I", raw, o)[0],
            "addr": struct.unpack_from("<Q", raw, o + 0x10)[0],
            "offset": struct.unpack_from("<Q", raw, o + 0x18)[0],
            "size": struct.unpack_from("<Q", raw, o + 0x20)[0],
        })
    shstr = secs[e_shstrndx]
    names = mm[shstr["offset"]:shstr["offset"] + shstr["size"]]
    for s in secs:
        end = names.find(b"\x00", s["nameoff"])
        s["name"] = names[s["nameoff"]:end].decode("utf-8", "replace") if end > 0 else ""
    return secs


def va_to_file(secs, va):
    for s in secs:
        if s["addr"] and s["addr"] <= va < s["addr"] + s["size"]:
            return s["offset"] + (va - s["addr"])
    return None


def parse_range(text):
    """Accept '0xA-0xB' or '0xA-0xB:rx' -> (start, stop, flags)."""
    flags = PF_R | PF_X
    if ":" in text:
        text, kind = text.split(":", 1)
        flags = PF_R if kind.lower() == "r" else PF_R | PF_X
    lo, hi = text.split("-", 1)
    return int(lo, 0), int(hi, 0), flags


def build(so_path, out_path, ranges):
    with open(so_path, "rb") as f:
        mm = f.read()
    secs = parse_sections(mm)

    segments = []
    for start, stop, flags in ranges:
        # 4 KiB-align down/up so segments may be mapped by a loader (and IDA).
        start &= ~(PAGE - 1)
        stop = (stop + PAGE - 1) & ~(PAGE - 1)
        size = stop - start
        off = va_to_file(secs, start)
        if off is None:
            # A range may start in a gap; search for the first mapped byte.
            for probe in range(start, stop, PAGE):
                off = va_to_file(secs, probe)
                if off is not None:
                    start = probe
                    size = stop - start
                    break
        if off is None:
            print(f"  skipping {start:#x}-{stop:#x}: not mapped in the source ELF")
            continue
        segments.append({"vaddr": start, "data": mm[off:off + size], "flags": flags})
        print(f"  {start:#010x}-{stop:#010x} {size:#8x} bytes flags={flags}")

    if not segments:
        raise SystemExit("no segments collected")

    # ELF header + program headers, then payloads aligned so that
    # p_offset % PAGE == p_vaddr % PAGE (required for PT_LOAD).
    phnum = len(segments)
    ehsize = 64
    phentsize = 56
    header_size = ehsize + phnum * phentsize

    layout = []
    cursor = header_size
    for seg in segments:
        want = seg["vaddr"] % PAGE
        pad = (want - cursor) % PAGE
        cursor += pad
        layout.append({"offset": cursor, "pad": pad})
        cursor += len(seg["data"])

    with open(out_path, "wb") as out:
        ident = b"\x7fELF" + bytes([2, 1, 1, 0]) + b"\x00" * 8
        out.write(ident)
        out.write(struct.pack("<HHIQQQIHHHHHH",
                              ET_DYN, EM_AARCH64, 1,
                              0,                    # e_entry
                              ehsize,               # e_phoff
                              0,                    # e_shoff
                              0,                    # e_flags
                              ehsize, phentsize, phnum,
                              0, 0, 0))

        for seg, lay in zip(segments, layout):
            out.write(struct.pack("<IIQQQQQQ",
                                  PT_LOAD, seg["flags"],
                                  lay["offset"], seg["vaddr"], seg["vaddr"],
                                  len(seg["data"]), len(seg["data"]), PAGE))

        for seg, lay in zip(segments, layout):
            out.write(b"\x00" * lay["pad"])
            out.write(seg["data"])

    print(f"wrote {out_path} ({cursor + header_size} bytes, {phnum} segments)")


def main(argv):
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("so")
    parser.add_argument("out")
    parser.add_argument("--range", action="append", default=[], dest="ranges",
                        metavar="START-STOP[:rx|:r]")
    parser.add_argument("--rdata", action="append", default=[], dest="rdatas",
                        metavar="START-STOP")
    args = parser.parse_args(argv)

    ranges = [parse_range(r) for r in args.ranges]
    ranges += [(lo, hi, PF_R) for lo, hi in (parse_range(r)[:2] for r in args.rdatas)]
    if not ranges:
        raise SystemExit("give at least one --range or --rdata")

    print(f"slicing {args.so}")
    build(args.so, args.out, ranges)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
