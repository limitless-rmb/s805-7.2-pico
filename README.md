# s805-7.2-pico

在 **Amlogic S805（玩客云 / OneCloud，meson8b）** 上跑 **Linux 7.2.7 主线内核** 的一整套方案：
HDMI 1080p 显示 / 硬件视频解码（H.264 + HEVC）/ HDMI 音频 / 播放器 / 双路分屏 / 电视遥控。

> 上游 mainline 的 `meson-vdec` 只支持 GXBB/GXL/GXM/G12A（S905+）；S805 的 VPU 驱动只存在于
> 老的 3.10 vendor 内核（amports / amvdec / vh265）。本项目把
> [trashelec/amports-s805](https://github.com/trashelec/amports-s805)（LibreELEC 3.10 vendor amports
> 原封不动 + compat 层）编成单个外部模块 **`amvdecw.ko`** 加载进 7.2 主线（不改内核 DT/CMA，
> 可 insmod/rmmod），并把 Armbian `meson-6.12` 系列的 meson8b HDMI/DRM/音频 补丁移植到了 7.2.7。

## 实测结果

测试机：玩客云（4×Cortex-A5 1.536 GHz / 1 GB RAM / eMMC），Armbian bookworm armhf。
（详细验收见 [`docs/ACCEPTANCE.md`](docs/ACCEPTANCE.md)，过程与深坑见 [`docs/LOG.md`](docs/LOG.md)）

| 项目 | 结果 |
|---|---|
| 内核 | `7.2.7-pico72`（交叉编译，0 oops），HDMI + 音频 + 千兆网 + 双 USB |
| 硬解 H.264 | 640×480 60/60 帧、1920×1080 5/5 帧，与 ffmpeg 软解 **逐字节完全一致** |
| 硬解 HEVC | 640×360 30/30 帧、1080p 40/40 帧 **逐字节完全一致**（`vh265`） |
| 解码吞吐 | 1080p H.264 High 300 帧 7.6–8.1 s ≈ **36–39 fps**，CPU ≈ 0.9 核 |
| 上屏 | 720p30 / 1080p30 满帧；1080p60 文件 51.8 fps（GE2D 上限 ≈55 fps） |
| 显示路径 | ① GE2D NV12→BGR24 → DRM primary plane（默认，可选缩放/全屏）② VD1 视频层（`--vd1`，实验） |
| HDMI 音频 | 48 kHz / 2ch 正常，音画同步 |
| 千兆网 | 936 / 921 Mbps |
| 分屏 | `wall2`：1 路硬解 + 1 路软解左右分屏（硬解只有 1 个 session） |
| 电视 | `tvctl`：网页遥控 8899 + 红外遥控 + 静音/音量（ALSA softvol）/ 息屏 / 关机 / 自动续播 |

## 目录结构

```
docs/                LOG.md（研发日志）、ACCEPTANCE.md、FIRMWARE.md、VD1-FINDINGS.md、
                     KERNEL-FACTS.md、PRIOR-ART.md、VENDOR-PATH.md、BUILD-NOTES.md
kernel/
  patches-armbian/   Armbian meson-6.12 补丁（meson8b VPU/DRM/TranSwitch HDMI/DTS/音频/USB）与移植脚本
  linux-7.2.7-tree/  在 linux-7.2.7 上**改过/新增**的文件（含 .config）
src/amports-s805/    amvdecw 模块源码（含 BGR24 输出、GE2D canvas 跟踪、vh265 HEVC 支持）
apps/                gplay_vd1.c  wall2.c  tvctl.py  tv  ztest.c  ztest2.c  zc.c  zcg2.c  rtspview.c
scripts/             hwonly_sup_zc.sh（HEVC 单路硬解 supervisor）、fselftest.sh（F1–F5 自检）
```

## 固件

成品固件在 [Releases](../../releases)：`s805-7.2-pico-v1.2.tar.gz`

```
boot/uImage72            内核 uImage（zImage 包 uImage，load/entry 0x00208000）
boot/dtb/meson8b-onecloud.dtb
boot/boot72.scr           boot.cmd 生成的 U-Boot 脚本（含 cma=256M）
lib/modules/7.2.7-pico72.tar.gz   模块（含 extra/amvdecw.ko）
lib/firmware/meson/...   vdec / venc 固件
bin/                     gplay_vd1、zcg2、amtest、amvtest、fselftest.sh
install.sh / uninstall.sh
```

安装：在目标机上 `sh install.sh && reboot`（会先备份 `/boot` 到 `/root/pico-fw-backup-<ts>`，
回滚 `sh uninstall.sh`）。

要点（**踩过的坑**，详见 `docs/BUILD-NOTES.md` / `docs/KERNEL-FACTS.md`）：

- 必须用 **zImage**（裸 Image 在 32 位直启依赖 u-boot 往 DT 写 bootargs，不可靠）
- `dtb` 载到 **0x24000000**（`0x21800000` 会和 >16 MB 的 uImage 载荷撞车 → `Bad Data CRC`）
- bootargs 用 **`root=/dev/mmcblk1p2`**，不能写 `UUID=`（无 initrd 时没人解析）
- **`cma=256M`**（默认 64 MB 会被 fbdev/lima 占光；amvdecw 另预留 16 MB stream + 48 MB vdec）
- 内核 `meson_drv.c` 必须清 `HHI_VPU_MEM_PD_REG0`（0xc1104104）的 `0x300000f0`
  —— 否则 **VD1 输出恒 0（纯绿屏）**
- meson8b 上 fb / 层 必须 **24 bpp RGB888**（XRGB8888 会整屏黑，不报错）
- 7.2.7 上 `systemctl reboot` 可能卡死（`Uboot` 之后无输出）；`/usr/local/sbin/reboot` 用
  `echo b > /proc/sysrq-trigger` 替代（install.sh 会装）。实在卡住 → 断电重启

## 使用

```sh
# 播放本地文件（默认：GStreamer 解复用 → V4L2 M2M 硬解 → GE2D → 主图层）
gplay_vd1 /path/movie.mp4 --audio-dev plughw:0,0

# 播放 HLS / http 直播流（可选 --fps 覆盖帧率）
gplay_vd1 http://example/live.m3u8 --audio-dev plughw:0,0

# 双路分屏：左硬解（MPEG-TS over udp，`ffmpeg -c copy` 转出），右软解（RTSP）
wall2 --hw udp://127.0.0.1:5000 --hwsize 1280x720 \
      --sw 'rtsp://user:pass@<cam-ip>:554/onvif1' --swsize 1920x1080

# 单路 HEVC 硬解（零拷贝 --zc；CAM_URL 换成你的摄像头）
CAM_URL='rtsp://user:pass@<cam-ip>:554/onvif1' ./scripts/hwonly_sup_zc.sh

# 电视遥控（网页 http://<板子IP>:8899 + 红外），/usr/local/bin/tv 选台
sh /usr/local/bin/tv list
```

播放前先停掉占着 DRM master 的进程（`systemctl stop kodi` / 停掉 tvctl）。

## 从源码构建

内核（x86 交叉编译，Ubuntu/Debian 装 `gcc-arm-linux-gnueabihf`）：

```sh
# 1. 取 linux 7.2.7，套 Armbian meson-6.12 补丁（3 处 hunk 需手补：见 docs/BUILD-NOTES.md）
for f in kernel/patches-armbian/*.patch; do patch -p1 -N --forward --batch -F3 < "$f"; done
# 2. 用 kernel/linux-7.2.7-tree/ 覆盖同路径文件（含 .config）
# 3. 编译（CONFIG_DEBUG_INFO_NONE 必须，否则 .ko 巨大）
export ARCH=arm CROSS_COMPILE=arm-linux-gnueabihf-
make -j4 zImage dtbs modules
```

`amvdecw.ko`：

```sh
make -C linux-7.2.7 M=$PWD/src/amports-s805 \
     ARCH=arm CROSS_COMPILE=arm-linux-gnueabihf- modules
```

`src/amports-s805/patches/` 是 7.2 API 适配补丁（0001–0006）与 GE2D 提速补丁；
`compat/vw_v4l2.c` 已含 BGR24 CAPTURE 直出 + `vh265`（HEVC）修复。

用户态程序（板子上 `apt install libdrm-dev libgstreamer1.0-dev gstreamer1.0-plugins-*`）：

```sh
gcc -O2 -o gplay_vd1 apps/gplay_vd1.c $(pkg-config --cflags --libs gstreamer-video-1.0 libdrm)
gcc -O2 -o wall2 apps/wall2.c $(pkg-config --cflags --libs gstreamer-video-1.0 libdrm) -lpthread
```

## 已知限制

- amvdecw 的 V4L2 M2M 设备 `/dev/video0` **同时只允许 1 个 session**（第二个 `STREAMON` 报 EBUSY）
  → 多路只能 1 路硬解 + 其余软解
- 1080p60 上屏 ~51 fps（GE2D 吞吐限制；720p30 / 1080p30 满帧）
- GE2D `blit`（`v4l2_stretch=0`）快 27% 但画面坏（CSC 在 stretch 路径里），**保持默认 `v4l2_stretch=1`**
- HEVC 目前是 Main 8-bit（`vh265`）；HEVC Main10 / AVS 等不支持
- 摄像头 RTSP 走 UDP（部分机型拒绝 TCP），且每台相机只允许 1 个 RTSP 会话
- 不能用 `reboot` 以外的 systemd 关机路径，理由见上

## 许可与致谢

- 本仓库代码：**GPL-2.0**（见 [LICENSE](LICENSE)）
- 上游：[trashelec/amports-s805](https://github.com/trashelec/amports-s805)（3.10 vendor amports + compat 层）
- 补丁来源：[armbian/build](https://github.com/armbian/build) `patch/kernel/archive/meson-6.12/`，
  [rmoyulong/OneCloud_OpenWrt](https://github.com/rmoyulong/OneCloud_OpenWrt) / `OneCloud_armbian` 的 onecloud DTS
- 参考：[LibreELEC](https://github.com/LibreELEC/LibreELEC.tv) 的 3.10 amlogic 内核（amports / vh265 固件）
- 硬件：玩客云（OneCloud，Amlogic S805 / meson8b）
