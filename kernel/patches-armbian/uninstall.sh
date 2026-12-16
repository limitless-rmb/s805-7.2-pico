#!/bin/sh
# 回滚到安装前的引导（用最近一次备份）
set -e
BK=$(ls -d /root/pico-fw-backup-* 2>/dev/null | tail -1)
[ -n "$BK" ] || { echo "找不到备份目录"; exit 1; }
echo "从 $BK 回滚"
if [ -f "$BK/boot.scr" ]; then
	cp -f "$BK/boot.scr" /boot/boot.scr
	echo "boot.scr 已还原"
fi
if [ -d "$BK/dtb" ]; then
	cp -a "$BK/dtb" /boot/
	echo "dtb/ 已还原"
fi
echo "回滚完成，reboot 生效"
