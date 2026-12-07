import sys,struct,re,bisect
exe=open(sys.argv[1],'rb').read()
pe=struct.unpack_from('<I',exe,0x3c)[0]
nsec=struct.unpack_from('<H',exe,pe+6)[0]; opt=struct.unpack_from('<H',exe,pe+20)[0]
secs=[]
for i in range(nsec):
    o=pe+24+opt+40*i
    va,vs=struct.unpack_from('<II',exe,o+12)[0],struct.unpack_from('<I',exe,o+8)[0]
    va=struct.unpack_from('<I',exe,o+12)[0]; raw=struct.unpack_from('<I',exe,o+20)[0]; rs=struct.unpack_from('<I',exe,o+16)[0]
    secs.append((va,vs,raw))
def off(va):
    r=va-0x140000000
    for sva,vs,raw in secs:
        if sva<=r<sva+vs: return raw+r-sva
labels={}
for l in open(sys.argv[2]):
    a,n=l.rstrip('\n').split(' ',1); labels[int(a,16)+0x140000000]=n
def name(va,depth=0):
    if va in labels: return labels[va]
    o=off(va)
    if o is None: return None
    if exe[o]==0xe9 and depth<3:
        return name(va+5+struct.unpack_from('<i',exe,o+1)[0],depth+1)
    if exe[o:o+2]==b'\xff\x25': return 'IMPORT?'
    return None
src=sys.stdin.read()
seen=set()
for m in re.finditer(r'(func|DAT|_DAT)_(?:0x)?([0-9a-f]{9,12})',src):
    k=m.group(0)
    if k in seen: continue
    seen.add(k); va=int(m.group(2),16)
    if m.group(1)=='func': print(k,'->',name(va))
    else:
        o=off(va)
        if o is not None: print(k,'= float %g / int %d'%(struct.unpack_from('<f',exe,o)[0],struct.unpack_from('<i',exe,o)[0]))
