#!/usr/bin/env python3
# 给 meson VD1 路径加临时调试打印
import shutil, time, sys

K = '/root/k72/linux-7.2.7/drivers/gpu/drm/meson/'
crtc = K + 'meson_crtc.c'
canvas = '/root/k72/linux-7.2.7/drivers/soc/amlogic/meson-canvas.c'
ts = time.strftime('%Y%m%d-%H%M%S')

s = open(crtc).read()
if 'PICO72DBG-IRQ' in s:
    print('crtc 已插桩，跳过')
else:
    shutil.copy(crtc, crtc + '.bak-dbg-' + ts)
    old = '''	/* Update the VD1 registers */
	if (priv->viu.vd1_enabled && priv->viu.vd1_commit) {
'''
    new = '''	/* Update the VD1 registers */
	if (priv->viu.vd1_enabled && priv->viu.vd1_commit) {
		pr_info("PICO72DBG-IRQ vd1 en=%d commit=%d addr0=%pad stride0=%d h0=%d addr1=%pad stride1=%d h1=%d planes=%d cid0=%d cid1=%d fmtctrl=%08x gen=%08x gen2=%08x\\n",
			priv->viu.vd1_enabled, priv->viu.vd1_commit,
			&priv->viu.vd1_addr0, priv->viu.vd1_stride0, priv->viu.vd1_height0,
			&priv->viu.vd1_addr1, priv->viu.vd1_stride1, priv->viu.vd1_height1,
			priv->viu.vd1_planes, priv->canvas_id_vd1_0, priv->canvas_id_vd1_1,
			priv->viu.viu_vd1_fmt_ctrl, priv->viu.vd1_if0_gen_reg,
			priv->viu.vd1_if0_gen_reg2);
'''
    if old not in s:
        print('FAIL 找不到 VD1 块')
        sys.exit(1)
    s = s.replace(old, new, 1)
    open(crtc, 'w').write(s)
    print('crtc 插桩完成')

s2 = open(canvas).read()
if 'PICO72DBG-CANVAS' in s2:
    print('canvas 已插桩，跳过')
else:
    shutil.copy(canvas, canvas + '.bak-dbg-' + ts)
    old2 = '''	canvas_write(canvas, DMC_CAV_LUT_ADDR,
		     CANVAS_LUT_WR_EN | canvas_index);
'''
    new2 = '''	canvas_write(canvas, DMC_CAV_LUT_ADDR,
		     CANVAS_LUT_WR_EN | canvas_index);

	pr_info("PICO72DBG-CANVAS id=%u addr=%pad stride=%u h=%u endian=%u blk=%u\\n",
		canvas_index, (void *)&addr, stride, height, endian, blkmode);
'''
    if old2 not in s2:
        print('FAIL 找不到 canvas 写点')
        sys.exit(1)
    s2 = s2.replace(old2, new2, 1)
    open(canvas, 'w').write(s2)
    print('canvas 插桩完成')
