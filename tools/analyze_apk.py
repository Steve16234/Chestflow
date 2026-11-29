"""Inspect an Android arm64 libminecraftpe.so for useful exported symbols and
Itanium RTTI typeinfo names. This is a research helper; not shipped in the mod.

Usage:
  python tools/analyze_apk.py "<path-to-apk>" [cache-dir]
"""
import io
import os
import re
import struct
import sys
import zipfile

KEYWORDS = (
    "chest", "container", "itemstack", "blockactor", "player", "level",
    "dimension", "inventory", "actor", "screen", "hud", "menu", "slot",
    "barrel", "shulker", "blockpos", "command", "item", "gui", "form",
)

SHT_SYMTAB = 2
SHT_DYNSYM = 11


def u16(b, o):
    return struct.unpack_from("<H", b, o)[0]


def u32(b, o):
    return struct.unpack_from("<I", b, o)[0]


def u64(b, o):
    return struct.unpack_from("<Q", b, o)[0]


def parse_elf(data):
    if data[:4] != b"\x7fELF":
        raise ValueError("not an ELF file")
    if data[4] != 2:
        raise ValueError("not ELF64")
    e_shoff = u64(data, 0x28)
    e_shentsize = u16(data, 0x3A)
    e_shnum = u16(data, 0x3C)
    e_shstrndx = u16(data, 0x3E)

    sections = []
    for i in range(e_shnum):
        off = e_shoff + i * e_shentsize
        sh_name = u32(data, off)
        sh_type = u32(data, off + 4)
        sh_offset = u64(data, off + 0x18)
        sh_size = u64(data, off + 0x20)
        sh_link = u32(data, off + 0x28)
        sh_entsize = u64(data, off + 0x38)
        sections.append({
            "name_off": sh_name, "type": sh_type, "offset": sh_offset,
            "size": sh_size, "link": sh_link, "entsize": sh_entsize,
        })

    shstr = sections[e_shstrndx]
    shstr_data = data[shstr["offset"]:shstr["offset"] + shstr["size"]]
    for s in sections:
        end = shstr_data.find(b"\x00", s["name_off"])
        s["name"] = shstr_data[s["name_off"]:end].decode("utf-8", "replace")
    return sections


def read_symbols(data, sections):
    out = []
    for s in sections:
        if s["type"] not in (SHT_SYMTAB, SHT_DYNSYM):
            continue
        strtab = sections[s["link"]]
        strings = data[strtab["offset"]:strtab["offset"] + strtab["size"]]
        entsize = s["entsize"] or 24
        count = s["size"] // entsize
        for i in range(count):
            off = s["offset"] + i * entsize
            name_off = u32(data, off)
            if name_off >= len(strings):
                continue
            end = strings.find(b"\x00", name_off)
            name = strings[name_off:end].decode("utf-8", "replace")
            if not name:
                continue
            info = data[off + 4]
            out.append({
                "name": name, "section": s["name"], "type": info & 0xF,
                "value": u64(data, off + 8), "size": u64(data, off + 16),
            })
    return out


def interesting(name):
    n = name.lower()
    return any(k in n for k in KEYWORDS)


def main():
    if len(sys.argv) < 2:
        print("usage: analyze_apk.py <apk> [cache-dir]")
        return 2
    apk_path = sys.argv[1]
    cache_dir = sys.argv[2] if len(sys.argv) > 2 else os.environ.get("TEMP", ".")
    os.makedirs(cache_dir, exist_ok=True)
    so_name = "libminecraftpe.so"
    cached = os.path.join(cache_dir, "mcpe-1.26.66.1-" + so_name)

    if not os.path.exists(cached):
        print(f"extracting {so_name} from APK -> {cached} (this can take a minute)")
        with zipfile.ZipFile(apk_path) as z:
            target = next(i for i in z.infolist() if i.filename.endswith("/" + so_name)
                          or i.filename == so_name)
            with z.open(target) as src, open(cached, "wb") as dst:
                while True:
                    chunk = src.read(4 * 1024 * 1024)
                    if not chunk:
                        break
                    dst.write(chunk)
    else:
        print(f"using cached {cached}")

    size = os.path.getsize(cached)
    print(f"so size: {size} bytes ({size / 1024 / 1024:.1f} MiB)")
    with open(cached, "rb") as f:
        # mmap would be nicer but plain read is fine here.
        data = f.read()

    sections = parse_elf(data)
    print("sections:", ", ".join(s["name"] for s in sections))

    symbols = read_symbols(data, sections)
    print(f"symbols parsed: {len(symbols)}")
    seen = set()
    hits = []
    for sym in symbols:
        if interesting(sym["name"]) and sym["name"] not in seen:
            seen.add(sym["name"])
            hits.append(sym)
    print(f"\n=== exported/interesting symbols ({len(hits)}) ===")
    for sym in hits[:400]:
        print(f"  [{sym['section']}] {sym['name'][:180]} @ 0x{sym['value']:x} size={sym['size']}")
    if len(hits) > 400:
        print(f"  ... {len(hits) - 400} more")

    print("\n=== RTTI typeinfo names (Itanium _ZTS) ===")
    rtti = set()
    pattern = re.compile(rb"_ZTS(?:N)?[0-9A-Za-z_$\.]+(?:[0-9A-Za-z_$\.]+)*E?")
    for match in pattern.finditer(data):
        raw = match.group(0).decode("ascii", "ignore")
        if interesting(raw):
            rtti.add(raw)
    for name in sorted(rtti)[:400]:
        print("  " + name[:200])
    print(f"RTTI hits: {len(rtti)}")

    print("\n=== length-prefixed class names in .rodata (candidate typeinfo names) ===")
    rod = next((s for s in sections if s["name"] == ".rodata"), None)
    if rod:
        blob = data[rod["offset"]:rod["offset"] + rod["size"]]
        found = set()
        lp = re.compile(rb"(?:^|[^0-9])([0-9]{2,3})([A-Za-z_][A-Za-z0-9_]{2,120})")
        for m in lp.finditer(blob):
            declared = int(m.group(1))
            name = m.group(2).decode("ascii", "ignore")
            if declared == len(name) and interesting(name):
                found.add(name)
        for name in sorted(found)[:300]:
            print("  " + name)
        print(f"length-prefixed hits: {len(found)}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
