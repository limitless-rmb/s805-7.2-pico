#!/usr/bin/env python3
# 在 VD1 IRQ 路径上加：打印 vd1_addr0/addr1 处的实际内存字节
import shutil, time, sys
p = '/root/k72/linux-7.2.7/drivers/gpu/drm/meson/meson_crtc.c'
s = open(p).read()
if 'PICO72DBG-MEM' in s:
    print('已插桩'); sys.exit(0)
shutil.copy(p, p + '.bak-mem-' + time.strftime('%Y%m%d-%H%M%S'))
anchor = '''			priv->viu.vd1_if0_gen_reg2);
'''
add = '''			priv->viu.vd1_if0_gen_reg2);
		{
			const u8 *m0 = (const u8 *)phys_to_virt(priv->viu.vd1_addr0);
			const u8 *m1 = (const u8 *)phys_to_virt(priv->viu.vd1_addr1);
			pr_info("PICO72DBG-MEM Y=%*ph\\n", 16, m0);
			pr_info("PICO72DBG-MEM UV=%*ph\\n", 16, m1);
			pr_info("PICO72DBG-MEM Ymid=%*ph\\n", 16, m0 + priv->viu.vd1_stride0 * 540);
		}
'''
if anchor not in s:
    print('FAIL anchor'); sys.exit(1)
s = s.replace(anchor, add, 1)
open(p, 'w').write(s)
print('MEM 打印已加')
