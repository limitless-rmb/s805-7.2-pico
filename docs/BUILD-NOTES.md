# 7.2 固件构建笔记（S805 / OneCloud）

目标（用户定案）：**一个可刷机固件**，基于主线 7.2，具备
① HDMI 视频输出 ② HDMI 声卡出声 ③ 硬解（H.264/MPEG-1/2/4/VC-1）④ 千兆网口 ⑤ 双 USB 可用。

## 0. 结论先行：7.2 主线没有 meson8b 显示支持

`drivers/gpu/drm/meson/` 里 `meson8b` 出现次数 = 0（只有 GXBB/GXL/GXM/G12A + dw-hdmi）。
所以必须把 Armbian 的 meson8b 补丁系列搬过来，不能靠"换个 dtb"。

## 1. 补丁来源（关键）

`github.com/armbian/build` → `patch/kernel/archive/meson-6.12/`
（注意是 **meson-6.12** 这个 32 位目录，不是 meson64-*）

需要的文件：
- 0045–0058：VPU/DRM 的 meson8b 支持 + TranSwitch HDMI 1.4 控制器 + VCLK
- 0059–0064：DTS（vpu / hdmi_tx / hdmi_phy / cec / CMA）
- onecloud-0001/0002：onecloud 板级 DTS + HDMI 使能
- 0007–0012：可选，USB PHY/OTG 连接器

下载方式（本网络下 raw.githubusercontent 基本不动）：
```
curl -H 'Accept: application/vnd.github.raw' -o NAME \
  https://api.github.com/repos/armbian/build/contents/patch/kernel/archive/meson-6.12/NAME
```

## 2. 应用到 7.2.7（已在 108 上做完）

```
cd /root/k72/linux-7.2.7
for f in /root/k72/patches-armbian/*.patch; do patch -p1 -N --forward --batch -F3 < $f; done
```
31 个补丁里只有 3 处失败，全部手补：

1. `meson_drv.c` 的 `meson_drm_soc_attrs[]`
   - 新增 Meson8/8m2 条目：`max_hdmi_phy_freq = 2976000000`
   - 原 1650000000 条目里加 `{ .soc_id = "Meson8b (S805)" }`
   - 脚本：`fix_socattrs.py`
2. `meson.dtsi`：0059 的 `cvbs_dac` 被 fuzz 塞进了 `aiu` 节点 → 移回 `hhi`
   - 脚本：`fix_mesondtsi.py`
3. `meson8b-onecloud.dts` 的 `/sound` 加 `model = "OneCloud";`（gx-sound-card 必需要）
   - 脚本：`fix_soundmodel.py`

## 3. 7.2 vs 6.12 的 API 迁移（改 transwitch 驱动时踩到的）

| 6.12 写法 | 7.2 写法 |
|---|---|
| `atomic_enable(bridge, struct drm_bridge_state *)` | `atomic_enable(bridge, struct drm_atomic_commit *)` |
| `drm_atomic_state *` 全家 | `struct drm_atomic_commit *`（`drm_atomic_get_new_*` 都收它） |
| `attach(bridge, flags)` | `attach(bridge, encoder, flags)` |
| `detect(bridge)` | `detect(bridge, connector)` |
| `.get_dai_id(component, node)` | `.get_dai_id(component, node, void *data)` |
| `platform_driver.remove_new` | `.remove` |
| `DRM_COLOR_FORMAT_YCBCR444`（位掩码）| `BIT(DRM_OUTPUT_COLOR_FORMAT_YCBCR444)` |
| `drm_fbdev_dma_setup(drm, bpp)` | `drm_client_setup(drm, NULL)` / `drm_client_setup_with_fourcc(drm, fmt)` |

脚本：`fix_transwitch.py` / `fix_tx2.py` / `fix_tx3.py` / `fix_tx4.py` / `fix_fbdev.py` / `fix_fourcc.py`
（都在 `/root/k72/patches-armbian/`，build 脚本会依次跑 `fix_*.py`）

## 4. 构建

```
export ARCH=arm CROSS_COMPILE=arm-linux-gnueabihf-
make -j4 zImage dtbs modules
```
- `CONFIG_DEBUG_INFO` 必须关掉（默认 y → .ko 巨大，模块包 300MB+）；改 `DEBUG_INFO_NONE` 后重编。
- 108 上长任务一律 `systemd-run --unit=xxx --collect /bin/sh /root/k72/xxx.sh`，`journalctl -u xxx` 看日志。

## 5. 打包

`sh /root/k72/fw-src/pack72.sh v0.1` → `/root/k72/s805-7.2-pico-v0.1.tar.gz`
包内：`boot/uImage72`、`boot/dtb/meson8b-onecloud.dtb`、`boot/boot72.scr`、
`lib/modules/7.2.7-pico72.tar.gz`（含 `extra/amvdecw.ko`）、`install.sh`、`uninstall.sh`、`tools/amtest`。

`boot72.cmd` 要点：
- `fatload mmc 1:1 0x20800000 /uImage72`（失败退 `mmc 0:1`）
- dtb 载到 **0x24000000**（0x21800000 会与 >16MB 的载荷撞车）
- `setenv bootargs console=ttyAML0,115200n8 root=/dev/mmcblk1p2 rootwait rw`
  （**不带 initrd 必须写分区名，不能写 UUID**）
- `bootm 0x20800000 - 0x24000000`

## 6. 硬解模块

`github.com/trashelec/amports-s805`，README 明说验证环境就是 **Armbian 7.2.7-edge-meson + CMA 64MB**。
```
make KDIR=/root/k72/linux-7.2.7 ARCH=arm CROSS_COMPILE=arm-linux-gnueabihf- -j4 modules
insmod amvdecw.ko mb_vdec=42 mb_stream=8
tools/amtest clip.h264 1920 1080 60        # ES H.264, si.param=0x02
```
- 输出 NV12、canvas 32×32 块、64bit 字反序；作者实测 1080p60 300 帧出 294 帧、79.5fps、逐 bit 与 ffmpeg 一致。
- `rmmod` 后不要不卸载就重载（class `amstream` 重复会挂机）。

## 7. 目标机安装与回滚

```
sh install.sh && reboot
sh uninstall.sh && reboot      # 或 cp /root/pico-fw-backup-<ts>/boot.scr /boot/boot.scr
```
目标机（.30）现状：eMMC 启动，`mmcblk1p1=/boot` vfat 256M，`mmcblk1p2=/`；
串口 `/dev/ttyUSB0` 115200 常驻记录 `serial/uart.log`；智能插座可远程断电（判活必须先发 echo 探测）。
