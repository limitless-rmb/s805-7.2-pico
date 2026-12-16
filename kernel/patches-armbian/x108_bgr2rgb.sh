#!/bin/sh
set -e
cd /root/k72/amports-s805
cp -a compat/vw_v4l2.c compat/vw_v4l2.c.bak-bgr2rgb-$(date +%Y%m%d-%H%M%S)
sed -i 's/{ V4L2_PIX_FMT_BGR24, GE2D_FORMAT_S24_BGR },/{ V4L2_PIX_FMT_BGR24, GE2D_FORMAT_S24_RGB },/' compat/vw_v4l2.c
grep -n "V4L2_PIX_FMT_BGR24" compat/vw_v4l2.c | head -3
cp -a build/amvdecw.ko /root/k72/amvdecw.ko.pre-bgr2rgb
export ARCH=arm
export CROSS_COMPILE=arm-linux-gnueabihf-
echo "== START $(date)" > /root/k72/bgr2rgb.log
make KDIR=/root/k72/linux-7.2.7 -j4 modules >> /root/k72/bgr2rgb.log 2>&1
echo "== RC=$? $(date)" >> /root/k72/bgr2rgb.log
ls -l build/amvdecw.ko >> /root/k72/bgr2rgb.log
md5sum build/amvdecw.ko >> /root/k72/bgr2rgb.log
