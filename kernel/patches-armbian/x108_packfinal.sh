#!/bin/sh
cat > /root/k72/pack72_final.sh <<'EOF'
#!/bin/sh
set -u
K=/root/k72/linux-7.2.7
SRC=/root/k72/fw-src
REPO=/root/k72/amports-s805-main
OUT=/root/k72/fw72h
TAG=${1:-v0.1h}
export ARCH=arm CROSS_COMPILE=arm-linux-gnueabihf-
VER=$(make -s -C $K kernelrelease)
echo "VER=$VER TAG=$TAG"
rm -rf $OUT
mkdir -p $OUT/boot/dtb $OUT/lib/modules $OUT/tools
MK=/root/k72/mods_$VER
rm -rf $MK; mkdir -p $MK/kernel $MK/extra

mkimage -A arm -O linux -T kernel -C none -a 0x00208000 -e 0x00208000 \
        -n "PicoLinux-$VER" -d $K/arch/arm/boot/zImage $OUT/boot/uImage72 >/dev/null && echo "uImage OK"
cp -f $K/arch/arm/boot/dts/amlogic/meson8b-onecloud.dtb $OUT/boot/dtb/
cp -f $REPO/compat/amvdecw-s805.dtbo $OUT/boot/dtb/ 2>/dev/null && echo "dtbo OK"
mkimage -A arm -O linux -T script -C none -n "pico72 boot" -d $SRC/boot72.cmd $OUT/boot/boot72.scr >/dev/null && echo "boot.scr OK"

n=0
for ko in $(find $K -name '*.ko' | sort); do
  rel=${ko#$K/}
  dir=$(dirname $rel)
  mkdir -p $MK/kernel/$dir
  cp -f $ko $MK/kernel/$dir/
  n=$((n+1))
done
if [ -f $REPO/build/amvdecw.ko ]; then
  cp -f $REPO/build/amvdecw.ko $MK/extra/
  echo "amvdecw.ko included (vdec/venc vendor)"
fi
echo "collected .ko: $n"
find $MK -name '*.ko' -exec arm-linux-gnueabihf-strip --strip-debug {} + 2>/dev/null
cp -f $SRC/modules.* $MK/ 2>/dev/null || true
tar czf $OUT/lib/modules/$VER.tar.gz -C $MK kernel extra
echo "modules tar: $(stat -c %s $OUT/lib/modules/$VER.tar.gz) bytes"

# helpers
cat > $OUT/install.sh <<'INS'
#!/bin/sh
# install 7.2.7-pico72 firmware for OneCloud (S805)
set -e
V=$(cat "$(dirname "$0")/VERSION" 2>/dev/null || echo 7.2.7-pico72)
B=$(dirname "$0")
TS=$(date +%Y%m%d-%H%M%S)
mkdir -p /root/pico-fw-backup-$TS
cp -a /boot/boot.scr /boot/uImage72 /boot/dtb72 /root/pico-fw-backup-$TS/ 2>/dev/null || true
cp -f $B/boot/uImage72 /boot/uImage72
mkdir -p /boot/dtb72
cp -f $B/boot/dtb/meson8b-onecloud.dtb /boot/dtb72/
[ -f $B/boot/dtb/amvdecw-s805.dtbo ] && cp -f $B/boot/dtb/amvdecw-s805.dtbo /boot/dtb72/
cp -f $B/boot/boot72.scr /boot/boot.scr
chmod 755 /boot/boot.scr
tar xzf $B/lib/modules/$V.tar.gz -C /
depmod $V 2>/dev/null || true
cat > /etc/modules-load.d/amvdecw.conf <<'CONF'
amvdecw
CONF
cat > /etc/systemd/system/amvdecw-load.service <<'UNIT'
[Unit]
Description=Load vendor amports decoder (S805)
After=multi-user.target
[Service]
Type=oneshot
RemainAfterExit=yes
ExecStartPre=-/sbin/modprobe -r amvdecw
ExecStart=/sbin/modprobe amvdecw
[Install]
WantedBy=multi-user.target
UNIT
systemctl daemon-reload
systemctl enable amvdecw-load.service
sync
echo "backup: /root/pico-fw-backup-$TS"
echo "installed. reboot to boot $V"
INS
cat > $OUT/uninstall.sh <<'UNS'
#!/bin/sh
# roll back to the Armbian 6.12 boot script
set -e
B=$(dirname "$0")
if [ -f $B/boot/boot.scr.612 ]; then cp -f $B/boot/boot.scr.612 /boot/boot.scr; fi
if [ -f /boot/boot.scr.612 ]; then cp -f /boot/boot.scr.612 /boot/boot.scr; fi
sync
echo "rolled back boot.scr (reboot to return to 6.12)"
UNS
chmod +x $OUT/install.sh $OUT/uninstall.sh
echo "$VER" > $OUT/VERSION
cp -f $SRC/tone48k.wav $OUT/tools/ 2>/dev/null || true
cp -f /mnt/never 2>/dev/null || true
( cd $OUT && find . -type f | sort | while read f; do sha256sum "$f"; done > CHECKSUM.txt )
tar czf /root/k72/s805-7.2-pico-$TAG.tar.gz -C $OUT .
ls -l /root/k72/s805-7.2-pico-$TAG.tar.gz
EOF
chmod +x /root/k72/pack72_final.sh
echo ok
