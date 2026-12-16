# s805-7.2-pico v1.0

Amlogic S805 (OneCloud / 玩客云) 用的 **Linux 7.2.7 + 硬件解码 + 播放器** 固件包。

在 Armbian（Debian 12 bookworm, armhf）上加装：
- 内核 **7.2.7-pico72**（交叉编译，含 Armbian meson-6.12 的 HDMI/DRM/音频补丁移植 + 手补 3 处）
- **amvdecw.ko**：`github.com/trashelec/amports-s805` 原版 + 性能补丁（0006 GE2D 等待提速、
  0007 CAPTURE=BGR24 直出 RGB888、0008 GE2D canvas 归属跟踪），H.264 / MPEG-1/2 / MPEG-4 / VC-1 / MJPEG 硬解，
  V4L2 M2M 设备 `/dev/video0`
- 固件 `/lib/firmware/meson/vdec/*.bin` + venc
- 工具 ①`zcg2`：裸 H.264 → 硬解 → GE2D → 主图层（验证用）；②**`gplay`：GStreamer 播放器**
  （mp4/mkv + 音频 + 时间轴节流 + 丢帧；默认零拷贝 GE2D→主图层；支持 http(s) / HLS 直播流）；
  ③`amtest` 原厂 amvideo 通路（`/dev/amstream_vbuf`）；④`amvtest` 原厂 amvideo+amlvideo 通路
  （`/dev/video10`）

## v1.0（2026-12-15）— 验收版 / F1–F5 全绿

**二进制与 v0.6 完全相同**（内核 uImage72、amvdecw.ko、dtb、gplay、zcg2、amtest、amvtest 的 md5 一字未改）。
v1.0 = v0.6 + 完整验收 + 自检/压测脚本 + 文档：

- **新增 `ACCEPTANCE.md`**：F1 HDMI 视频 / F2 HDMI 音频 / F3 硬解 1080p / F4 千兆网口 / F5 双 USB
  全部通过的验收报告（判据、实测数字、踩过的坑）。
- **新增 `bin/fselftest.sh`**（install.sh 装到 `/usr/local/bin/fselftest.sh`）：
  一条命令跑 F1–F5 探针，输出 `PASS/WARN` + 关键数值；`--tone` 额外播 2 秒 440Hz 测试音。
  （.30 上实测 **16 PASS / 0 WARN**）
- **新增 `tests/`**（install.sh 拷到 `/usr/local/share/s805-tests`）：`nb.py` + `nb_rx.sh` / `nb_tx.sh`，
  双机 TCP 吞吐压测（不依赖 iperf3）。.30 实测 **收 936 Mbps / 发 921 Mbps**。
- README 的「已知问题」补：**Kodi 20.1 空转吃满 4 核**（top 见 317% CPU）→ 压测/编译前先
  `systemctl stop kodi`（否则千兆接收会掉到 ~487 Mbps）；**千兆必须 8 芯（4 对线）网线**。

**验收结果一览**

| 编号 | 项目 | 结果 |
|---|---|---|
| F1 | HDMI 视频输出 | ✅ 电视出画面（Kodi X11 / gplay sintel / kms24） |
| F2 | HDMI 音频输出 | ✅ `plughw:0,0` 用户确认声音正常、音画同步 |
| F3 | 硬解 1080p H.264 | ✅ 逐字节 == ffmpeg 软解；1080p60 上屏 51.8 fps |
| F4 | 千兆网口 | ✅ 1000M/Full，936 / 921 Mbps |
| F5 | 两个 USB 口 | ✅ U 盘 + WiFi 棒同时识别 |

## v0.6 相对 v0.4 的变化（2026-12-15）

1. **reboot 修复**（7.2.7-pico72 上 `systemctl reboot` 有 ~40-50% 概率卡死：日志停在
   `systemd-shutdown: Rebooting.` 后设备不再响应）
   - 实测 `echo b > /proc/sysrq-trigger`（kernel emergency_restart）4/4 成功，约 40s 回来。
   - install.sh 现在会装 **`/usr/local/sbin/reboot`**：`sync; sync; echo b > /proc/sysrq-trigger`
     （PATH 里 `/usr/local/sbin` 在 `/usr/sbin` 前 → 直接敲 `reboot` 走它；5 秒没反应再 exec
     `/usr/bin/systemctl reboot` 兜底）。
   - 同时装 `/etc/systemd/system.conf.d/reboot-watchdog.conf`：`RebootWatchdogSec=0`
     （否则 systemd-shutdown 会试图设 10min 硬件 watchdog 超时，meson_wdt 只支持 8s → 报 EINVAL）。
   - ⚠️ `systemctl reboot` 仍可能卡死（不走 /usr/local/sbin/reboot）。**要重启请敲 `reboot`**。
