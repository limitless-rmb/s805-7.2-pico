#!/usr/bin/env python3
import sys
K = "/root/k72/linux-7.2.7"
p = K + "/drivers/gpu/drm/meson/meson_drv.c"
s = open(p).read()
old = """	if (meson_vpu_is_compatible(priv, VPU_COMPATIBLE_M8) ||
	    meson_vpu_is_compatible(priv, VPU_COMPATIBLE_M8B) ||
	    meson_vpu_is_compatible(priv, VPU_COMPATIBLE_M8M2))
		preferred_bpp = 24;
	else
		preferred_bpp = 32;

	drm_fbdev_dma_setup(priv->drm, preferred_bpp);"""
new = """	if (meson_vpu_is_compatible(priv, VPU_COMPATIBLE_M8) ||
	    meson_vpu_is_compatible(priv, VPU_COMPATIBLE_M8B) ||
	    meson_vpu_is_compatible(priv, VPU_COMPATIBLE_M8M2))
		drm_client_setup_with_fourcc(priv->drm, DRM_FORMAT_RGB888);
	else
		drm_client_setup(priv->drm, NULL);"""
if old in s:
    s = s.replace(old, new)
    # preferred_bpp 变量不再需要
    s = s.replace("\tunsigned int preferred_bpp;\n\n", "")
    open(p, "w").write(s)
    print("FBDEV-PATCHED")
elif "drm_client_setup_with_fourcc(priv->drm" in s:
    print("FBDEV-ALREADY")
else:
    print("FBDEV-PATTERN-NOT-FOUND")
    sys.exit(1)
