#!/usr/bin/env python3
"""Writes an empty Kenshi .mod (format 17, no records), so the launcher lists
the mod. Run once; once the file has been edited in the FCS, do not run again.
    python3 tools/make_mod.py mod/JustDyeAlready.mod "Author" "Description"
The layout copies SparringRedux.mod as the FCS wrote it."""
import struct, sys

def s(text):
    b = text.encode('utf8')
    return struct.pack('<i', len(b)) + b

path, author, description = sys.argv[1:4]
header = struct.pack('<i', 1) + s(author) + s(description) + s('') + s('') \
    + bytes.fromhex('02000000000000000000')
body = struct.pack('<i', 9) + struct.pack('<i', 0)  # last ID, record count
with open(path, 'xb') as out:
    out.write(struct.pack('<ii', 17, len(header)) + header + body)
