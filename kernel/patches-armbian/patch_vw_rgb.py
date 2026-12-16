#!/usr/bin/env python3
# patch_vw_rgb.py —— 给 amports-s805 compat/vw_v4l2.c 加 BGR24 捕获格式
# 目的：驱动里那一次 GE2D (tiled NV21 -> NV12) 直接改成 tiled NV21 -> BGR888，
#       用户态 gplay 就不用再做第二次 GE2D (NV12 -> BGR888)，省掉一半 GE2D 时间。
# 运行：python3 patch_vw_rgb.py [/root/k72/amports-s805/compat/vw_v4l2.c]
import sys, os, time, shutil

P = sys.argv[1] if len(sys.argv) > 1 else "/root/k72/amports-s805/compat/vw_v4l2.c"
s = open(P, "r", encoding="utf-8").read()
n_edit = 0

def rep(old, new, cnt=1):
    global s, n_edit
    if old not in s:
        print("MISS:", old.replace("\n", "\\n")[:90])
        sys.exit(1)
    s = s.replace(old, new, cnt)
    n_edit += 1

# 1) 统计参数：新增 sum/count，max 改成可写（方便复位）
rep("""static unsigned long vw_quadros, vw_ge2d_us_max;
module_param_named(v4l2_quadros, vw_quadros, ulong, 0444);
module_param_named(v4l2_ge2d_us_max, vw_ge2d_us_max, ulong, 0444);""",
"""static unsigned long vw_quadros, vw_ge2d_us_max, vw_ge2d_us_sum, vw_ge2d_n;
module_param_named(v4l2_quadros, vw_quadros, ulong, 0444);
module_param_named(v4l2_ge2d_us_max, vw_ge2d_us_max, ulong, 0644);
module_param_named(v4l2_ge2d_us_sum, vw_ge2d_us_sum, ulong, 0444);
module_param_named(v4l2_ge2d_n, vw_ge2d_n, ulong, 0444);""")

# 2) 捕获格式表加 BGR24
rep("""	{ V4L2_PIX_FMT_NV21, GE2D_FORMAT_M24_NV21 | GE2D_LITTLE_ENDIAN },
};""",
"""	{ V4L2_PIX_FMT_NV21, GE2D_FORMAT_M24_NV21 | GE2D_LITTLE_ENDIAN },
	{ V4L2_PIX_FMT_BGR24, GE2D_FORMAT_S24_BGR },
};""")

# 3) ctx 里加 bprgb
rep("""	u32 w, h, bpl;
	const struct vw_fmt *cap;""",
"""	u32 w, h, bpl, bprgb;
	const struct vw_fmt *cap;""")

# 4) 辅助：是否 RGB 输出 / 图幅 / stride
rep("""/* ---------- saida: vfm -> GE2D -> CAPTURE ---------- */""",
"""/* ---------- saida: vfm -> GE2D -> CAPTURE ---------- */
/* CAPTURE=BGR24: o GE2D converte direto NV21(tiled)->BGR888 (uma passada so) */
static inline bool vw_eh_rgb(const struct vw_ctx *c)
{
	return c->cap && c->cap->fourcc == V4L2_PIX_FMT_BGR24;
}

static inline u32 vw_tam(const struct vw_ctx *c)
{
	return vw_eh_rgb(c) ? c->bprgb * c->h : c->bpl * c->h * 3 / 2;
}

static inline u32 vw_stride(const struct vw_ctx *c)
{
	return vw_eh_rgb(c) ? c->bprgb : c->bpl;
}
""")

# 5) vw_ge2d: 支持单平面 RGB 目的
rep("""	u32 w = min(vf->width, c->w), h = min(vf->height, c->h);
	ktime_t t0 = ktime_get();
	unsigned long us;

	canvas_read(yi, &csy);
	canvas_read(ui, &csu);
	canvas_config(c->cy, dst, c->bpl, c->h, CANVAS_ADDR_NOWRAP, CANVAS_BLKMODE_LINEAR);
	canvas_config(c->cuv, dst + c->bpl * c->h, c->bpl, c->h / 2,
		      CANVAS_ADDR_NOWRAP, CANVAS_BLKMODE_LINEAR);
	canvas_read(c->cy, &cdy);""",
"""	u32 w = min(vf->width, c->w), h = min(vf->height, c->h);
	bool rgb = vw_eh_rgb(c);
	ktime_t t0 = ktime_get();
	unsigned long us;

	canvas_read(yi, &csy);
	canvas_read(ui, &csu);
	canvas_config(c->cy, dst, vw_stride(c), c->h, CANVAS_ADDR_NOWRAP, CANVAS_BLKMODE_LINEAR);
	if (!rgb)
		canvas_config(c->cuv, dst + c->bpl * c->h, c->bpl, c->h / 2,
			      CANVAS_ADDR_NOWRAP, CANVAS_BLKMODE_LINEAR);
	canvas_read(c->cy, &cdy);""")

rep("""	g.dst_para.canvas_index = c->cy | (c->cuv << 8);""",
"""	g.dst_para.canvas_index = rgb ? c->cy : (c->cy | (c->cuv << 8));""")

rep("""	us = ktime_us_delta(ktime_get(), t0);
	if (us > vw_ge2d_us_max)
		vw_ge2d_us_max = us;
	return 0;""",
"""	us = ktime_us_delta(ktime_get(), t0);
	if (us > vw_ge2d_us_max)
		vw_ge2d_us_max = us;
	vw_ge2d_us_sum += us;
	vw_ge2d_n++;
	return 0;""")

# 6) payload / queue_setup / preenche
rep("""			vb2_set_plane_payload(&dst->vb2_buf, 0, c->bpl * c->h * 3 / 2);""",
"""			vb2_set_plane_payload(&dst->vb2_buf, 0, vw_tam(c));""")

rep("""	unsigned int t = V4L2_TYPE_IS_OUTPUT(q->type) ? VW_OUT_TAM : c->bpl * c->h * 3 / 2;""",
"""	unsigned int t = V4L2_TYPE_IS_OUTPUT(q->type) ? VW_OUT_TAM : vw_tam(c);""")

rep("""		p->pixelformat = c->cap->fourcc;
		p->bytesperline = c->bpl;
		p->sizeimage = c->bpl * c->h * 3 / 2;""",
"""		p->pixelformat = c->cap->fourcc;
		p->bytesperline = vw_stride(c);
		p->sizeimage = vw_tam(c);""")

# 7) tamanho: 算 bprgb
rep("""	c->bpl = ALIGN(c->w, 32);
}""",
"""	c->bpl = ALIGN(c->w, 32);
	c->bprgb = ALIGN(c->w * 3, 64);
}""")

# 备份 + 写回
bak = P + ".bak-rgb-" + time.strftime("%Y%m%d-%H%M%S")
shutil.copy2(P, bak)
open(P, "w", encoding="utf-8").write(s)
print("OK edits=%d bak=%s size=%d" % (n_edit, bak, len(s)))
