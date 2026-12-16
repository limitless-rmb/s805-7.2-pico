#!/bin/sh
cd /root/k72 || exit 1
cp -a amports-s805/compat/vw_v4l2.c /root/k72/vw_v4l2.c.pre-blit 2>/dev/null
python3 /root/k72/patches-armbian/patch_vw_blit.py || exit 1
diff -u /root/k72/vw_v4l2.c.pre-blit amports-s805/compat/vw_v4l2.c
