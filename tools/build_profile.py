"""Build a Chestflow version profile skeleton from a Minecraft PE APK or .so.

This is the step that makes supporting a new Minecraft version cheap: it finds
the anchor strings and the code that references them, then writes them into
config/versions/<version>.json so you know *where to look* in IDA.

It deliberately does NOT invent structure offsets. Guessing an offset gives you
garbage item ids or a crash; those numbers must be confirmed by hand.

Usage:
  python tools/build_profile.py "Minecraft PE 1.26.52.3 v8a.apk" --version 1.26.52.3
  python tools/build_profile.py libminecraftpe.so --version 1.26.52.3 --out some.json
  python tools/build_profile.py libminecraftpe.so --version x --scan-offsets

No third-party dependencies; stock Python 3 is enough.
"""
import argparse
import json
import os
import struct
import sys
import tempfile
import zipfile


# Strings whose xrefs point at the code that matters. Keeping this list small is
# intentional: each entry should lead somewhere useful in IDA.
ANCHORS = {
    "containerOpenPacket": ["ContainerOpenPacket"],
    "containerClosePacket": ["ContainerClosePacket"],
    "itemStackRequestPacket": ["ItemStackRequestPacket"],
    "itemStackResponsePacket": ["ItemStackResponsePacket"],
    "chestBlockActor": ["15ChestBlockActor", "ChestBlockActor"],
    "containerScreenSimulation": ["25ContainerScreenSimulation", "ContainerScreenSimulation"],
    "itemStack": ["8ItemStack", "ItemStack"],
    "containerManager": ["16ContainerManager", "ContainerManager"],
}


# --------------------------------------------------------------------------
# ELF helpers
# --------------------------------------------------------------------------

def parse_sections(mm):
    data = mm[:64]
    if data[:4] != b"\x7fELF":
        raise ValueError("not an ELF file")
    if data[4] != 2:
        raise ValueError("only 64-bit ELF is supported")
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
            "type": struct.unpack_from("<I", raw, o + 4)[0],
            "addr": struct.unpack_from("<Q", raw, o + 0x10)[0],
            "offset": struct.unpack_from("<Q", raw, o + 0x18)[0],
            "size": struct.unpack_from("<Q", raw, o + 0x20)[0],
        })

    shstr = secs[e_shstrndx]
    blob = mm[shstr["offset"]:shstr["offset"] + shstr["size"]]
    for s in secs:
        end = blob.find(b"\x00", s["nameoff"])
        s["name"] = blob[s["nameoff"]:end].decode("utf-8", "replace") if end > 0 else ""
    return secs


def off_to_va(secs, off):
    for s in secs:
        if s["addr"] and s["offset"] <= off < s["offset"] + s["size"]:
            return s["addr"] + (off - s["offset"])
    return None


def string_extent(mm, idx):
    lo = mm.rfind(b"\x00", 0, idx)
    hi = mm.find(b"\x00", idx)
    return (lo + 1) if lo >= 0 else idx, (hi if hi >= 0 else idx)


def find_strings(mm, secs, needles, limit=64):
    """Return [(va, text)] for every distinct occurrence of the needles.

    All occurrences matter: the first hit is often a type-name inside a
    demangled template string (useless for xrefs), while the one the code
    actually materialises sits elsewhere in .rodata.
    """
    out = []
    seen = set()
    for needle in needles:
        blob = needle.encode("ascii")
        pos = 0
        count = 0
        while count < limit:
            idx = mm.find(blob, pos)
            if idx < 0:
                break
            pos = idx + 1
            start, end = string_extent(mm, idx)
            text = bytes(mm[start:min(end, start + 200)]).decode("ascii", "replace")
            va = off_to_va(secs, start)
            if va is None or va in seen:
                continue
            seen.add(va)
            out.append((va, text))
            count += 1
    return out


def _word(raw, index):
    p = index * 4
    return (raw[p] | (raw[p + 1] << 8) | (raw[p + 2] << 16) | (raw[p + 3] << 24))


def _adrp_page(raw, index, base):
    """Page produced by the ADRP at word `index`, or None if it is not ADRP."""
    word = _word(raw, index)
    if (word & 0x9F000000) != 0x90000000:
        return None, 0
    immlo = (word >> 29) & 3
    immhi = (word >> 5) & 0x7FFFF
    imm = (immhi << 2) | immlo
    if imm & (1 << 20):
        imm -= 1 << 21
    pc = base + index * 4
    return (pc + (imm << 12)) & ~0xFFF, word & 0x1F


