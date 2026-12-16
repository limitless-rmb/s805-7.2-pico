#!/bin/sh
cd /root/k72 || exit 1
cp -a amports-s805/compat/vw_v4l2.c /root/k72/vw_v4l2.c.pre-rgb 2>/dev/null
python3 /root/k72/patches-armbian/patch_vw_rgb.py || exit 1
echo "=== diff ==="
diff -u /root/k72/vw_v4l2.c.pre-rgb amports-s805/compat/vw_v4l2.c | head -160
