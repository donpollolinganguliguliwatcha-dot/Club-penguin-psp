#!/usr/bin/env python3
"""Converte ISO em CSO (v1, bloco 2048, deflate)."""
import sys, struct, zlib
src, dst = sys.argv[1], sys.argv[2]
BS = 2048
data = open(src, 'rb').read()
total = len(data)
if total % BS:
    data += b'\0' * (BS - total % BS)
n = len(data) // BS
pos = 24 + (n + 1) * 4
index, blocks = [], []
for i in range(n):
    blk = data[i*BS:(i+1)*BS]
    c = zlib.compressobj(9, zlib.DEFLATED, -15)
    comp = c.compress(blk) + c.flush()
    if len(comp) >= BS:
        index.append(pos | 0x80000000); comp = blk
    else:
        index.append(pos)
    blocks.append(comp); pos += len(comp)
index.append(pos)
with open(dst, 'wb') as f:
    f.write(struct.pack('<4sIQIBBBB', b'CISO', 24, len(data), BS, 1, 0, 0, 0))
    f.write(struct.pack('<%dI' % len(index), *index))
    for b in blocks: f.write(b)
print("ok", total, "->", pos)
