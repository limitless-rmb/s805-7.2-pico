#!/usr/bin/env python3
import re, sys
K = "/root/k72/linux-7.2.7"
p = K + "/drivers/gpu/drm/meson/meson_transwitch_hdmi.c"
s = open(p).read()
orig = s
cnt = {}

def rep(old, new, name):
    global s
    n = s.count(old)
    if n:
        s = s.replace(old, new)
    cnt[name] = n

# 1) attach: 7.2 传入 encoder
rep("""static int meson_txc_hdmi_bridge_attach(struct drm_bridge *bridge,
					enum drm_bridge_attach_flags flags)""",
    """static int meson_txc_hdmi_bridge_attach(struct drm_bridge *bridge,
					struct drm_encoder *encoder,
					enum drm_bridge_attach_flags flags)""",
    "attach_sig")

# 2) atomic_enable / atomic_disable: 7.2 用 struct drm_atomic_commit *
rep("""static void meson_txc_hdmi_bridge_atomic_enable(struct drm_bridge *bridge,
						struct drm_bridge_state *old_bridge_state)
{
	struct meson_txc_hdmi *priv = bridge_to_meson_txc_hdmi(bridge);
	struct drm_atomic_state *state = old_bridge_state->base.state;""",
    """static void meson_txc_hdmi_bridge_atomic_enable(struct drm_bridge *bridge,
						struct drm_atomic_commit *state)
{
	struct meson_txc_hdmi *priv = bridge_to_meson_txc_hdmi(bridge);""",
    "enable_sig")

rep("""static void meson_txc_hdmi_bridge_atomic_disable(struct drm_bridge *bridge,
						 struct drm_bridge_state *old_bridge_state)
{
	struct meson_txc_hdmi *priv = bridge_to_meson_txc_hdmi(bridge);
	struct drm_atomic_state *state = old_bridge_state->base.state;""",
    """static void meson_txc_hdmi_bridge_atomic_disable(struct drm_bridge *bridge,
						 struct drm_atomic_commit *state)
{
	struct meson_txc_hdmi *priv = bridge_to_meson_txc_hdmi(bridge);""",
    "disable_sig")

# 3) detect: 7.2 传入 connector
rep("static enum drm_connector_status meson_txc_hdmi_bridge_detect(struct drm_bridge *bridge)",
    """static enum drm_connector_status meson_txc_hdmi_bridge_detect(struct drm_bridge *bridge,
							      struct drm_connector *connector)""",
    "detect_sig")

# 4) get_dai_id: 7.2 多一个 void *data
rep("""static int meson_txc_hdmi_hdmi_codec_get_dai_id(struct snd_soc_component *component,
						struct device_node *endpoint)""",
    """static int meson_txc_hdmi_hdmi_codec_get_dai_id(struct snd_soc_component *component,
						struct device_node *endpoint,
						void *data)""",
    "daiid_sig")

# 5) 颜色格式枚举改名
cnt["colorfmt"] = s.count("DRM_COLOR_FORMAT_YCBCR444") + s.count("DRM_COLOR_FORMAT_YCBCR422")
s = s.replace("info->color_formats & DRM_COLOR_FORMAT_YCBCR444", "@@KEEP444@@")
s = s.replace("DRM_COLOR_FORMAT_YCBCR444", "DRM_OUTPUT_COLOR_FORMAT_YCBCR444")
s = s.replace("DRM_COLOR_FORMAT_YCBCR422", "DRM_OUTPUT_COLOR_FORMAT_YCBCR422")
s = s.replace("@@KEEP444@@", "info->color_formats & DRM_COLOR_FORMAT_YCBCR444")

# 6) platform_driver .remove_new -> .remove
rep("\t.remove_new\t= meson_txc_hdmi_remove,", "\t.remove\t\t= meson_txc_hdmi_remove,", "remove_new")

if s != orig:
    open(p, "w").write(s)
print("CHANGES:", cnt)
