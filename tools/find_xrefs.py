"""Lightweight AArch64 xref finder for a stripped ELF (no IDA needed).

It scans .text for ADRP/ADD pairs that reference the NUL-terminated string
containing a given needle. This is enough to locate functions that mention
type-name strings such as ChestBlockActor without running full autoanalysis.

Usage:
  python find_xrefs.py <so> <needle> [needle...]
"""
import mmap
import struct
import sys

import numpy as np

SHT_SYMTAB = 2


def parse_sections(mm):
    data = mm[:64]
    if data[:4] != b"\x7fELF" or data[4] != 2:
        raise ValueError("ELF64 required")
    e_shoff = struct.unpack_from("<Q", data, 0x28)[0]
    e_shentsize = struct.unpack_from("<H", data, 0x3A)[0]
    e_shnum = struct.unpack_from("<H", data, 0x3C)[0]
    e_shstrndx = struct.unpack_from("<H", data, 0x3E)[0]
    secs = []
    sh = mm[e_shoff:e_shoff + e_shentsize * e_shnum]
    for i in range(e_shnum):
        o = i * e_shentsize
        name = struct.unpack_from("<I", sh, o)[0]
        typ = struct.unpack_from("<I", sh, o + 4)[0]
        addr = struct.unpack_from("<Q", sh, o + 0x10)[0]
        off = struct.unpack_from("<Q", sh, o + 0x18)[0]
        size = struct.unpack_from("<Q", sh, o + 0x20)[0]
        secs.append({"nameoff": name, "type": typ, "addr": addr,
                     "offset": off, "size": size})
    shstr = secs[e_shstrndx]
    blob = mm[shstr["offset"]:shstr["offset"] + shstr["size"]]
    for s in secs:
        end = blob.find(b"\x00", s["nameoff"])
        s["name"] = blob[s["nameoff"]:end].decode("utf-8", "replace")
    return secs


def va_to_off(secs, va):
    for s in secs:
        if s["addr"] and s["addr"] <= va < s["addr"] + s["size"]:
            return s["offset"] + (va - s["addr"])
    return None


def off_to_va(secs, off):
    for s in secs:
        if s["addr"] and s["offset"] <= off < s["offset"] + s["size"]:
            return s["addr"] + (off - s["offset"])
    return None


def string_start(mm, idx):
    lo = mm.rfind(b"\x00", 0, idx)
    hi = mm.find(b"\x00", idx)
    return (lo + 1) if lo >= 0 else 0, (hi if hi >= 0 else len(mm))


def main():
    if len(sys.argv) < 3:
        print("usage: find_xrefs.py <so> <needle> [needle...]")
        return 2
    path = sys.argv[1]
    needles = [x.encode("ascii") for x in sys.argv[2:]]

    with open(path, "rb") as f:
        with mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ) as mm:
            secs = parse_sections(mm)
            text = next(s for s in secs if s["name"] == ".text")
            print(f".text: VA=0x{text['addr']:x} off=0x{text['offset']:x} size=0x{text['size']:x}")

            targets = []
            for needle in needles:
                print(f"\n=== {needle.decode()} ===")
                pos = 0
                count = 0
                while count < 20:
                    idx = mm.find(needle, pos)
                    if idx < 0:
                        break
                    pos = idx + 1
                    start, end = string_start(mm, idx)
                    needle_va = off_to_va(secs, idx)
                    start_va = off_to_va(secs, start)
                    if needle_va is None or start_va is None:
                        continue
                    print(f"  file=0x{idx:x} needleVA=0x{needle_va:x} strStartVA=0x{start_va:x}")
                    print("    " + mm[start:min(end, start + 180)].decode("ascii", "replace"))
                    targets.append((start_va, needle.decode(), start))
                    count += 1
                if count == 0:
                    print("  (not found)")
                if count == 20:
                    print("  ... limited to 20 occurrences")

            if not targets:
                return 0

            # Load .text as uint32 instructions.
            raw = mm[text["offset"]:text["offset"] + text["size"]]
            words = np.frombuffer(raw, dtype="<u4", count=len(raw) // 4)
            base = text["addr"]

            # ADRP: (w & 0x9F000000) == 0x90000000
            adrp_mask = (words & np.uint32(0x9F000000)) == np.uint32(0x90000000)
            idxs = np.nonzero(adrp_mask)[0]
            print(f"\nADRP candidates: {len(idxs)}")

            # Decode ADRP pages vectorised (keep everything in int64).
            w = words[idxs].astype(np.int64)
            immlo = (w >> 22) & 3
            immhi = (w >> 5) & 0x7FFFF
            imm = (immhi << 2) | immlo
            imm = np.where((imm & (1 << 20)) != 0, imm - (1 << 21), imm)
            pcs = base + idxs.astype(np.int64) * 4
            pages = pcs + (imm << 12)
            pages = pages & ~0xFFF

            for target_va, label, fileoff in targets:
                tpage = target_va & ~0xFFF
                lo12 = target_va & 0xFFF
                hits = idxs[pages == tpage]
                print(f"\n--- xref candidates for {label} @ 0x{target_va:x} (page 0x{tpage:x}, lo12=0x{lo12:x}): {len(hits)} ADRPs ---")
                found = 0
                for hi_idx in hits:
                    for step in range(1, 9):
                        j = int(hi_idx) + step
                        if j >= len(words):
                            break
                        ins = words[j]
                        # ADD (immediate, 64-bit): 0x91000000 | imm12<<10 | Rn<<5 | Rd
                        if (ins & np.uint32(0xFF000000)) == np.uint32(0x91000000):
                            imm12 = (int(ins) >> 10) & 0xFFF
                            rn = (int(ins) >> 5) & 0x1F
                            rd = int(ins) & 0x1F
                            adrp_rd = int(words[hi_idx]) & 0x1F
                            if imm12 == lo12 and rn == adrp_rd:
                                code_va = base + j * 4
                                print(f"  ADD xref @ VA=0x{code_va:x} file=0x{text['offset'] + j*4:x} (ADRP@0x{base + int(hi_idx)*4:x}, step={step}, x{rd})")
                                found += 1
                                break
                if found == 0:
                    print("  (no ADRP+ADD pair found; may use ADRP+LDR/other pattern)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
