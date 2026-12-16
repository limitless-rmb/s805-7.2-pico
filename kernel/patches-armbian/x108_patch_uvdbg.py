import io, re
p = "/root/k72/linux-7.2.7/drivers/gpu/drm/meson/meson_overlay.c"
s = io.open(p, encoding="utf-8").read()

if "PICO72DBG-UV" in s:
    print("already patched")
else:
    old = """		gem = drm_fb_dma_get_gem_obj(fb, 1);
		priv->viu.vd1_addr1 = gem->dma_addr + fb->offsets[1];"""
    new = """		gem = drm_fb_dma_get_gem_obj(fb, 1);
		priv->viu.vd1_addr1 = gem->dma_addr + fb->offsets[1];
		pr_info("PICO72DBG-UV addr0=%pad addr1=%pad off1=%u stride1=%u h1=%u\\n",
			&priv->viu.vd1_addr0, &priv->viu.vd1_addr1,
			fb->offsets[1], priv->viu.vd1_stride1,
			priv->viu.vd1_height1);
		if (gem->vaddr && fb->offsets[1] + 16 <= gem->base.size)
			pr_info("PICO72DBG-UVDATA %*ph\\n", 16,
				(u8 *)gem->vaddr + fb->offsets[1]);"""
    if old not in s:
        print("PATTERN NOT FOUND")
    else:
        s = s.replace(old, new, 1)
        io.open(p, "w", encoding="utf-8").write(s)
        print("patched OK")
