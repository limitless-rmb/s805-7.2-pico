#!/usr/bin/env python3
# Adiciona ioctls GE2D_CANVAS_ALLOC(0x46f0) / GE2D_CANVAS_FREE(0x46f1) no /dev/ge2d
# do amvdecw (amports-s805) para permitir canvas_config de canvas alocados pelo
# meson_canvas (endereco fisico do userspace).
import shutil, time, sys

BASE = '/root/k72/amports-s805'
ts = time.strftime('%Y%m%d-%H%M%S')

# ---------- 1) compat/vw_ge2d_teste.c : exporta alloc/free ----------
p = BASE + '/compat/vw_ge2d_teste.c'
s = open(p).read()
if 'vw_ge2d_canvas_alloc' in s:
    print('vw_ge2d_teste.c: ja patcheado')
else:
    shutil.copy(p, p + '.bak-' + ts)
    add = r'''

/* ---- API para o ioctl GE2D_CANVAS_ALLOC / GE2D_CANVAS_FREE do /dev/ge2d ---- */
int vw_ge2d_canvas_alloc(unsigned int addr, unsigned int w, unsigned int h,
			 unsigned int *index)
{
	u8 idx;
	int ret = vw_tcanvas_get();

	if (ret)
		return ret;
	if (meson_canvas_alloc(vw_tcanvas, &idx))
		return -EBUSY;
	canvas_config(idx, (unsigned long)addr, w, h,
		      CANVAS_ADDR_NOWRAP, CANVAS_BLKMODE_LINEAR);
	*index = idx;
	return 0;
}
EXPORT_SYMBOL(vw_ge2d_canvas_alloc);

int vw_ge2d_canvas_free(unsigned int index)
{
	if (vw_tcanvas_get())
		return -ENODEV;
	meson_canvas_free(vw_tcanvas, index & 0xff);
	return 0;
}
EXPORT_SYMBOL(vw_ge2d_canvas_free);
'''
    open(p, 'w').write(s + add)
    print('vw_ge2d_teste.c: patched (bak %s)' % ts)

# ---------- 2) ge2d_main.c : novos ioctls ----------
p = BASE + '/vendor/drivers/amlogic/display/ge2d/ge2d_main.c'
s = open(p).read()
if 'vw_ge2d_canvas_alloc' in s:
    print('ge2d_main.c: ja patcheado')
else:
    shutil.copy(p, p + '.bak-' + ts)

    # 2a) command_valid : aceita 0x46f0/0x46f1
    old = 'return (cmd <= GE2D_STRETCHBLIT_NOALPHA_NOBLOCK && cmd >= GE2D_ANTIFLICKER_ENABLE );'
    new = 'return (cmd <= GE2D_STRETCHBLIT_NOALPHA_NOBLOCK && cmd >= (GE2D_ANTIFLICKER_ENABLE - 8) );'
    assert old in s
    s = s.replace(old, new, 1)

    # 2b) prototipos + struct
    anchor = 'MODULE_AMLOG(AMLOG_DEFAULT_LEVEL, 0x00, LOG_LEVEL_DESC, LOG_MASK_DESC);'
    assert anchor in s
    decl = anchor + r'''

extern int vw_ge2d_canvas_alloc(unsigned int addr, unsigned int w, unsigned int h,
				unsigned int *index);
extern int vw_ge2d_canvas_free(unsigned int index);

struct ge2d_canvas_arg {
	unsigned int addr;
	unsigned int w;
	unsigned int h;
	unsigned int index;
};
#define GE2D_CANVAS_ALLOC	0x46f0
#define GE2D_CANVAS_FREE	0x46f1
'''
    s = s.replace(anchor, decl, 1)

    # 2c) primeiro switch (copy_from_user)
    old = '''		case  GE2D_SET_COEF:
		case  GE2D_ANTIFLICKER_ENABLE:
		break;'''
    new = '''		case  GE2D_SET_COEF:
		case  GE2D_ANTIFLICKER_ENABLE:
		case  GE2D_CANVAS_ALLOC:
		case  GE2D_CANVAS_FREE:
		break;'''
    assert old in s
    s = s.replace(old, new, 1)

    # 2d) segundo switch : casos novos antes do fechamento
    old = '''		stretchblt_noalpha_noblk(context ,
                       para.src1_rect.x, para.src1_rect.y, para.src1_rect.w, para.src1_rect.h,
                       para.dst_rect.x,  para.dst_rect.y,  para.dst_rect.w,  para.dst_rect.h);
		break;
	}
	return ret;'''
    new = '''		stretchblt_noalpha_noblk(context ,
                       para.src1_rect.x, para.src1_rect.y, para.src1_rect.w, para.src1_rect.h,
                       para.dst_rect.x,  para.dst_rect.y,  para.dst_rect.w,  para.dst_rect.h);
		break;
		case GE2D_CANVAS_ALLOC: {
			struct ge2d_canvas_arg ca;
			if (copy_from_user(&ca, argp, sizeof(ca))) {
				ret = -EFAULT;
				break;
			}
			ret = vw_ge2d_canvas_alloc(ca.addr, ca.w, ca.h, &ca.index);
			if (!ret && copy_to_user(argp, &ca, sizeof(ca)))
				ret = -EFAULT;
			break;
		}
		case GE2D_CANVAS_FREE: {
			unsigned int idx;
			if (copy_from_user(&idx, argp, sizeof(idx))) {
				ret = -EFAULT;
				break;
			}
			ret = vw_ge2d_canvas_free(idx);
			break;
		}
	}
	return ret;'''
    assert old in s, 'segundo switch nao encontrado'
    s = s.replace(old, new, 1)

    open(p, 'w').write(s)
    print('ge2d_main.c: patched (bak %s)' % ts)

print('PATCH-OK')
