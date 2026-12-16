#!/usr/bin/env python3
import re
K = "/root/k72/linux-7.2.7"
p = K + "/drivers/gpu/drm/meson/meson_transwitch_hdmi.c"
s = open(p).read()
n0 = s

# 1) 保护 color_formats 位掩码用法，其余颜色格式枚举改名
s = re.sub(r"(color_formats\s*&\s*)DRM_COLOR_FORMAT_", r"\1@@MASK@@", s)
s = s.replace("DRM_COLOR_FORMAT_YCBCR444", "DRM_OUTPUT_COLOR_FORMAT_YCBCR444")
s = s.replace("DRM_COLOR_FORMAT_YCBCR422", "DRM_OUTPUT_COLOR_FORMAT_YCBCR422")
s = s.replace("@@MASK@@", "DRM_COLOR_FORMAT_")
a = s.count("DRM_OUTPUT_COLOR_FORMAT_YCBCR")

# 2) 所有 atomic_* 回调的旧签名 → commit 签名
s = re.sub(r"struct drm_bridge_state \*(old_bridge_state|bridge_state)\)",
           "struct drm_atomic_commit *state)", s)
s = re.sub(r"\n\s*struct drm_atomic_state \*state = (old_bridge_state|bridge_state)->base\.state;", "", s)
# 如果函数体里还引用 old_bridge_state/bridge_state，用 commit 取 bridge state
b = s.count("old_bridge_state")

if s != n0:
    open(p, "w").write(s)
print("colorfmt:", a, "oldbridge_left:", b)

# 打印 atomic_disable 头部确认
m = re.search(r"static void meson_txc_hdmi_bridge_atomic_disable\(.*?\n\{\n(?:.*\n){0,6}", s)
print(m.group(0) if m else "NO-DISABLE-FOUND")
