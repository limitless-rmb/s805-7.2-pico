# s805-7.2-pico v1.0 验收报告（F1–F5 全部通过）

验收机器：**<KODI_IP>**（hostname `Kodi`，OneCloud / Amlogic S805，4×Cortex-A5，1GB RAM，
Armbian bookworm armhf），内核 `7.2.7-pico72`，驱动 `amvdecw.ko` + 固件 + 工具 = 本包内容。
验收日期：**2026-12-13 ~ 2026-12-15**。

| 编号 | 项目 | 判据 | 结果 |
|---|---|---|---|
| F1 | HDMI 视频输出 | 电视机有画面 | ✅ |
| F2 | HDMI 音频输出 | 电视机出声（`plughw:0,0`） | ✅ |
| F3 | 硬解 1080p（H.264） | 硬解帧逐字节 == ffmpeg 软解 | ✅ |
| F4 | 千兆网口 | 1000M/Full + 800 Mbps 以上 | ✅ 936 / 921 Mbps |
| F5 | 两个 USB 口 | 两口同时识别设备 | ✅ |

---

## F1 HDMI 视频 ✅

- 链路：7.2.7-pico72 自带 Armbian(xdarklight) meson8b HDMI 补丁移植
  （`drm/meson/meson_encoder_hdmi.c` + `meson_transwitch_hdmi.c` + `meson_dw_hdmi.c` + `meson_vclk.c`
  + meson8b-onecloud.dts 的 `hdmi_tx`/`hdmi_tx_phy`）。
- 证据：
  - `/sys/class/drm/card1-HDMI-A-1/status = connected`，EDID 256 字节可读；
  - `hdmi_tx_pixel = 148.5 MHz`（1080p60 时序）、`hdmi_pll_dco = 2970 MHz`；
  - `kms24`（dumb buffer + 老式 `drmModeSetCrtc`，**24bpp RGB888**）→ 电视出彩条（用户确认"有画面"）；
  - **Kodi 20.1 X11 界面正常上屏**（中文菜单，用户确认）；
  - `gplay /root/sintel.mp4`（854×480@24）全片 1253 帧 52.98 s 播完，电视实测画面正常（用户确认）。
- 关键坑（备忘）：
  - **meson8b 的 OSD/主图层只吃 24bpp RGB888**；32bpp XRGB8888 会整屏全黑（不报错）。
  - probe 里必须用 `drm_client_setup_with_fourcc(drm, DRM_FORMAT_RGB888)`（= v0.1 的 `meson_fbdev_setup`），
    用 `drm_client_setup(drm, NULL)`（默认 XRGB8888）会让任何 DRM 关闭卡死在 `drm_client_dev_restore`。
  - **VD1（视频层）在 mainline 7.2 上始终不出画面**（色度读不到→满屏绿，寄存器层排查 12 小时无解）
    → 全部走 **GE2D 转 RGB888 + 主图层**（见 F3）。
  - VDAC 少两行（`meson_venc_init` priv->hhi == NULL）→ DRM probe oops，已补。

## F2 HDMI 音频 ✅

- 声卡：`/proc/asound/cards` → `0 [OneCloud] gx-sound-card`（`CONFIG_SND_SOC_MESON_GX_SOUND_CARD`）。
- 约束：**meson8b HDMI 后端只接受 48000 Hz / 2ch**（`plughw` 也救不了 22.05k 单声道 →
  `Creating IEC958 channel status failed -22`、`be.dai-link-2-playback` 保持 Off → 无声）。
  → 所有送 HDMI 的音频必须 48k/2ch/S16_LE。
- 证据：
  - `gplay /root/sintel.mp4`（AAC → `alsasink device=plughw:0,0`）→ 用户确认**声音和画面同步、全部正常**；
  - 播放时 `be.dai-link-2-playback = On`，dmesg 无 IEC958 报错（计数 0）；
  - 直播流（HLS，CCTV）音频正常。
- 已知无害噪声：固定 **每 ~10 秒一条 `Broken pipe/underrun`** = 驱动 FIFO 指针不准的误报
  （60 秒播放时间与墙钟 1:1，缺口 ~0.12ms），判据看 delay 是否大负数 + 实听。

## F3 硬解 1080p ✅

- 驱动：`github.com/trashelec/amports-s805`（LibreELEC 3.10 vendor amports + compat 层，**原版源码零改动**）
  + 3 个性能/健壮性补丁（0006 GE2D 等待提速、0007 CAPTURE=BGR24、0008 GE2D canvas 释放）。
- 设备：`/dev/video0`（amv4l2w，V4L2 M2M，H.264→NV12 单平面 / **BGR24**）、`/dev/video10`（amlvideo）。
- **正确性（判据：逐字节相等）**：
  | 素材 | 结果 |
  |---|---|
  | 640×480 白帧 | 硬解 60/60 帧 == ffmpeg 软解 |
  | 1280×720 彩条 | frame_0 与 ffmpeg 软解 **1,382,400 字节 0 差异** |
  | 1920×1080 白帧/彩条 | 5/5 帧 md5 全等，Y=235/UV=128 一致 |
  | sintel.mp4 解码帧 | `gplay --dump 50` 与 ffmpeg 第 50 帧 **MAE 1.47** |
  | 直播 H.264 1080p25 | `gplay --dump` 与 ffmpeg MAE ~2.3 |
