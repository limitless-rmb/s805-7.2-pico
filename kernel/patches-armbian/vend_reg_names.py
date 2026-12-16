import re, collections
p='/root/k72/amports-s805/vendor/arch/arm/mach-meson8b/include/mach/register.h'
s=open(p, errors='ignore').read()
d={}
for m in re.finditer(r'^#define\s+(\w+)\s+0x([0-9a-fA-F]{4})\b', s, re.M):
    v=int(m.group(2),16)
    blk=v>>8
    d.setdefault(blk, []).append((v, m.group(1)))
for blk in sorted(d):
    names=[n for _,n in d[blk][:4]]
    print("%04x: %s" % (blk<<8, ", ".join(names)))
