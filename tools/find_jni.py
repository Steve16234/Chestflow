"""Find exported JNI symbols related to Minecraft runtime in libminecraftpe.so."""
import struct
import sys

p = sys.argv[1]
filters = [x.lower() for x in sys.argv[2:]] or ['jni', 'minecraft', 'level', 'player']
f = open(p, 'rb')
d = f.read(64)
e_shoff = struct.unpack_from('<Q', d, 0x28)[0]
e_shentsize = struct.unpack_from('<H', d, 0x3A)[0]
e_shnum = struct.unpack_from('<H', d, 0x3C)[0]
e_shstrndx = struct.unpack_from('<H', d, 0x3E)[0]
f.seek(e_shoff)
sh = f.read(e_shentsize * e_shnum)
secs = []
for i in range(e_shnum):
    o = i * e_shentsize
    name = struct.unpack_from('<I', sh, o)[0]
    off = struct.unpack_from('<Q', sh, o + 0x18)[0]
    size = struct.unpack_from('<Q', sh, o + 0x20)[0]
    link = struct.unpack_from('<I', sh, o + 0x28)[0]
    ent = struct.unpack_from('<Q', sh, o + 0x38)[0]
    secs.append((name, off, size, link, ent))
f.seek(secs[e_shstrndx][1])
shstr = f.read(secs[e_shstrndx][2])

def sname(i):
    o = secs[i][0]
    return shstr[o:shstr.find(b'\x00', o)].decode()

dynsym = next(i for i, s in enumerate(secs) if sname(i) == '.dynsym')
dynstr = next(i for i, s in enumerate(secs) if sname(i) == '.dynstr')
f.seek(secs[dynstr][1])
st = f.read(secs[dynstr][2])
f.seek(secs[dynsym][1])
sy = f.read(secs[dynsym][2])
ent = secs[dynsym][4] or 24

for j in range(len(sy) // ent):
    o = j * ent
    no = struct.unpack_from('<I', sy, o)[0]
    if no >= len(st):
        continue
    e = st.find(b'\x00', no)
    n = st[no:e].decode('utf-8', 'replace')
    if any(t in n.lower() for t in filters):
        addr = struct.unpack_from('<Q', sy, o + 8)[0]
        print(f'0x{addr:08x} {n}')
