#!/bin/sh
# fselftest.sh - s805-7.2-pico v1.0 验收自检（只读探针）
# 用法: fselftest.sh [--tone]   (--tone 会往 HDMI 播 2 秒 440Hz 测试音)
TONE=0
[ "$1" = "--tone" ] && TONE=1
PASS=0; WARN=0
ok()   { echo "  [PASS] $1"; PASS=$((PASS+1)); }
warn() { echo "  [WARN] $1"; WARN=$((WARN+1)); }

echo "==== s805-7.2-pico v1.0 自检 $(date) ===="
echo "kernel: $(uname -r)   uptime: $(uptime | sed 's/.*up //;s/,.*//')"
[ "$(uname -r)" = "7.2.7-pico72" ] && ok "内核 7.2.7-pico72" || warn "内核不是 7.2.7-pico72（当前 $(uname -r)）"

# ---------- F1 HDMI 视频 ----------
echo "-- F1 HDMI 视频 --"
HDMI=$(ls -d /sys/class/drm/card*-HDMI-A-1 2>/dev/null | head -1)
if [ -n "$HDMI" ]; then
    ST=$(cat "$HDMI/status" 2>/dev/null)
    if [ "$ST" = "connected" ]; then
        ED=$(wc -c < "$HDMI/edid" 2>/dev/null || echo 0)
        [ "$ED" -gt 0 ] && ok "HDMI connected, EDID ${ED} 字节" || warn "HDMI connected 但 EDID 读不到"
    else
        warn "HDMI status=$ST（没接显示器/电视）"
    fi
else
    warn "找不到 HDMI 连接器 (card*-HDMI-A-1)"
fi
[ -e /dev/dri/card1 ] || [ -e /dev/dri/card0 ] && ok "DRM 设备 /dev/dri/cardN 存在" || warn "无 /dev/dri/cardN"

# ---------- F2 HDMI 音频 ----------
echo "-- F2 HDMI 音频 --"
if grep -q "OneCloud" /proc/asound/cards 2>/dev/null; then
    ok "声卡 OneCloud (gx-sound-card) 已注册"
    CARD=$(grep -A0 "OneCloud" /proc/asound/cards | sed -n 's/^ *\([0-9]\+\) .*/\1/p' | head -1)
else
    warn "/proc/asound/cards 里没有 OneCloud 声卡"
    CARD=0
fi
aplay -l 2>/dev/null | grep -q "^card" && ok "aplay 有播放设备" || warn "aplay -l 无设备"
if [ "$TONE" = "1" ] && [ -n "$CARD" ]; then
    python3 - "$CARD" <<'PY'
import sys, wave, struct, math, os
card = sys.argv[1]
p = "/tmp/_fst_tone.wav"
w = wave.open(p, "w"); w.setnchannels(2); w.setsampwidth(2); w.setframerate(48000)
fr = b"".join(struct.pack("<hh", int(12000*math.sin(2*math.pi*440*i/48000)),
                                int(12000*math.sin(2*math.pi*440*i/48000))) for i in range(48000*2))
w.writeframes(fr); w.close()
os.system("aplay -q -D plughw:%s,0 %s 2>/dev/null" % (card, p))
PY
    echo "  (已播 2 秒 440Hz — 应该能听到 '嘟——')"
fi
dmesg | grep -c "Creating IEC958 channel status failed" >/dev/null 2>&1 && \
  echo "  IEC958 报错计数: $(dmesg | grep -c 'Creating IEC958 channel status failed')（0 为佳）"

# ---------- F3 硬解 ----------
echo "-- F3 硬解 --"
[ -e /dev/video0 ] && ok "/dev/video0 存在（amv4l2w M2M）" || warn "无 /dev/video0"
[ -e /dev/video10 ] && ok "/dev/video10 存在（amlvideo）" || warn "无 /dev/video10（原厂通路）"
lsmod 2>/dev/null | grep -q amvdecw && ok "amvdecw 模块已加载" || warn "amvdecw 未加载"
lsmod 2>/dev/null | grep amvdecw | sed -n 's/^amvdecw *\([0-9]*\).*/  amvdecw 内存 \1 字节/p'
N=$(ls /lib/firmware/meson/vdec/*.bin 2>/dev/null | wc -l)
[ "$N" -ge 8 ] && ok "vdec 固件 $N 个" || warn "vdec 固件只有 $N 个"
[ -e /dev/ge2d ] && ok "/dev/ge2d 存在" || warn "无 /dev/ge2d"
for t in /usr/local/bin/gplay /usr/local/bin/zcg2 /usr/local/bin/amvtest; do
    if [ -x "$t" ]; then ok "$t 已安装"
    elif [ -x "/root/$(basename $t)" ]; then ok "$(basename $t) 在 /root 下（手装环境）"
    else warn "$t 缺失"; fi
done
dmesg | grep -ciE "amvdecw.*(fail|error)" | sed 's/^/  amvdecw 报错行数: /'

# ---------- F4 千兆网口 ----------
echo "-- F4 千兆网口 --"
SP=$(cat /sys/class/net/eth0/speed 2>/dev/null)
DP=$(cat /sys/class/net/eth0/duplex 2>/dev/null)
[ "$SP" = "1000" ] && ok "eth0 = ${SP}Mb/s / $DP" || warn "eth0 = ${SP:-?}Mb/s / ${DP:-?}（要 1000 请换 8 芯 Cat5e 网线）"
MAC=$(cat /sys/class/net/eth0/address 2>/dev/null)
AT=$(cat /sys/class/net/eth0/addr_assign_type 2>/dev/null)
echo "  eth0 MAC=$MAC assign_type=$AT (0=来自 DTB)"
ip -4 addr show eth0 2>/dev/null | grep -o "inet [0-9.]*" | sed 's/^/  /'
RXE=$(cat /sys/class/net/eth0/statistics/rx_errors 2>/dev/null)
TXE=$(cat /sys/class/net/eth0/statistics/tx_errors 2>/dev/null)
[ "${RXE:-1}" = "0" ] && [ "${TXE:-1}" = "0" ] && ok "eth0 rx/tx errors = 0" || warn "eth0 errors rx=$RXE tx=$TXE"
if [ "$SP" != "1000" ] && dmesg | grep -q "Downshift occurred"; then
    warn "dmesg 有 RTL8211F Downshift 告警（网线只有 2 对线？）"
fi

# ---------- F5 两个 USB 口 ----------
echo "-- F5 两个 USB 口 --"
if command -v lsusb >/dev/null 2>&1; then
    NDEV=$(lsusb 2>/dev/null | grep -vc "root hub")
    for bus in 01 02; do
        D=$(lsusb -t 2>/dev/null | grep -A1 "Bus $bus" | head -2 | tr '\n' ' ')
        echo "  Bus $bus: $D"
    done
    [ "$NDEV" -ge 2 ] && ok "USB 设备 $NDEV 个（不含 root hub）" || warn "USB 设备只有 $NDEV 个"
    lsusb 2>/dev/null | sed 's/^/    /'
else
    warn "没装 usbutils（apt-get install -y usbutils）"
fi

echo "==== 汇总: PASS=$PASS WARN=$WARN ===="
[ "$WARN" = "0" ] && echo "全部通过 ✅" || echo "有 $WARN 项需要看（WARN 可能是环境原因，如没接显示器/没插 U 盘）"
