#!/usr/bin/env python3
# 修 meson8b VD1 canvas endian：canvas 硬件不支持 endian swap 时用 0
import re, shutil, time, sys

p = '/root/k72/linux-7.2.7/drivers/gpu/drm/meson/meson_crtc.c'
shutil.copy(p, p + '.bak-endian-' + time.strftime('%Y%m%d-%H%M%S'))
s = open(p).read()

if 'meson_vd1_canvas_endian' in s:
    print('已打过补丁，跳过')
    sys.exit(0)

helper = '''/*
 * PICO72: Meson8/8b/8m2 canvas hardware has no endianness swap support,
 * meson_canvas_config() returns -EINVAL when endian != 0 and the canvas is
 * then left unconfigured (VD1 reads all-zero -> green screen).
 */
static unsigned int meson_vd1_canvas_endian(struct meson_drm *priv)
{
	if (meson_vpu_is_compatible(priv, VPU_COMPATIBLE_M8) ||
	    meson_vpu_is_compatible(priv, VPU_COMPATIBLE_M8B) ||
	    meson_vpu_is_compatible(priv, VPU_COMPATIBLE_M8M2))
		return 0;

	return MESON_CANVAS_ENDIAN_SWAP64;
}

void meson_crtc_irq(struct meson_drm *priv)'''

s2 = s.replace('void meson_crtc_irq(struct meson_drm *priv)', helper, 1)
if s2 == s:
    print('FAIL: 找不到 meson_crtc_irq 定义')
    sys.exit(1)

n = s2.count('MESON_CANVAS_ENDIAN_SWAP64);')
s3 = s2.replace('MESON_CANVAS_ENDIAN_SWAP64);', 'meson_vd1_canvas_endian(priv));')
open(p, 'w').write(s3)
print('替换 %d 处 canvas endian' % n)
print('剩余 SWAP64 出现次数:', s3.count('MESON_CANVAS_ENDIAN_SWAP64'))
