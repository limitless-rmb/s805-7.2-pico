#!/bin/sh
cd /root/k72/linux-7.2.7 || exit 1
export ARCH=arm CROSS_COMPILE=arm-linux-gnueabihf- PATH=/usr/local/bin:/usr/bin:/bin
python3 /root/k72/patches-armbian/patch_canvas_lut.py
grep -n "PICO72DBG-ALLOC96\|PICO72DBG-LUTRD" drivers/soc/amlogic/meson-canvas.c
rm -f drivers/soc/amlogic/meson-canvas.o drivers/soc/amlogic/built-in.a vmlinux arch/arm/boot/zImage
make -j4 zImage > /root/k72/rebuild_lut.log 2>&1
echo "BUILD-RC=$?" >> /root/k72/rebuild_lut.log
mkimage -A arm -O linux -T kernel -C none -a 0x00208000 -e 0x00208000 -n pico72-lut -d arch/arm/boot/zImage /root/k72/uImage72-lut >> /root/k72/rebuild_lut.log 2>&1
md5sum /root/k72/uImage72-lut arch/arm/boot/zImage >> /root/k72/rebuild_lut.log 2>&1
echo LUT-BUILD-DONE >> /root/k72/rebuild_lut.log
