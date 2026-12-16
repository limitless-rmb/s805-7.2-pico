#!/usr/bin/env python3
K = "/root/k72/linux-7.2.7"
p = K + "/drivers/gpu/drm/meson/meson_drv.c"
s = open(p).read()
if "drm/drm_fourcc.h" not in s:
    s = s.replace('#include <drm/drm_fbdev_dma.h>',
                  '#include <drm/drm_fbdev_dma.h>\n#include <drm/drm_fourcc.h>')
    open(p, "w").write(s)
    print("FOURCC-INCLUDE-ADDED")
else:
    print("FOURCC-ALREADY")
