#!/usr/bin/env python3
"""Game RVAs of KenshiLib exports, for decompiling the 1.0.65 binary.

    python3 -I tools/rva.py <substring>...    (matched against mangled names)

KenshiLib's export stubs start at 0x15b46 (RVA in KenshiLib.dll), 6 bytes each;
a stub's index into re/Steam_1.0.65.br (raw u32 array) is the game RVA.
Exports that are not stubs (data, KenshiLib's own code) print "-".
"""
import os, struct, sys

HERE = os.path.dirname(os.path.abspath(__file__))
RE = os.path.join(HERE, "..", "re")
STUB0, STUB_SIZE = 0x15b46, 6


def exports(path):
    b = open(path, "rb").read()
    pe = struct.unpack_from("<I", b, 0x3c)[0]
    nsec = struct.unpack_from("<H", b, pe + 6)[0]
    opt = pe + 24
    secs = []
    so = opt + struct.unpack_from("<H", b, pe + 20)[0]
    for i in range(nsec):
        va, size, raw = struct.unpack_from("<III", b, so + i * 40 + 12)
        vsize = struct.unpack_from("<I", b, so + i * 40 + 8)[0]
        secs.append((va, max(size, vsize), raw))
    def off(rva):
        for va, size, raw in secs:
            if va <= rva < va + size:
                return rva - va + raw
        raise ValueError(hex(rva))
    exp_rva = struct.unpack_from("<I", b, opt + 112)[0]
    e = off(exp_rva)
    nfun, nnames, afun, aname, aord = struct.unpack_from("<IIIII", b, e + 20)
    funs = [struct.unpack_from("<I", b, off(afun) + 4 * i)[0] for i in range(nfun)]
    for i in range(nnames):
        np = struct.unpack_from("<I", b, off(aname) + 4 * i)[0]
        o = struct.unpack_from("<H", b, off(aord) + 2 * i)[0]
        s = off(np)
        name = b[s:b.index(b"\0", s)].decode()
        yield name, funs[o]


def main():
    rvas = open(os.path.join(RE, "Steam_1.0.65.br"), "rb").read()
    table = struct.unpack("<%dI" % (len(rvas) // 4), rvas)
    for name, rva in exports(os.path.join(RE, "KenshiLib.dll")):
        if not all(s in name for s in sys.argv[1:]):
            continue
        idx, rem = divmod(rva - STUB0, STUB_SIZE)
        game = "%x" % table[idx] if rem == 0 and 0 <= idx < len(table) else "-"
        print(game, name)


if __name__ == "__main__":
    main()
