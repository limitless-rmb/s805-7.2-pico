#!/usr/bin/env python3
import re, sys
K = "/root/k72/linux-7.2.7"
p = K + "/drivers/gpu/drm/meson/meson_drv.c"
s = open(p).read()
old = '''static const struct meson_drm_soc_attr meson_drm_soc_attrs[] = {
	/* S805X/S805Y HDMI PLL won't lock for HDMI PHY freq > 1,65GHz */
	{
		.limits = {
			.max_hdmi_phy_freq = 1650000000,
		},
		.attrs = (const struct soc_device_attribute []) {
			{ .soc_id = "GXL (S805*)", },
			{ /* sentinel */ }
		}
	},
};'''
new = '''static const struct meson_drm_soc_attr meson_drm_soc_attrs[] = {
	/* The maximum frequency of HDMI PHY on Meson8 and Meson8m2 is ~3GHz */
	{
		.limits = {
			.max_hdmi_phy_freq = 2976000000,
		},
		.attrs = (const struct soc_device_attribute []) {
			{ .soc_id = "Meson8 (S802)", },
			{ .soc_id = "Meson8m2 (S812)", },
			{ /* sentinel */ },
		}
	},
	/*
	 * GXL S805X/S805Y HDMI PLL won't lock for HDMI PHY freq > 1,65GHz.
	 * Meson8b (S805) only supports "1200p@60 max resolution" according to
	 * the public datasheet.
	 */
	{
		.limits = {
			.max_hdmi_phy_freq = 1650000000,
		},
		.attrs = (const struct soc_device_attribute []) {
			{ .soc_id = "GXL (S805*)", },
			{ .soc_id = "Meson8b (S805)", },
			{ /* sentinel */ }
		}
	},
};'''
if old not in s:
    print("PATTERN-NOT-FOUND")
    sys.exit(1)
open(p, "w").write(s.replace(old, new))
print("SOC_ATTRS-PATCHED")

# 清掉遗留 rej
import os
for root, dirs, files in os.walk(K):
    for f in files:
        if f.endswith(".rej") or f.endswith(".orig"):
            os.remove(os.path.join(root, f))
            print("removed", os.path.join(root, f))
