# 内核与板级事实（S805 / meson8b / onecloud）

> 建立：2026-12-13 CST ｜ 每条都标了「已核实 / 未核实」
> 相关：`../PLAN-s805-hwdecode-latest-kernel.md`（方案 v2）、`PRIOR-ART.md`（既有成果）

---

## 1. 内核版本矩阵（2026-12-13 查 kernel.org/releases.json，✅已核实）

| 通道 | 版本 |
|---|---|
| mainline | **7.4-rc6** |
| stable | **7.3.8** |
| longterm | **6.18.67**、6.12.121、6.6.164、6.1.194 |

- `torvalds/linux` 有 `v7.2` 标签 ✅；`v7.2.7` 在 torvalds 仓库里没有（稳定版在 stable 树）✅
- **我们的目标**：7.2.7（先），后续可跟 7.3.8

## 2. 7.2 对 meson8b 的支持（✅已核实）

- `arch/arm/mach-meson/Kconfig`：`ARCH_MESON` + `MACH_MESON8`（"Meson8, Meson8b and Meson8m2 SoCs support"，select `COMMON_CLK_MESON8B` / `MESON_IRQ_GPIO` / `MESON6_TIMER`）
- `arch/arm/boot/dts/amlogic/`：只有 `meson8b.dtsi`、`meson8b-ec100.dts`、`meson8b-mxq.dts`、`meson8b-odroidc1.dts` → **没有 onecloud**
- `drivers/gpu/drm/meson/`：`meson_dw_hdmi.c`、`meson_encoder_hdmi.c`、`meson_vclk.c`、`meson_venc.c`、`meson_viu.c`、`meson_vpp.c`、`meson_plane.c`、`meson_crtc.c`、`meson_drv.c`… → **驱动框架在，但只覆盖 GXBB 起的 SoC**
- `drivers/staging/media/meson/vdec/`：`codec_h264.c`、`codec_hevc_common.c`、`codec_mpeg12.c`、`codec_vp9.c`、`esparser.c`、`vdec.c`、`vdec_1.c`、`vdec_hevc.c`、`vdec_helpers.c`、`vdec_platform.c`…… → **仍无 meson8b 平台表项**（S805 硬解上游依旧没有）

### 2.1 未核实的点（下次继续）

- `meson8b.dtsi` 里有没有 `hdmi` 节点（上次探测超时）→ 决定 **7.2 上 HDMI 是否必须搬 xdarklight 补丁**。判断倾向：**必须搬**（6.12 上的 HDMI 就是 hzyitc 搬补丁才有的）
- 7.2 里 `meson8b` 的 clkc/pinctrl/eth/mmc/usb 有没有回归（等编出来一开机就知道）

## 3. Armbian 对 meson/onecloud 的官方定义（✅已核实，2026-12-13 拉取 master）

`config/sources/families/include/meson_common.inc`：
```sh
ARCH=armhf ; LINUXFAMILY=meson ; KERNEL_IMAGE_TYPE='uImage'
SRC_LOADADDR='LOADADDR=0x00208000'
SERIALCON="ttyAML0" ; CPUMIN=504000 ; CPUMAX=1632000 ; GOVERNOR=ondemand
case $BRANCH in
    current) KERNEL_MAJOR_MINOR="6.12" ; KERNELBRANCH="tag:v6.12.28" # frozen on this version ;;
esac
```
- **只有 `current`，没有 `edge`** → Armband 官方不会给你 6.18/7.2
- 社区做法：强制版本（`KERNEL_MAJOR_MINOR=7.2` 或 CLI 覆盖 `KERNELBRANCH=tag:v7.2.7`）；rmoyulong 的 6.18 就是这么来的
- `config/boards/onecloud.csc`：`BOARDFAMILY="meson8b"`、`KERNEL_TARGET="current"`、`BOOTSCRIPT="boot-onecloud.cmd:boot.cmd"`、`OFFSET=16`、`BOOTSIZE=512`、`KERNEL_IMAGE_TYPE=uImage`（→ 我们是 **uImage + `-a 0x20800000`** 那套，跟 5.15 实验一致）

## 4. 我们自己的编译方式（不依赖 Armbian 构建框架）

理由：要加驱动/改 config/控 DT，自己编最干净，也不受 Armbian 分支策略影响。

```
源码：linux-7.2.7.tar.xz（kernel.org 或 tuna 镜像）
ARCH=arm CROSS_COMPILE=arm-linux-gnueabihf-
make zImage dtbs modules    # 注意不是 Image，是 zImage（u-boot 直启，5.15 的教训）
```