2. **GE2D canvas 泄漏修复（软件反复重启不再失败）**
   - 现象：`gplay --norgb` / `zcg2` 每次会 `GE2D_CANVAS_ALLOC` 分配 10 个 canvas；
     进程被 `kill -9`/异常退出时不回收 → canvas 池（256）约 17 次后耗尽 →
     `FAIL cv Y 0`、GE2D 不干活、黑屏 → 以前只能插座断电。
   - 修法（`patches-0008-ge2d-canvas-track.patch`；新 amvdecw.ko md5
     `d0991fd5c6ae8d67181e024c4b7620b7`）：`/dev/ge2d` ioctl 里按 `struct file *` 记录
     GE2D_CANVAS_ALLOC 的 canvas，`ge2d_release()`（文件关闭，kill -9 也会走）自动
     `vw_ge2d_canvas_free()`，dmesg 打 `ge2d: freed N leaked canvas on release`。
   - 实测：30 次 `gplay --norgb` + kill -9 起停 → **0 次 FAIL cv**（修前第 18 次开始失败）。
   - 另：`CmaFree` 只剩几 MB 是**正常**的（Linux 把空闲 CMA 借给 page cache，需要时可迁移）。
     连续 30 次 `gplay`（默认零拷贝）+ 8 次 `--norgb` 起停，`CmaFree` 稳定 ~20–25 MB，**无 CMA 泄漏**。
3. **原厂 amvideo/amlvideo 显示通路跑通**（新增 `bin/amvtest`）
   - 链路：H.264 ES → `/dev/amstream_vbuf` → vfm 链 `decoder → amlvideo → amvideo`
     → `/dev/video10` 每帧 `VIDIOC_DQBUF/QBUF` → video.c 的 VPP/VD1 → HDMI 上屏（电视实拍确认）。
   - 必须的 4 个设置（少一个就黑屏/卡住）：
     1) `echo "rm default" > /sys/class/vfm/map; echo "add default decoder amlvideo amvideo" > /sys/class/vfm/map`
     2) `echo 1 > /sys/module/amvdecw/parameters/freerun_mode`（amlvideo 的，DQ 路径）
     3) `echo 1 > /sys/class/video/freerun_mode`（video.c 的另一套同名变量，vpts_expire 用）
     4) 用户态 open `/dev/video10` → `VIDIOC_S_FMT`(NV12, W×H) → 循环 `VIDIOC_DQBUF`/`VIDIOC_QBUF`
   - 实测 `amvtest /root/sintel.h264 854 480 24 1`：feed 3.5 MB → **dq=1237 qb=1237 err=0**，画面正常。
   - `bin/amtest`（原厂 amvideo 直接通路：`/dev/amstream_vbuf` + vfm `decoder amvideo`）保留。
   - 详细说明见包内 `VENDOR-PATH.md`。
4. 新增：`src/amvtest.c`、`patches-0008-ge2d-canvas-track.patch`、`VENDOR-PATH.md`；
   install.sh 多装一个 `/usr/local/bin/amvtest`；
   lib/modules-7.2.7-pico72.tar.gz 里 extra/amvdecw.ko 换成新版；
   uImage72 / dtb / gplay / zcg2 / amtest 与 v0.4 相同。

## v0.4 相对 v0.3 的变化（2026-12-14）

1. **驱动 amvdecw.ko 新增 CAPTURE 格式 `V4L2_PIX_FMT_BGR24`**
   - 驱动内那一次 GE2D 从 `tiled NV21 → NV12` 改成 `tiled NV21 → BGR888`（`GE2D_FORMAT_S24_RGB`，
     输出内存序 B,G,R，正好对齐 DRM_FORMAT_RGB888 的 `[23:0] R:G:B little endian`），
     stride `bprgb = ALIGN(w*3, 64)`。
   - ⚠️ 颜色坑：一开始写的是 `GE2D_FORMAT_S24_BGR` → 内存里是 R,G,B → 显示时红蓝对调（画面偏红）。
     改成 `GE2D_FORMAT_S24_RGB` 后与 ffmpeg 软解逐点一致（MAE 2.26）。**看画面偏红就查这里**。
   - 于是用户态不用再做第二次 GE2D（NV12→BGR888）→ **两次 GE2D 合并成一次**。
   - 新增只读统计参数 `v4l2_ge2d_us_sum` / `v4l2_ge2d_n`（平均值 = sum/n），
     `v4l2_ge2d_us_max` 改为 0644 可写（可清零）；另有 `v4l2_stretch`（默认 **1**=stretchblt 正确路；
     0=bitblt_noalpha 更快但 YUV→RGB 色度错，画面发白发蓝带条纹，**不要用**）。
   - 不选 BGR24 时仍走原来的 NV12/NV21 通路（向下兼容）。
