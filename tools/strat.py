#!/usr/bin/env python3
"""Annotates UNK_/DAT_ addresses in decompiled C with the C string found there.
    python3 -I tools/strat.py re/Kenshi_x64.exe < re/out.c"""
import re, struct, sys
b = open(sys.argv[1], 'rb').read()
pe = struct.unpack_from('<I', b, 0x3c)[0]
n = struct.unpack_from('<H', b, pe + 6)[0]; opt = struct.unpack_from('<H', b, pe + 20)[0]
secs = []
for i in range(n):
    o = pe + 24 + opt + 40 * i
    vs, va, rs, raw = struct.unpack_from('<IIII', b, o + 8); secs.append((va, vs, raw))
def at(v):
    r = v - 0x140000000
    for va, vs, raw in secs:
        if va <= r < va + vs:
            s = raw + r - va
            e = b.find(b'\0', s, s + 200)
            t = b[s:e]
            if e > s and all(32 <= c < 127 for c in t):
                return t.decode()
def sub(m):
    s = at(int(m.group(2), 16))
    return m.group(0) + ('/*"%s"*/' % s if s else '')
sys.stdout.write(re.sub(r'(UNK|DAT|s)_(?:0x)?([0-9a-f]{9,12})', sub, sys.stdin.read()))
