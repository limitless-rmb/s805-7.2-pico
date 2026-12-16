#!/bin/sh
# PicoLinux 7.2 安装脚本（在目标机 root 下运行：sh install.sh）
set -e
D=$(cd "$(dirname "$0")" && pwd)
TS=$(date +%Y%m%d-%H%M%S)
BK=/root/pico-fw-backup-$TS

echo "== 备份到 $BK =="
mkdir -p "$BK"
[ -f /boot/boot.scr ] && cp -a /boot/boot.scr "$BK"/ || true
[ -f /boot/boot.cmd ] && cp -a /boot/boot.cmd "$BK"/ || true
[ -f /boot/uImage ] && cp -a /boot/uImage "$BK"/ || true
[ -d /boot/dtb ] && cp -a /boot/dtb "$BK"/ || true

echo "== 安装内核 =="
cp -f "$D/boot/uImage72" /boot/uImage72
mkdir -p /boot/dtb72
cp -f "$D/boot/dtb/meson8b-onecloud.dtb" /boot/dtb72/meson8b-onecloud.dtb

echo "== 安装模块 =="
VER=$(ls "$D"/lib/modules/*.tar.gz | head -1 | sed 's#.*/##; s#\.tar\.gz$##')
tar xzf "$D"/lib/modules/${VER}.tar.gz -C /
depmod "$VER" || depmod -a

echo "== 安装引导脚本 =="
cp -f "$D/boot/boot72.scr" /boot/boot.scr

echo
echo "已安装 $VER，备份在 $BK"
echo "重启生效：reboot"
echo "回滚：sh \"$D/uninstall.sh\" && reboot   （或 cp $BK/boot.scr /boot/boot.scr）"
