#!/bin/sh
# 快速打包：直接收集当前已编出的 .ko（不等全量重编），strip 去调试段
set -u
K=/root/k72/linux-7.2.7
SRC=/root/k72/fw-src
OUT=/root/k72/fw72f
TAG=${1:-v0.1t}
export ARCH=arm CROSS_COMPILE=arm-linux-gnueabihf-
VER=$(make -s -C $K kernelrelease)
echo "VER=$VER TAG=$TAG"
rm -rf $OUT
mkdir -p $OUT/boot/dtb $OUT/lib/modules $OUT/tools
MK=/root/k72/mods_$VER
rm -rf $MK; mkdir -p $MK/kernel

mkimage -A arm -O linux -T kernel -C none -a 0x00208000 -e 0x00208000 \
        -n "PicoLinux-$VER" -d $K/arch/arm/boot/zImage $OUT/boot/uImage72 >/dev/null && echo "uImage OK"
cp -f $K/arch/arm/boot/dts/amlogic/meson8b-onecloud.dtb $OUT/boot/dtb/
mkimage -A arm -O linux -T script -C none -n "pico72 boot" -d $SRC/boot72.cmd $OUT/boot/boot72.scr >/dev/null && echo "boot.scr OK"

n=0
for ko in $(find $K -name '*.ko' | sort); do
  rel=${ko#$K/}
  dir=$(dirname $rel)
  mkdir -p $MK/kernel/$dir
  cp -f $ko $MK/kernel/$dir/
  n=$((n+1))
done
echo "收集 .ko: $n"
arm-linux-gnueabihf-strip --strip-debug $MK/kernel/*/*.ko $MK/kernel/*/*/*.ko $MK/kernel/*/*/*/*.ko 2>/dev/null
find $MK -name '*.ko' -exec arm-linux-gnueabihf-strip --strip-debug {} + 2>/dev/null
cp -f $SRC/modules.* $MK/ 2>/dev/null
tar czf $OUT/lib/modules/$VER.tar.gz -C $MK kernel
echo "模块包: $(stat -c %s $OUT/lib/modules/$VER.tar.gz) bytes"

cp -f $SRC/install.sh $SRC/uninstall.sh $SRC/amvdec-load.sh $SRC/verify72.sh $SRC/README.md $OUT/ 2>/dev/null
cp -f $SRC/tone48k.wav $OUT/tools/ 2>/dev/null
[ -x /root/k72/amports-s805-main/build/amtest ] && cp -f /root/k72/amports-s805-main/build/amtest $OUT/tools/
chmod +x $OUT/install.sh $OUT/uninstall.sh $OUT/amvdec-load.sh 2>/dev/null
( cd $OUT && find . -type f | sort | while read f; do sha256sum "$f"; done > CHECKSUM.txt )
tar czf /root/k72/s805-7.2-pico-$TAG.tar.gz -C $OUT .
ls -l /root/k72/s805-7.2-pico-$TAG.tar.gz
