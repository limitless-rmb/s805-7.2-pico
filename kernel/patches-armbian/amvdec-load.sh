#!/bin/sh
# 加载硬解模块并自检（在目标机上跑到）
set -u
VER=$(uname -r)
KO=/lib/modules/$VER/extra/amvdecw.ko
[ -f "$KO" ] || { echo "找不到 $KO"; exit 1; }
lsmod | grep -q amvdecw && { echo "已在运行"; exit 0; }
insmod "$KO" mb_vdec=42 mb_stream=8 || { echo "insmod 失败"; dmesg | tail -20; exit 2; }
sleep 1
echo "=== lsmod ==="; lsmod | head -5
echo "=== 设备节点 ==="; ls -l /dev/amstream* /dev/video* /dev/ge2d 2>/dev/null
echo "=== dmesg ==="; dmesg | tail -20
