import mmap
import struct
import sys

so = sys.argv[1]
needles = [x.encode('ascii') for x in sys.argv[2:]]
with open(so, 'rb') as f, mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ) as mm:
    for needle in needles:
        hit = mm.find(needle)
        print(f'=== {needle.decode()} @ {hex(hit) if hit>=0 else "not found"} ===')
        if hit < 0:
            continue
        # Print bytes around as a hexdump to see what string table this is in.
        lo = max(0, hit - 200)
        hi = min(len(mm), hit + len(needle) + 400)
        chunk = mm[lo:hi]
        print('ASCII:', ''.join(chr(c) if 32 <= c < 127 else '.' for c in chunk))
