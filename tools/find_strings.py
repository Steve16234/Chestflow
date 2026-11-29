"""Search a cached Minecraft PE ELF for raw ASCII/class-name substrings and dump
context offsets. Full-string search is much slower than symbol parsing, so this
script takes explicit terms and scans in chunks.
"""
import mmap
import os
import sys

terms = sys.argv[2:]
so = sys.argv[1]
if not terms:
    print("usage: find_strings.py <so> <term> [term...]")
    sys.exit(2)

with open(so, "rb") as f:
    with mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ) as mm:
        for term in terms:
            needle = term.lower().encode("ascii")
            hits = []
            start = 0
            while True:
                idx = mm.find(needle, start)
                if idx < 0:
                    break
                hits.append(idx)
                start = idx + 1
                if len(hits) >= 30:
                    break
            print(f"=== {term}: {len(hits)} hits ===")
            for idx in hits:
                lo = max(0, idx - 80)
                hi = min(len(mm), idx + len(needle) + 80)
                raw = mm[lo:hi]
                text = "".join(chr(c) if 32 <= c < 127 else "." for c in raw)
                print(f"  0x{idx:x}: {text}")
