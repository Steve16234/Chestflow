import mmap
import re
import struct
import sys

so = sys.argv[1]
terms = [t.lower() for t in sys.argv[2:]]
# Itanium mangling encodes class/function names as length-prefixed source names.
# We decode all printable-ASCII substrings then regex for game terms.
pat = re.compile(rb'(?<![A-Za-z0-9_])[A-Za-z_][A-Za-z0-9_:]{3,120}(?![A-Za-z0-9_])')
with open(so, 'rb') as f, mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ) as mm:
    for term in terms:
        needle = term.encode('ascii')
        hits = {}
        pos = 0
        while len(hits) < 200:
            idx = mm.find(needle, pos)
            if idx < 0:
                break
            pos = idx + 1
            # look at a window and extract identifier-like tokens
            lo = max(0, idx - 120)
            hi = min(len(mm), idx + 160)
            for m in pat.finditer(mm[lo:hi]):
                s = m.group(0).decode('ascii', 'ignore')
                if term in s.lower():
                    off = lo + m.start()
                    hits.setdefault(s, off)
        print(f'=== {term}: {len(hits)} tokens ===')
        for s, off in sorted(hits.items(), key=lambda kv: kv[1])[:120]:
            print(f'  0x{off:x} {s[:140]}')
