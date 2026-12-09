#!/usr/bin/env python3
"""Does to a .mod's header what the FCS does on a Workshop upload, in place:
the description becomes the Steam text (with CRLF line ends, as the FCS writes
it), and the version and the counter after the references go up by one
(FCS uploads: version 1, 3, 4, 5; counter 3, 8, 9, 10). The records after
the header are kept byte for byte.
    python3 -I tools/mod_header.py mod/PlayerOutpostNPCs.mod steam_description.txt [OUT]
    python3 -I tools/mod_header.py --show mod/PlayerOutpostNPCs.mod
Header (format 16/17): i32 format, i32 header length, then i32 version,
author, description, dependencies, references (each i32 length + UTF-8),
i32 counter, 6 bytes (zero so far)."""
import struct, sys


def read_string(b, o):
    n = struct.unpack_from('<i', b, o)[0]
    return b[o + 4:o + 4 + n], o + 4 + n


def parse(b):
    fmt, length = struct.unpack_from('<ii', b, 0)
    if fmt not in (16, 17):
        raise SystemExit('unknown .mod format %d' % fmt)
    end = 8 + length
    version = struct.unpack_from('<i', b, 8)[0]
    o, strings = 12, []
    for _ in range(4):
        s, o = read_string(b, o)
        strings.append(s)
    counter = struct.unpack_from('<i', b, o)[0]
    rest = b[o + 4:end]
    if len(rest) != 6:
        raise SystemExit('unexpected header tail: %s' % b[o:end].hex())
    return fmt, version, strings, counter, rest, b[end:]


def build(fmt, version, strings, counter, rest, body):
    header = struct.pack('<i', version)
    for s in strings:
        header += struct.pack('<i', len(s)) + s
    header += struct.pack('<i', counter) + rest
    return struct.pack('<ii', fmt, len(header)) + header + body


def main():
    if sys.argv[1] == '--show':
        fmt, version, strings, counter, rest, body = parse(open(sys.argv[2], 'rb').read())
        print('format %d version %d counter %d author %r description %d bytes'
              ' dependencies %r references %r body %d bytes'
              % (fmt, version, counter, strings[0].decode(), len(strings[1]),
                 strings[2].decode(), strings[3].decode(), len(body)))
        return
    path, text = sys.argv[1], sys.argv[2]
    out = sys.argv[3] if len(sys.argv) > 3 else path
    fmt, version, strings, counter, rest, body = parse(open(path, 'rb').read())
    desc = open(text, encoding='utf-8').read().replace('\r\n', '\n').rstrip('\n')
    strings[1] = desc.replace('\n', '\r\n').encode('utf-8')
    data = build(fmt, version + 1, strings, counter + 1, rest, body)
    # the result must read back as written
    check = parse(data)
    assert check[1] == version + 1 and check[2] == strings and check[5] == body
    open(out, 'wb').write(data)
    print('%s: version %d -> %d, counter %d -> %d, description %d bytes'
          % (out, version, version + 1, counter, counter + 1, len(strings[1])))


main()
