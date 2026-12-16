#!/bin/sh
cd /root/k72 || exit 1
python3 patches-armbian/patch_uvdbg.py
grep -c "PICO72DBG-UV" linux-7.2.7/drivers/gpu/drm/meson/meson_overlay.c
cd linux-7.2.7
rm -f drivers/gpu/drm/meson/meson_overlay.o vmlinux arch/arm/boot/zImage
nohup sh -c 'make ARCH=arm CROSS_COMPILE=arm-linux-gnueabihf- -j4 zImage > /root/k72/uvdbg_build.log 2>&1; echo BUILD-RC=$? >> /root/k72/uvdbg_build.log' >/dev/null 2>&1 &
echo "build started"
