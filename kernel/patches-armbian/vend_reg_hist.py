import re, collections
p='/root/k72/amports-s805/vendor/arch/arm/mach-meson8b/include/mach/register.h'
s=open(p, errors='ignore').read()
vals=set()
for m in re.finditer(r'^#define\s+\w+\s+0x([0-9a-fA-F]{4})\b', s, re.M):
    vals.add(int(m.group(1),16))
h=collections.Counter(v>>8 for v in vals)
for k in sorted(h):
    if h[k] > 2:
        print("%04x: %d" % (k<<8, h[k]))
