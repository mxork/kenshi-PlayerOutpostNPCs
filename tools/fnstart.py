#!/usr/bin/env python3
"""Guesses the start of the function containing each game RVA: the first byte
after a run of int3 (CC) padding before it.  python3 -I tools/fnstart.py EXE RVA..."""
import struct, sys
b = open(sys.argv[1], 'rb').read()
pe = struct.unpack_from('<I', b, 0x3c)[0]
n = struct.unpack_from('<H', b, pe + 6)[0]; opt = struct.unpack_from('<H', b, pe + 20)[0]
secs = []
for i in range(n):
    o = pe + 24 + opt + 40 * i
    vs, va, rs, raw = struct.unpack_from('<IIII', b, o + 8); secs.append((va, vs, raw))
for a in sys.argv[2:]:
    r = int(a, 16) & 0xffffffff
    for va, vs, raw in secs:
        if va <= r < va + vs:
            p = raw + r - va
            while not (b[p - 1] == 0xcc and b[p - 2] == 0xcc and b[p] != 0xcc):
                p -= 1
            print(a, hex(p - raw + va))
