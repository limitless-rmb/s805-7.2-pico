#!/usr/bin/env python3
K = "/root/k72/linux-7.2.7"
p = K + "/drivers/gpu/drm/meson/meson_transwitch_hdmi.c"
s = open(p).read()
n = s.count("\\&")
s = s.replace("\\&", "&")
open(p, "w").write(s)
print("fixed_backslash_amp:", n)