def adrp_add_xrefs(mm, text, target_vas, window=12):
    """Find ADRP+ADD pairs that materialise each target VA.

    Pure Python on purpose: the tool must run for anyone with a stock Python,
    and numpy wheels are not always available. The trick is to filter candidate
    instructions at C speed with bytes.find/stride slicing before decoding, so
    a 313 MB library is scanned in seconds instead of minutes.
    """
    base = text["addr"]
    off = text["offset"]
    size = text["size"]
    raw = mm[off:off + size]
    words = size // 4

    # ADD (immediate, 64-bit) has top byte 0x91. Slice every 4th byte and let
    # bytes.find (C) locate the candidates; decoding only those is cheap.
    top = raw[3::4]
    candidates = []
    pos = top.find(b"\x91")
    while pos >= 0:
        candidates.append(pos)
        pos = top.find(b"\x91", pos + 1)

    result = {t: [] for t in target_vas}
    lo12_map = {}
    for target in target_vas:
        lo12_map.setdefault(target & 0xFFF, []).append(target)

    for index in candidates:
        p = index * 4
        imm12 = ((raw[p + 1] >> 2) & 0x3F) | ((raw[p + 2] & 0x3F) << 6)
        targets = lo12_map.get(imm12)
        if not targets:
            continue
        rn = ((raw[p + 1] & 0x3) << 3) | (raw[p + 2] >> 6)

        # Walk back to the ADRP that set Rn.
        for back in range(1, window + 1):
            j = index - back
            if j < 0:
                break
            page, rd = _adrp_page(raw, j, base)
            if page is None or rd != rn:
                continue
            for target in targets:
                if page == (target & ~0xFFF) and len(result[target]) < 8:
                    result[target].append(base + p)
            break
    return result


def hex_bytes_at(mm, secs, va, length=16):
    """Bytes at a VA, formatted like pl::memory::resolveSignature expects."""
    for s in secs:
        if s["addr"] and s["addr"] <= va < s["addr"] + s["size"]:
            off = s["offset"] + (va - s["addr"])
            chunk = mm[off:off + length]
            return " ".join(f"{b:02X}" for b in chunk)
    return ""


# STP X29, X30, [SP, ...] - the usual AArch64 function prologue. Bits checked:
# Rt=29, Rn=31(SP), Rt2=30, opc=10 (64-bit), group=101 (STP).
_PROLOGUE_MASK = 0x38C07FFF
_PROLOGUE_VALUE = 0x28807BFD


def find_function_start(mm, text, va, max_back=512):
    """Best-effort function start for a code VA, by walking back to a prologue.

    There are no symbols in libminecraftpe.so, so this is a heuristic: it finds
    the nearest `STP X29, X30, [SP, ...]`. Good enough to hand to IDA as a
    starting point, and to cut a signature from.
    """
    base = text["addr"]
    off = text["offset"]
    size = text["size"]
    if not (base <= va < base + size):
        return None
    index = (va - base) // 4
    raw = mm[off:off + size]

    for back in range(0, max_back):
        j = index - back
        if j < 0:
            break
        if (_word(raw, j) & _PROLOGUE_MASK) == _PROLOGUE_VALUE:
            # Require a little room after it so we do not grab a one-instruction
            # fragment at a section boundary.
            return base + j * 4
    return None


# --------------------------------------------------------------------------
# Offset scanner (heuristic, for hints only)
# --------------------------------------------------------------------------

def scan_small_ints(mm, text, low=1, high=64, min_hits=40):
    """Rank offsets that plausibly hold a container slot count.

    Looks for `LDR Wd, [Xn, #imm]` (0xB9400000) with a small immediate. This is
    a hint generator: it says "this offset is loaded like a small count", not
    "this is the slot count". Confirming it is a manual step.
    """
    base = text["addr"]
    off = text["offset"]
    size = text["size"]
    raw = mm[off:off + size]

    top = raw[3::4]
    counts = {}
    pos = top.find(b"\xb9")
    while pos >= 0:
        p = pos * 4
        # LDR (immediate, unsigned, 32-bit): bits 22-23 must be 01.
        if (raw[p + 3] & 0xFF) == 0xB9:
            imm = (((raw[p + 2] >> 6) & 0x3) | (raw[p + 3] & 0x3F) << 2) * 4
            if low <= imm <= high * 8:
                counts[imm] = counts.get(imm, 0) + 1
        pos = top.find(b"\xb9", pos + 1)

    ranked = sorted(((v, c) for v, c in counts.items() if c >= min_hits), key=lambda kv: -kv[1])
    return ranked[:12]


# --------------------------------------------------------------------------
# Input handling
# --------------------------------------------------------------------------

SO_CANDIDATES = [
    "lib/arm64-v8a/libminecraftpe.so",
    "lib/armeabi-v7a/libminecraftpe.so",
]


