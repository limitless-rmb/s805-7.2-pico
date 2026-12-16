#!/bin/bash
# 单路 HEVC 硬解 supervisor —— 零拷贝版 (wall2 --zc: CAPTURE dma-buf 直上主图层)
# 用法:  CAM_URL='rtsp://user:pass@<cam-ip>:554/onvif1' ./hwonly_sup_zc.sh
# 依赖:  /root/wall2 (wall2.c 编译), ffmpeg, /dev/video0 (amvdecw)
cd /root || exit 1
URL="${CAM_URL:?set CAM_URL=rtsp://user:pass@<cam-ip>:554/onvif1}"
FIFO=/tmp/hw_hevc.fifo
n=0
while :; do
  n=$((n+1))
  echo "[sup] $(date +%T) start #$n pid=$$ (zc)" >> /root/wall2_sup.log
  pkill -f "ffmpeg.*onvif1" 2>/dev/null
  sleep 0.2
  pkill -9 -f "ffmpeg.*onvif1" 2>/dev/null
  [ -p "$FIFO" ] || { rm -f "$FIFO"; mkfifo "$FIFO"; }
  ffmpeg -hide_banner -loglevel error -rtsp_transport udp -timeout 5000000 \
    -i "$URL" -an -c copy -f hevc - > "$FIFO" 2>>/root/w2_hwsrc.log &
  ff=$!
  /root/wall2 --hw - --hwsize 1920x1080 --hwcodec hevc --zc < "$FIFO" >> /root/wall2_hwonly.log 2>&1 &
  w=$!
  wait $w
  rc=$?
  echo "[sup] $(date +%T) wall2 exit rc=$rc (#$n)" >> /root/wall2_sup.log
  kill -9 $ff 2>/dev/null
  wait $ff 2>/dev/null
  sleep 2
done