**5.15 实验留下的坑（照抄别重犯）**
1. 编译主机 PATH 里别混进 `/usr/local/bin`（会让 `arm-linux-gnueabihf-gcc` 解析错版本 → kbuild 判定配置变化 → 全量重编）
2. 别用 `yes "" | make oldconfig` 改 .config（会丢 `CONFIG_ARCH_MESON`，编出垃圾）
3. `drivers/ata/libahci.c` 在 32 位下 `BUILD_BUG_ON sizeof(_s) > sizeof(long)`：`array_index_nospec(pmp, (unsigned int)EM_MAX_SLOTS)`
4. **uImage 载荷 > ~16 MB 会撞 dtb 地址**（Armbian 脚本 dtb 在 `0x21800000`）→ **dtb 一律放 `0x24000000`**
5. 32 位内核**必须 zImage**，裸 Image 能过 u-boot 但无输出
6. **不带 initrd 时 `root=` 写 `/dev/mmcblk1p2`**，不能写 `root=UUID=...`（会卡 `Waiting for root device`）
7. 这版内核**要编 `CONFIG_MAGIC_SYSRQ` 和 `meson_wdt`**（5.15 那次漏了 → 卡死只能拔电）

## 5. 板子与通道（.30）

| 项 | 值 |
|---|---|
| 串口 | `/dev/ttyUSB0`（CH340，115200），root/<PASS> |
| 常量记录 | `serial/listen_loop.sh` → `serial/uart.log` |
| 断电 | 涂鸦插座 `sh plug/plug.sh <名字> cycle <秒>`；先跑 `powercycle.sh 12 --dry` 探活 |
| 回滚 6.12 | `cp /boot/boot.scr.612 /boot/boot.scr && reboot` |
| 当前（2026-12-12 19:00 实测） | 跑 5.15.79，**无网**（网线未插、USB WiFi 未加载），只有串口 |

## 2026-12-13 04:15 检查：7.2.7 的 onecloud dtb **没有** 声卡 / HDMI

实测（108，`/root/k72/linux-7.2.7`）：

| 项 | 254 现用 6.12 dtb | 7.2.7 编出的 dtb |
|---|---|---|
| `/sound` 节点 | 有，3 个 dai-link + `model = "Xunlei OneCloud"` | **完全没有** |
| `hdmi_tx` 节点 | 有（`amlogic,meson8b-hdmi-tx`） | **没有**（全树 0 命中） |
| `local-mac-address` | 有（<MAC>） | 没有 |
| 驱动配置 | — | `CONFIG_SND_MESON_GX_SOUND_CARD=m`、`SND_SOC_HDMI_CODEC=m`、`DRM_MESON_DW_HDMI=y` 都编了 |

结论：
1. **声卡在 7.2.7 上没有**（不是漏加 model，是连 /sound 都不存在，且没有可挂的 codec）。
2. 根因：**上游 7.2 没给 meson8b 做 HDMI**。`meson8b.dtsi` 里只有 aiu(I2S)，没有 `hdmi_tx` / `hdmi_tx_phy`；`drm/meson` 只有 GX 的 `meson_dw_hdmi.c`，**没有** `meson_encoder_hdmi.c` / `meson_transwitch_hdmi.c`。`grep -r "meson8b-dw-hdmi"` → 0 个文件。
3. 这些是 **Armbian (xdarklight) 的补丁**，5.15.79 树里有（`arch/arm/boot/dts/meson8b.dtsi` 的 `hdmi_tx: hdmi-tx@42000` + `hdmi_tx_phy` + `/sound` 三段 dai-link，`drm/meson/meson_encoder_hdmi.c`、`meson_transwitch_hdmi.c`），所以 .30 现在跑 5.15 时 HDMI 画面/声音都在。
4. **对 .30 的影响（重要）**：7.2.7 上电视会黑屏、无声。要"Kodi + 电视"必须先把 HDMI 补丁从 5.15 移植到 7.2（DRM bridge/atomic API 5.15→7.2 改动大，估计 1–3 天），或者接受 7.2 只做无显示的硬解验证。
5. 顺手能做的：`local-mac-address` 立刻可加；`/sound` 想在 7.2 先补骨架也只能挂 `aiu AIU_CPU/HDMI`，缺 `hdmi_tx` 直接编不过（phandle 不存在），所以**必须先有 hdmi_tx 节点**。

参考文件：`workspace/s805/x108_dtb_check.sh`（查 dtb）、`x108_aiu.sh`（查 aiu/dtsi）、`x108_cmp515b.sh|c`（5.15 vs 7.2 对比）。
