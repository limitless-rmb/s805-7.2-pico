#!/bin/sh
# 在 108 上打固件包（含硬解模块，若已编出）
set -u
K=/root/k72/linux-7.2.7
SRC=/root/k72/fw-src
OUT=/root/k72/fw72
AMP=/root/k72/amports-s805-main
TAG=${1:-v0.1}
export ARCH=arm CROSS_COMPILE=arm-linux-gnueabihf-
VER=$(make -s -C $K kernelrelease)
echo "VER=$VER TAG=$TAG"
rm -rf $OUT
mkdir -p $OUT/boot/dtb $OUT/lib/modules $OUT/extra $OUT/tools

mkimage -A arm -O linux -T kernel -C none -a 0x00208000 -e 0x00208000 \
        -n "PicoLinux-$VER" -d $K/arch/arm/boot/zImage $OUT/boot/uImage72 >/dev/null && echo "uImage OK"
cp -f $K/arch/arm/boot/dts/amlogic/meson8b-onecloud.dtb $OUT/boot/dtb/
mkimage -A arm -O linux -T script -C none -n "pico72 boot" \
        -d $SRC/boot72.cmd $OUT/boot/boot72.scr >/dev/null && echo "boot.scr OK"

make -s -C $K modules_install INSTALL_MOD_PATH=$OUT/_root >/dev/null 2>&1 && echo "modules_install OK"
if [ -d "$OUT/_root/lib/modules/$VER" ]; then
  # 去掉调试符号（即使 CONFIG_DEBUG_INFO 没关也能把包压小）
  find $OUT/_root/lib/modules/$VER -name '*.ko' -exec arm-linux-gnueabihf-strip --strip-debug {} + 2>/dev/null

  # 硬解模块塞进 extra/
  if [ -f $AMP/build/amvdecw.ko ]; then
    cp -f $AMP/build/amvdecw.ko $OUT/_root/lib/modules/$VER/extra/ 2>/dev/null || mkdir -p $OUT/_root/lib/modules/$VER/extra && cp -f $AMP/build/amvdecw.ko $OUT/_root/lib/modules/$VER/extra/
    echo "amvdecw.ko 已加入"
  fi
  if [ -f $AMP/build/compat/amvdecw-s805.dtbo ]; then
    cp -f $AMP/build/compat/amvdecw-s805.dtbo $OUT/boot/dtb/
  fi
  tar czf $OUT/lib/modules/$VER.tar.gz -C $OUT/_root lib/modules/$VER
  echo "modules tar: $(stat -c %s $OUT/lib/modules/$VER.tar.gz) bytes"
else
  echo "!!! modules_install 没产出"
fi
rm -rf $OUT/_root

[ -x $AMP/build/amtest ] && cp -f $AMP/build/amtest $OUT/tools/ 2>/dev/null
cp -f $SRC/install.sh $SRC/uninstall.sh $OUT/ 2>/dev/null
cp -f $SRC/amvdec-load.sh $OUT/ 2>/dev/null
chmod +x $OUT/install.sh $OUT/uninstall.sh $OUT/amvdec-load.sh 2>/dev/null
( cd $OUT && find . -type f | sort | while read f; do sha256sum "$f"; done > CHECKSUM.txt )
tar czf /root/k72/s805-7.2-pico-$TAG.tar.gz -C $OUT .
ls -l /root/k72/s805-7.2-pico-$TAG.tar.gz
echo "--- 清单 ---"; tar tzf /root/k72/s805-7.2-pico-$TAG.tar.gz | head -20
