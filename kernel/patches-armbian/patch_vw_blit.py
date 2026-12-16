#!/usr/bin/env python3
# patch_vw_blit.py —— 驱动 GE2D 用 GE2D_BLIT_NOALPHA (bitblt_noalpha) 代替 stretchblt_noalpha
# 实测 blit 13.2ms vs stretch 18.2ms (1080p, 1:1)。保留 v4l2_stretch 参数可切回。
import sys, time, shutil
P = sys.argv[1] if len(sys.argv) > 1 else "/root/k72/amports-s805/compat/vw_v4l2.c"
s = open(P).read(); n = 0
def rep(old, new):
    global s, n
    if old not in s:
        print("MISS:", old[:80].replace("\n","\\n")); sys.exit(1)
    s = s.replace(old, new, 1); n += 1

rep("""static int vw_rate = 96000 / 24;""",
"""static int vw_rate = 96000 / 24;
/* 1 = usa stretchblt (escalador) ; 0 = bitblt_noalpha (mais rapido em 1:1) */
static int vw_stretch;
module_param_named(v4l2_stretch, vw_stretch, int, 0644);""")

rep("""	stretchblt_noalpha(c->ge2d, 0, 0, w, h, 0, 0, w, h);""",
"""	if (vw_stretch)
		stretchblt_noalpha(c->ge2d, 0, 0, w, h, 0, 0, w, h);
	else
		bitblt_noalpha(c->ge2d, 0, 0, w, h, 0, 0);""")

bak = P + ".bak-blit-" + time.strftime("%Y%m%d-%H%M%S")
shutil.copy2(P, bak)
open(P, "w").write(s)
print("OK edits=%d bak=%s" % (n, bak))