2. **gplay 默认零拷贝上屏**
   - CAPTURE=BGR24 → 每个 capture buffer `VIDIOC_EXPBUF` → `drmPrimeFDToHandle` →
     `drmModeAddFB2WithModifiers(DRM_FORMAT_RGB888, LINEAR)` → DQBUF 后直接
     `kms_commit(cap[si].fb, cw, ch)`；用户态既无 GE2D 也无 memcpy。
   - 新选项 `--norgb`（强制走老的「NV12 + 用户态 GE2D」路，驱动不支持 BGR24 时自动回落）、
     `--blit`（用驱动 v4l2_stretch 的 bitblt 路，画质不对，仅供测速）。
   - 720p / 480p 由主图层 plane 缩放显示（SRC=cw×ch → CRTC=1920×1080），GE2D 不参与缩放。
3. **性能（.30 实测）**
   | 内容 | v0.3（两次 GE2D） | v0.4（一次 GE2D + 零拷贝） |
   |---|---|---|
   | 1080p60 bbb5 300 帧 | 30.8 fps / skip 76 | **51.8 fps / skip 12** |
   | 720p30 t720 120 帧 | 30 fps 满帧 | 27.3 fps（时间轴 27.3，skip 0） |
   | 480p24 sintel+音频 | 24 fps | 23.3 fps（timeline 24.2，skip 1） |
   - 驱动 GE2D 平均 **18.27 ms/帧** → 单引擎理论上限 **54.7 fps**（1080p60 卡在 52 是 GE2D 吞吐）。
   - 颜色校验：`gplay --dump 50` 与 ffmpeg 第 50 帧 MAE 1.47。
4. 内核 `uImage72` 与 v0.3 **相同**（未重编）；`zcg2` 未改。
5. 新增 `src/vw_v4l2.c`（改后的驱动源码）+ `patches-0007-vw-bgr24.patch`。
6. **gplay 支持 http(s) URL / HLS 直播流**：`http(s)://...m3u8` → `souphttpsrc` + `hlsdemux`
   → `parsebin`（本地文件仍走 `filesrc`）。可直接播放 IPTV 频道：
   `gplay "http://...m3u8" --frames 300`。
   实测 CCTV13（1080p HLS，25fps）：300 帧 12.44 s，skip 1，音频（MPEG audio→decodebin→alsasink）正常。

## 已验证（2026-12-14，机器 .30 / <KODI_IP>）
- 硬解正确性：640x480 / 1280x720 / 1920x1080 逐帧 md5 与 ffmpeg 软解**完全一致**
- `gplay`：720p30 满帧；480p24 满帧；1080p60 时间轴对齐、丢帧保节奏（~52fps 显示）
- 音频：`alsasink device=plughw:0,0`，7.2 的 gx-sound-card 可用（achhdmi 48k/2ch）

## 安装
```sh
tar xzf s805-7.2-pico-v1.0.tar.gz
cd s805-7.2-pico-v1.0
sh install.sh        # 需要 root；会备份 /boot 到 /root/pico-fw-backup-<时间>
```
装完 **重启** 生效（⚠️ 这块板子上 `reboot` 会卡死 → 建议用智能插座/拔电重启）。
回滚：`sh uninstall.sh`（把 `/boot/boot.scr.612` 拷回 boot.scr，重启回旧内核）。

gplay 运行依赖（Armbian 默认没装）：
```sh
apt-get install -y gstreamer1.0-tools gstreamer1.0-plugins-base gstreamer1.0-plugins-good gstreamer1.0-plugins-bad
```

## 用法
```sh
# 播放 mp4/mkv（默认带音频）
/usr/local/bin/gplay /root/sintel.mp4

# 只放视频 / 限帧 / 保持画面
/usr/local/bin/gplay file.mp4 --no-audio --frames 300 --hold 3

# 直播流（IPTV / HLS m3u8）
/usr/local/bin/gplay "http://ali-m-l.cztv.com/channels/lantian/channel21/1080p.m3u8" --frames 300

# 裸 H.264 码流（Annex-B）全屏播放（验证工具）
/usr/local/bin/zcg2 /root/bbb1.h264 --sw 1920 --sh 1080 --loop
```
跑之前要**停掉占用 DRM 的进程**（kodi / Xorg），否则拿不到 DRM master：
```sh
systemctl stop kodi; pkill -f Xorg
```

