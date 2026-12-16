# PicoLinux 7.2 for Amlogic S805 (OneCloud / 玩客云)

主线 Linux 7.2 + meson8b 显示/HDMI 支持（移植自 Armbian meson-6.12 补丁系列）+ 硬解模块（amports-s805）。

## 包内容

```
boot/uImage72                        7.2.x 内核（zImage 包 uImage，entry 0x00208000）
boot/dtb/meson8b-onecloud.dtb        含 vpu / hdmi_tx / hdmi_phy / aiu / sound / dwmac / usb
boot/boot72.scr                      u-boot 脚本（失败自动回退 boot.scr.612）
lib/modules/<ver>.tar.gz             全部模块，extra/amvdecw.ko 为硬解
tools/amtest                         硬解测试程序
tools/tone48k.wav                    48kHz/2ch 测试音（HDMI 只吃 48k 立体声）
install.sh / uninstall.sh
CHECKSUM.txt
```

## 安装

```
tar xzf s805-7.2-pico-vX.Y.tar.gz
cd s805-7.2-pico-vX.Y
sh install.sh        # 备份 /boot 到 /root/pico-fw-backup-<ts>
reboot
```

## 回滚

```
sh uninstall.sh && reboot
```
或在 u-boot 里 `fatload mmc 1:1 0x21000000 boot.scr.612 && source 0x21000000`。
`boot72.cmd` 里也带自动回退：uImage72 载入失败或 bootm 返回时会自动 `source boot.scr.612`。

## 验收（在目标机跑）

```
sh verify72.sh             # 一键自检：内核/DRM/HDMI/时钟/声卡/网口/USB/温度
```

单项命令：

| 项目 | 命令 | 期望 |
|---|---|---|
| 内核 | `uname -r` | `7.2.x-pico72` |
| HDMI 链路 | `cat /sys/class/drm/card*-HDMI-A-*/status` | `connected`（接显示器/假负载时） |
| EDID | `wc -c < /sys/class/drm/card*-HDMI-A-*/edid` | `256` |
| 像素时钟 | `cat /sys/kernel/debug/clk/hdmi_tx_pixel/clk_rate` | 与模式一致（1080p≈148.5M） |
| 声卡 | `aplay -l` | 出现 gx-sound-card 的 HDMI 播放设备 |
| 出声 | `aplay -D plughw:0,0 tools/tone48k.wav` | 有声（**必须 48k/2ch**） |
| 网口 | `ethtool eth0 \| grep Speed` | `1000Mb/s` |
| USB | `lsusb` | 两个 USB 口都能识别设备 |
| 硬解 | `sh amvdec-load.sh` 然后 `tools/amtest clip.h264 1920 1080 60` | 帧数/帧率正常 |

## 已知约束

- **HDMI 音频只接受 48000Hz / 2ch / S16_LE**（meson8b HDMI TX 的 IEC958 限制），单声道或 22.05k 会 `hw_params` 失败。
- 硬解只覆盖 H.264 / MPEG-1/2 / MPEG-4(DivX/Xvid/H.263) / VC-1(WMV3)；**没有 HEVC**。
- `amvdecw` 卸载后再加载前必须 `rmmod`（否则 `amstream` class 重复，会挂系统）。
- 不带 initrd 启动，root 必须用设备名（`root=/dev/mmcblk1p2`），不能写 UUID。
