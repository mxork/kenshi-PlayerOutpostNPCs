#!/usr/bin/env python3
"""Checks that every import of the built DLL from KenshiLib.dll and
MyGUIEngine_x64.dll exists in the *installed* copies.
    python3 -I tools/check_imports.py build/PlayerOutpostNPCs.dll [KENSHI_DIR]"""
import os, re, subprocess, sys
dll = sys.argv[1]
K = sys.argv[2] if len(sys.argv) > 2 else os.path.expanduser(
    '~/.local/share/Steam/steamapps/common/Kenshi')
def dump(path):
    return subprocess.run(['x86_64-w64-mingw32-objdump', '-p', path],
                          capture_output=True, text=True).stdout
imports, cur = {}, None
for l in dump(dll).splitlines():
    m = re.match(r'\s*DLL Name: (\S+)', l)
    if m:
        cur = m.group(1); imports[cur] = []; continue
    m = re.match(r'\t[0-9a-f]{8}\s+\S+\s+[0-9a-f]{4}\s+(\S+)$', l)
    if cur and m:
        imports[cur].append(m.group(1))
bad = 0
for name in ('KenshiLib.dll', 'MyGUIEngine_x64.dll'):
    exports = set(re.findall(r'^\t\[\s*\d+\] .*? (\S+)$', dump(os.path.join(K, name)), re.M))
    missing = [n for n in imports.get(name, []) if n not in exports]
    bad += len(missing)
    print('%s: %d imports, %d missing' % (name, len(imports.get(name, [])), len(missing)))
    for n in missing:
        print('   ', n)
sys.exit(1 if bad else 0)