gplay 选项：
- `--no-audio` / `--audio`（默认开）、`--audio-dev plughw:0,0`
- `--dw W --dh H` 显示屏尺寸（默认 1920x1080，须跟 HDMI 当前 mode 一致）
- `--frames N` 最多播 N 帧（时间轴帧，含跳过的）、`--hold 秒` 播完保持末帧
- `--norgb`：不用 BGR24 零拷贝（老的 NV12 + 用户态 GE2D 路）
- `--blit`：驱动 GE2D 用 bitblt（快 27%，但颜色不对，仅测速）
- `--plane-scale`：GE2D 输出原尺寸、由主图层缩放
- `--quiet` 关日志、`--dump N --dumppath x.raw` 导出第 N 帧 RGB 校验用

## 自检
```sh
/usr/local/bin/fselftest.sh           # F1–F5 探针（只读）
/usr/local/bin/fselftest.sh --tone    # 顺便播 2 秒 440Hz 测试音
```
千兆吞吐压测（另一台机器配合）见 `/usr/local/share/s805-tests/README.md`。

## 已知问题 / 注意
1. **VD1（视频层）在 mainline 7.2 上不出画面**（色度读不到）→ 全走 GE2D 转 RGB888 + 主图层。
2. **GE2D canvas 泄漏已修**（v0.6 驱动 0008）：`GE2D_CANVAS_ALLOC` 的 canvas 现在随
   `/dev/ge2d` close 自动释放（kill -9 也生效）；zcg2/gplay 自己也仍在退出/signal 时 `GE2D_CANVAS_FREE`。
3. 1080p60 上限 ~52fps（GE2D 单引擎 18.3ms/帧 → 54.7fps 封顶），播放器按时间轴丢帧（不卡住）。
4. `gplay` 不支持暂停/快进/字幕，播完退出；无 `--loop`。
5. `/` 的 ext4 若 `commit=120`，硬断电会丢最近 ~2 分钟写入 → install.sh 会改成 `commit=5`。
6. **Kodi 20.1 空转会吃满 4 核**（top 见 ~317% CPU）→ 跑网络压测/编译前先 `systemctl stop kodi`；
   否则千兆接收会被压到 ~487 Mbps。
7. **千兆必须用 8 芯（4 对线）网线**；旧 2 对线只能 100M（dmesg 会报 `RTL8211F ... Downshift ... check cabling`）。
8. 只支持 H.264（其它编码没试；amvdecw 里 MPEG2/4/VC1 的固件都在）。
7. **别调 clk81 超频 GE2D**（HHI_MPEG_CLK_CNTL div 3→2）→ 实测整机卡死，只能断电。

## 包内容
```
boot/uImage72                       内核 uImage (7.2.7-pico72, 11.4 MB)
boot/dtb72/meson8b-onecloud.dtb     onecloud 设备树
boot/dtb72/amvdecw-s805.dtbo        vdec/venc/ge2d 运行时 overlay
boot/boot72.scr                     u-boot 启动脚本（含 6.12 fallback）
lib/modules-7.2.7-pico72.tar.gz    全部内核模块（含 extra/amvdecw.ko，已打 0006+0007 补丁）
firmware/meson/vdec/*.bin, venc/*.bin
etc/modules-load.d/amvdecw.conf
etc/systemd/system/amvdecw-load.service
bin/zcg2                            硬解+GE2D 验证工具
bin/gplay                           GStreamer 播放器（默认 BGR24 零拷贝）
src/zcg2.c  src/gplay.c             源码
src/vw_v4l2.c                       驱动源码（已含 0007 改动）
patches-0006-ge2d-fastwait.patch    GE2D 等待提速补丁
patches-0007-vw-bgr24.patch         CAPTURE=BGR24（GE2D 一次出 RGB888）补丁
bin/fselftest.sh                    一键自检（F1–F5 探针，--tone 播测试音）
tests/nb.py, nb_rx.sh, nb_tx.sh    双机 TCP 吞吐压测（F4）
ACCEPTANCE.md                       验收报告（F1–F5 全通过）
install.sh / uninstall.sh
CHECKSUM.txt
```

## 编译来源（复现）
- 内核：108 `~/k72/linux-7.2.7` + 补丁 `~/k72/patches-armbian/`
- 驱动：108 `~/k72/amports-s805`（`make KDIR=/root/k72/linux-7.2.7 modules`；含 0006 + 0007）
- gplay：`.30` 上 `gcc -O2 -o gplay gplay.c $(pkg-config --cflags --libs gstreamer-1.0 gstreamer-app-1.0 libdrm) -lpthread`
- 详见 `workspace/s805/LOG.md`