- **性能（1080p）**：300 帧 7.6–8.1 s ≈ **36–39 fps**（纯解码，CPU ~0.9 核）；
  **完整上屏（解码+GE2D 转 RGB+主图层）1080p60 300 帧 ≈ 51.8 fps / skip 12**；
  720p30 满帧；480p24+音频 满帧（时间轴 24.2）。
  - 上限解释：驱动内 GE2D 单次 18.27 ms/帧 → 54.7 fps 封顶（GE2D 吞吐，不是 CPU）。
- 上屏路线：`/dev/video0` → 驱动内 GE2D（tiled NV21 → **BGR888**，`GE2D_FORMAT_S24_RGB`）→
  `VIDIOC_EXPBUF` 零拷贝 → `drmModeAddFB2WithModifiers(DRM_FORMAT_RGB888)` → 主图层。
  - 颜色坑：用 `GE2D_FORMAT_S24_BGR` 会红蓝对调（偏红）；必须 `S24_RGB`（内存 [B,G,R]）。
- 原厂通路也通（`bin/amvtest` / `bin/amtest` / `amvsync`）：`/dev/amstream_vbuf` → vfm
  `decoder → amlvideo → amvideo` → `/dev/video10`，含 **PTS 同步播放**（每帧 `SET_OMX_VPTS`，
  1253 帧 52.06s 1:1，0 次 wait timeout）。

## F4 千兆网口 ✅

- 驱动：mainline `stmmac` + `meson8b-dwmac`，PHY **RTL8211F**（`Downshift ... check cabling` 是网线不够 4 对线时的告警）。
- **⚠️ 前提：必须用 8 芯（4 对线）Cat5e/Cat6 网线**。旧 2 对线时只协商到 100M。
- 换 8 芯线后：`ethtool eth0` → `Speed: 1000Mb/s`、`Duplex: Full`；
  dmesg `Link is Up - 1Gbps/Full - flow control off`。
- 吞吐（.30 ↔ <LAN_IP> x86，python socket，16 秒，单流）：
  | 方向 | 结果 |
  |---|---|
  | **收**（108 → .30） | **936 Mbps / 117.0 MB/s**（1871.7 MB） |
  | **发**（.30 → 108） | **921 Mbps / 115.1 MB/s**（1849.7 MB） |
  → 双向贴 1GbE 线速（理论上限 ~940 Mbps）；RX/TX errors = 0，无新增丢包。
- **注意**：测试前要先 `systemctl stop kodi` —— 这版 Kodi 20.1 空转会吃满 4 核（top 看到 317% CPU），
  会把接收压到 487 Mbps。
- IP 配置：**机器侧固定 MAC（DTB `local-mac-address` <MAC>），IP 由路由器 DHCP 分配/保留**
  （不要在机器上写静态 IP，会和路由器分配打架 → ARP 冲突）。

## F5 两个 USB 口 ✅

- `lsusb -t`：`Bus 02`（`c90c0000.usb`）Port 1 = SanDisk Cruzer Blade 14.6 GB（usb-storage，`/dev/sda` 三区，
  读速 25.0 MB/s）；`Bus 01`（`c9040000.usb`）Port 1 = RTL8188CUS WiFi 棒。
  → **两个物理口同时识别，无错误**。

---

## 包里之外、但配套须知

1. **重启**：7.2.7-pico72 上直接 `reboot` 会随机（~40–50%）卡死 →
   install.sh 装了 `/usr/local/sbin/reboot`（= `sync; sync; echo b > /proc/sysrq-trigger`）；
   **请敲 `reboot`**（别用 `systemctl reboot`）。实在不行用智能插座断电重启。
2. **`/` 的 ext4 建议 `commit=5`**（默认 120 → 硬断电丢最近 ~2 分钟写入）；install.sh 会自动改 /etc/fstab。
3. **Kodi 空转吃 4 核**：做高负载任务前 `systemctl stop kodi`。
4. **跑 gplay / zcg2 前必须释放 DRM master**：`systemctl stop kodi; pkill -f Xorg`。
5. **不要**调 clk81 超频 GE2D（HHI_MPEG_CLK_CNTL div 3→2）→ 实测整机卡死。
6. 内存 1 GB：`cma=192M`（vendor vdec 预留 96M + vdec 64M）；1080p 每帧 3.11 MB →
   gplay/zcg2 的 buffer 数不要开太大（`--cap` 默认 6 左右）。
7. 只验证了 **H.264**（amvdecw 里 MPEG1/2/4、VC-1、MJPEG 的固件都在，未逐项验收）。

## 一键自检

装好后可跑：

```sh
/usr/local/bin/fselftest.sh          # 输出 F1–F5 的 PASS/WARN + 关键数值
/usr/local/bin/fselftest.sh --tone   # 额外播 2 秒 440Hz 测试音（HDMI 出声）
```

（自检只读探针，不会改配置；F4 吞吐压测需另一台机器配合，见 `tests/`。）
