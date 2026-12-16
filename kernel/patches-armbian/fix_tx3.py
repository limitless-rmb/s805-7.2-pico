#!/usr/bin/env python3
import re
K = "/root/k72/linux-7.2.7"
p = K + "/drivers/gpu/drm/meson/meson_transwitch_hdmi.c"
s = open(p).read()
n0 = s
s = re.sub(r"color_formats\s*&\s*DRM_COLOR_FORMAT_(YCBCR\d+)",
           r"color_formats \& BIT(DRM_OUTPUT_COLOR_FORMAT_\1)", s)
s = re.sub(r"color_formats\s*&\s*DRM_OUTPUT_COLOR_FORMAT_(YCBCR\d+)",
           r"color_formats \& BIT(DRM_OUTPUT_COLOR_FORMAT_\1)", s)
left = len(re.findall(r"DRM_COLOR_FORMAT_", s))
if s != n0:
    open(p, "w").write(s)
print("left_DRM_COLOR_FORMAT:", left)
print("diff_lines:", sum(1 for a, b in zip(n0.split("\n"), s.split("\n")) if a != b))
