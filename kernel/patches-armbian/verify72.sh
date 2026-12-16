#!/bin/sh
# 在目标机跑：7.2 固件验收自检
echo "===== 1. 内核 ====="
uname -a
echo "===== 2. DRM / HDMI ====="
ls /sys/class/drm/ 2>/dev/null
for c in /sys/class/drm/card*-HDMI-A-*; do
  [ -e "$c/status" ] || continue
  echo "$c: status=$(cat $c/status) enabled=$(cat $c/enabled 2>/dev/null) edid=$(wc -c < $c/edid 2>/dev/null)B"
done
echo "--- dmesg 里的相关行 ---"
dmesg | grep -iE "meson_drm|meson-drm|hdmi|transwitch|txc|vpu" | tail -30
echo "===== 3. 时钟 ====="
for f in /sys/kernel/debug/clk/hdmi_tx_pixel/clk_rate /sys/kernel/debug/clk/vpu/clk_rate; do
  [ -e "$f" ] && echo "$f = $(cat $f)"
done
echo "===== 4. 声音 ====="
cat /proc/asound/cards 2>/dev/null
aplay -l 2>/dev/null
echo "--- codec / card 绑定 ---"
dmesg | grep -iE "sound|aiu|hdmi-codec|codec_glue" | tail -20
echo "===== 5. 网口 ====="
ip -o link show eth0 2>/dev/null
ethtool eth0 2>/dev/null | grep -E "Speed|Duplex|Link detected"
dmesg | grep -iE "stmmac|dwmac|rgmii|phy" | tail -15
echo "===== 6. USB ====="
lsusb 2>/dev/null
ls /sys/bus/usb/devices/ 2>/dev/null
dmesg | grep -iE "dwc2|dwc3|usb" | tail -20
echo "===== 7. 温度 ====="
cat /sys/class/thermal/thermal_zone0/temp 2>/dev/null
echo "===== END ====="
