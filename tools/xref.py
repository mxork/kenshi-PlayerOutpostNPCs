"""Find callers/references to a function RVA in the exe: E9 thunks, then rel32
call/jmp/lea and absolute qword references to the function or its thunks.
Usage: python3 -I xref.py EXE RVA_HEX"""
import struct, sys, re
exe = open(sys.argv[1], 'rb').read()
target = 0x140000000 + int(sys.argv[2], 16)
pe = struct.unpack_from('<I', exe, 0x3c)[0]
nsec = struct.unpack_from('<H', exe, pe + 6)[0]; opt = struct.unpack_from('<H', exe, pe + 20)[0]
secs = []
for i in range(nsec):
    o = pe + 24 + opt + 40 * i
    name = exe[o:o + 8].rstrip(b'\0').decode()
    va, vs, rs, raw = struct.unpack_from('<IIII', exe, o + 12)[0], struct.unpack_from('<I', exe, o + 8)[0], struct.unpack_from('<I', exe, o + 16)[0], struct.unpack_from('<I', exe, o + 20)[0]
    va = struct.unpack_from('<I', exe, o + 12)[0]
    secs.append((name, va, vs, raw, rs))
def va_of(off):
    for n, va, vs, raw, rs in secs:
        if raw <= off < raw + rs: return 0x140000000 + va + off - raw
text = [s for s in secs if s[0] == '.text'][0]
_, tva, tvs, traw, trs = text
code = exe[traw:traw + trs]
def rel_refs(tgt):
    out = []
    for m in re.finditer(rb'[\xe8\xe9]', code):
        p = m.start()
        if p + 5 > len(code): continue
        if traw + p and 0x140000000 + tva + p + 5 + struct.unpack_from('<i', code, p + 1)[0] == tgt:
            out.append((0x140000000 + tva + p, chr(code[p]) == '\xe8' and 'call' or 'jmp'))
    # lea r64,[rip+disp]: 48/4c 8d modrm(00 xxx 101)
    for m in re.finditer(rb'[\x48\x4c]\x8d', code):
        p = m.start()
        if p + 7 > len(code) or (code[p + 2] & 0xc7) != 0x05: continue
        if 0x140000000 + tva + p + 7 + struct.unpack_from('<i', code, p + 3)[0] == tgt:
            out.append((0x140000000 + tva + p, 'lea'))
    return out
thunks = [a for a, k in rel_refs(target) if k == 'jmp']
print('target', hex(target), 'thunks', [hex(t) for t in thunks])
for t in [target] + thunks:
    for a, k in rel_refs(t):
        if k == 'jmp' and t == target and a in thunks: continue
        print('  ref to', hex(t), k, 'at', hex(a))
    q = struct.pack('<Q', t)
    for m in re.finditer(re.escape(q), exe):
        print('  qword to', hex(t), 'at', hex(va_of(m.start()) or 0))
