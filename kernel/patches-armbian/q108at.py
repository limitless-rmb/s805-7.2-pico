import re, collections
s = open('/root/k72/linux-7.2.7/drivers/gpu/drm/meson/meson_registers.h').read()
vals = set(int(x, 16) for x in re.findall(r'0x([0-9a-fA-F]{4})\b', s))
h = collections.Counter(v >> 8 for v in vals)
for k in sorted(h):
    print("%04x-%04x: %d" % (k << 8, (k << 8) + 255, h[k]))
