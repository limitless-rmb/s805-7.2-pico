#!/bin/sh
# 编 amvdecw.ko（含 BGR24 补丁），输出 /root/k72/rgb.log
set -e
cd /root/k72/amports-s805
cp -a build/amvdecw.ko /root/k72/amvdecw.ko.pre-rgb 2>/dev/null || true
export ARCH=arm
export CROSS_COMPILE=arm-linux-gnueabihf-
echo "===== START $(date) =====" > /root/k72/rgb.log
make KDIR=/root/k72/linux-7.2.7 -j4 modules >> /root/k72/rgb.log 2>&1
rc=$?
echo "===== RC=$rc $(date) =====" >> /root/k72/rgb.log
ls -l build/amvdecw.ko >> /root/k72/rgb.log 2>&1
md5sum build/amvdecw.ko >> /root/k72/rgb.log 2>&1