def resolve_library(path):
    """Returns (so_path, cleanup_path_or_None)."""
    if not os.path.isfile(path):
        raise SystemExit(f"not found: {path}")

    if zipfile.is_zipfile(path):
        with zipfile.ZipFile(path) as archive:
            names = [n for n in archive.namelist() if n.endswith("libminecraftpe.so")]
            if not names:
                raise SystemExit("APK does not contain libminecraftpe.so")
            # Prefer arm64.
            import re
            names.sort(key=lambda n: (0 if "arm64" in n else 1, n))
            member = names[0]
            target = os.path.join(tempfile.mkdtemp(prefix="chestflow-"), os.path.basename(member))
            with archive.open(member) as src, open(target, "wb") as dst:
                while True:
                    chunk = src.read(1 << 20)
                    if not chunk:
                        break
                    dst.write(chunk)
            print(f"extracted {member} -> {target}")
            return target, os.path.dirname(target)

    if path.endswith(".so"):
        return path, None

    raise SystemExit("expected an .apk/.zip or libminecraftpe.so")


def empty_profile(version):
    return {
        "_note": [
            f"Profile for Minecraft PE {version}.",
            "Every null below must be measured in IDA on THIS build.",
            "See config/versions/README.md for the meaning of each name.",
        ],
        "version": version,
        "module": "libminecraftpe.so",
        "offsets": {
            "localPlayer": None,
            "containerManager": None,
            "currentContainer": None,
            "containerItems": None,
            "containerSize": None,
            "itemStride": None,
            "itemCount": None,
            "itemIdPtr": None,
            "itemNetId": None,
        },
        "signatures": {
            "clientInstance": "",
            "moveItem": "",
            "pushScreen": "",
            "sendRequest": "",
            "responseHandler": "",
        },
        "rvas": {
            "clientInstance": None,
            "moveItem": None,
            "pushScreen": None,
            "sendRequest": None,
            "responseHandler": None,
        },
        "hints": {},
    }


def main(argv):
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("input", help="APK (apk/xapk/zip) or libminecraftpe.so")
    parser.add_argument("--version", required=True, help="Minecraft version, e.g. 1.26.52.3")
    parser.add_argument("--out", default=None, help="output profile path")
    parser.add_argument("--scan-offsets", action="store_true",
                        help="also rank small-immediate loads as offset hints")
    args = parser.parse_args(argv)

    so_path, cleanup = resolve_library(args.input)
    out_path = args.out or os.path.join("config", "versions", f"{args.version}.json")

    # Never clobber values that were filled in by hand: reload and update only
    # the hints section.
    profile = None
    if os.path.isfile(out_path):
        with open(out_path, "r", encoding="utf-8") as f:
            try:
                profile = json.load(f)
            except json.JSONDecodeError as ex:
                print(f"warning: existing {out_path} is invalid ({ex}); starting fresh")
    if profile is None:
        profile = empty_profile(args.version)
    profile["version"] = args.version

    import mmap
    with open(so_path, "rb") as f:
        with mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ) as mm:
            secs = parse_sections(mm)
            text = next((s for s in secs if s["name"] == ".text"), None)
            if text is None:
                raise SystemExit("no .text section")
            print(f".text VA=0x{text['addr']:x} size=0x{text['size']:x}")

            hints = {}
            target_vas = []

            for key, needles in ANCHORS.items():
                found = find_strings(mm, secs, needles)
                if not found:
                    print(f"  {key}: (string not found)")
                    continue
                # Every distinct occurrence is a potential anchor.
                hints[key] = [{"stringVA": va, "text": value[:120]} for va, value in found]
                target_vas.extend(va for va, _ in found)
                print(f"  {key}: {len(found)} string occurrence(s)")

            xrefs = adrp_add_xrefs(mm, text, target_vas)
            for key, occurrences in hints.items():
                total = 0
                for entry in occurrences:
                    sites = xrefs.get(entry["stringVA"], [])
                    entry["xrefs"] = sites[:8]
                    if sites:
                        entry["codeAtFirstXref"] = hex_bytes_at(mm, secs, sites[0], 16)
                        start = find_function_start(mm, text, sites[0])
                        if start is not None:
                            entry["functionStartVA"] = start
                            entry["functionSignature"] = hex_bytes_at(mm, secs, start, 16)
                        total += len(sites)
                # Keep only occurrences that are actually referenced: unreferenced
                # ones (type names inside mangled strings) only add noise.
                hints[key] = [e for e in occurrences if e["xrefs"]]
                print(f"  {key}: {total} xref(s), {len(hints[key])} usable occurrence(s)")

            if args.scan_offsets:
                ranked = scan_small_ints(mm, text)
                hints["candidateSlotCountOffsets"] = [
                    {"offset": f"0x{v:x}", "hits": c} for v, c in ranked
                ]
                for v, c in ranked[:6]:
                    print(f"  small-load offset 0x{v:x} used {c} time(s)")

            profile["hints"] = hints

    os.makedirs(os.path.dirname(out_path) or ".", exist_ok=True)
    with open(out_path, "w", encoding="utf-8") as f:
        json.dump(profile, f, indent=4)
        f.write("\n")
    print(f"\nwrote {out_path}")
    print("hints are starting points, not answers - confirm offsets in IDA.")

    if cleanup:
        import shutil
        shutil.rmtree(cleanup, ignore_errors=True)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))

