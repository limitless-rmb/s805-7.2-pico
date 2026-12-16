# S805（玩客云）硬解：既有成果（prior art）清单

> 建立：2026-12-13 CST ｜ 全部信息来自 2026-12-13 直接读仓库（不是二手转述）
> 相关：`../PLAN-s805-hwdecode-latest-kernel.md`（方案 v2，目标内核 7.2.x）

---

## 1. trashelec/amports-s805 ⭐ 核心（我们方案的直接来源）

- 地址：`https://github.com/trashelec/amports-s805`（GPL-2.0，936 KB，`main` 分支，2026-12-08 push）
- 自述：*Amlogic amports video decoder (VPU) wrapped for Meson8b/S805 on a mainline kernel*
- 形态：**外部模块**（`amvdecw.ko`），不改启动内核/DT/CMA，可 insmod/rmmod

### 1.1 作者实测（README，06/12/2026，葡语原文要点）

- 环境：**Armbian 7.2.7-edge-meson，CMA 64 MB**
- 命令：`insmod amvdecw.ko mb_vdec=42 mb_stream=8`；`tools/amtest clip.h264 1920 1080 60`
- 素材：**H.264 High@4.1 1080p60，300 帧**（纯 ES，非 TS）
- 结果：**294 帧交付，79.5 fps**（只解码，无显示通路）
- 正确性：抓一帧（`segura=1`）与 ffmpeg **逐 bit 完全一致**（Y 和 UV）
- 输出形态：**NV12，装在 canvas 的 32×32 块里、64bit 字反序**
- `rmmod` 干净；**不 rmmod 就重装会因 `amstream` 类重复而卡死**
- 关键兼容坑：`kfifo_put` 在 3.10 收指针，在 7.2 收值

### 1.2 目录结构（已逐个核对）

```
Kbuild            4773 B  一个 .ko 装全部
Makefile           888 B  out-of-tree: make KDIR=<内核树> ARCH=arm CROSS_COMPILE=arm-linux-gnueabihf-
dt/amvdecw-s805.dtso       mesonstream 32MB + vdec 64MB（3.10 名字），内存走 CMA（compat/vw_mem.c）
patches/                   0001-api-7.2 / 0002-esparser-phys-pts64 / 0003-amlvideo-api-7.2
                           0004-videobuf-api-7.2 / 0005-vmpeg-vc1-api-7.2
compat/compat.h  7378 B    3.10 → modern 的类型/API 适配（A 层）
compat/vw_v4l2.c 29613 B   ！V4L2 出口封装（我们最关心的那个文件）
compat/vw_mem.c            内存（CMA 后端）
compat/vw_io.c             固定寄存器窗口（同 amlaudio）
compat/vw_main.c / vw_class.c / vw_vout.c / vw_stubs.c / vw_ge2d_teste.c / dtbo.S
tools/amtest.c   2812 B    喂流测试工具
tools/gera_0001.py         生成 patch 用
vendor/                    3.10 的 amports / canvas / vfm / ge2d / amlvideo 源码（原封不动）
```

### 1.3 Kbuild 编进去的东西（原样摘录要点）

单个模块 `amvdecw.o`，含：

- **amports 核心**：`amstream streambuf vdec adec tsdemux psparser esparser rmparser amvdec amstream_profile tsync_pcr tsync timestamp ptsserv`
- **解码器**：`vh264 + m8/ucode/h264/vh264_mc`；`vmpeg12 + m8/ucode/mpeg12`；`vmpeg4 + m8/ucode/mpeg4`；`vvc1 + m8/ucode/vc1`
  → **H.264 / MPEG-1/2 / MPEG-4(DivX/Xvid/H.263) / VC-1(WMV3)。没有 HEVC。**
- `canvas`、`vfm`（vframe provider/receiver）、`m8b/vdec_clk`
- `amlvideo`（3.10 的 `/dev/video10`，**Kodi 的 AMLCodec 靠 DQBUF/QBUF 取帧**）+ 3.10 的 `videobuf-core/videobuf-res`
- **GE2D**（`bitblt fillrect ge2d_hw ge2dgen ge2d_wq stretchblt ge2d_main blend`）→ canvas 32×32 → 线性
- `arch/arm/mach-meson8b/{vpu,power_gate}.o`（只取内存/门控函数，init 不调用）
- 大量 `-DVW_SUBINIT=xxx` 让多个 module_init 共存于一个 .ko（compat.h 里的技巧）
- `CFLAGS ... -Wno-error=incompatible-pointer-types -Wno-error=implicit-function-declaration`

### 1.4 dtso 内容（全文 571 B）

```dts
// 3.10 的 le-hd18q.dts 里 amports 按名字找的两个节点
mesonstream { compatible="amlogic,mesonstream"; dev_name="mesonstream.0"; reserve-memory=<0x2000000>; }
vdec        { compatible="amlogic,vdec";        dev_name="vdec.0";        reserve-memory=<0x4000000>; reserve-iomap="true"; }
```

### 1.5 amtest 走的是**私有接口，不是 V4L2**（重要）

`open("/dev/amstream_vbuf")` + `ioctl(IOC_VFORMAT / IOC_SYSINFO / IOC_PORT_INIT / IOC_SYNCENABLE)`，
`sprintf` 参数 `si.param=0x02`（bit1 = sync_outside，纯 ES 没有 PTS 时不等第一个 PTS）。
帧数不是读出来的，而是读 `/sys/module/amvdecw/parameters/quadros` 计数器。

→ 作者证明的是「**解码器交给下游的帧数正确**」；用户态取帧要走 `amlvideo(/dev/video10)` 或他的 `vw_v4l2`。

### 1.6 还没证明的（写方案时要记住）

| 项 | 状态 |
|---|---|
| 上屏（HDMI 显示） | 未做（READM 原文 "só decodificação, sem display"） |
| 丢的 6/300 帧 | 未解释 |
| Kodi 的 `/dev/video10` 通道 | 只是编进去了，未声称实测 |
| 播放器（mpv/VLC）走 vw_v4l2 | 未声称实测 |
| HEVC/H.265 | **代码里没有** |
| 复现记录 | 只有他一家，无第三方复现 |

---

## 2. trashelec/amlaudio-s805（HDMI 音频，可能解决老坑）

- `https://github.com/trashelec/amlaudio-s805`（GPL-2.0，383 KB，2026-12-07）
- 内容：3.10 LibreELEC 的 `sound/soc/aml/m8`（按 `vendor.sha256` 原封不动）+ `compat/`
- 输出走 **meson-drm 的 hdmi-codec**；注册成 `AMLHDMI`，`hw:0,0`
- 用法：先卸 mainline 的 `snd_soc_meson_gx_sound_card` / `snd_soc_meson_aiu`，再 `insmod amlaudiow.ko`
- 实测（06/12/2026）：48.5k 帧/秒，单独跑和与 H.264 1080p60 同时跑都 **0 underrun**；rmmod/insmod 可重复
- 原话要点：「mainline 的 aiu 会 picotar（断续/抖动）」——这正是我们在 106/254 上折腾过的老问题
- ⚠️ 它和 amvdecw 共用 AIU/时钟，两者同时装要做验证

## 3. trashelec/amlsdio-wrapper

- `https://github.com/trashelec/amlsdio-wrapper`（230 KB，2026-12-07）
- vendor `aml_sdio`（3.10）wrap 到 mainline，给 SD + SDIO WiFi 用
- 对 .30 的意义：如果不是 USB WiFi，而是板载 SDIO WiFi（玩客云焊盘那 44 脚），这是唯一出路

---

## 4. rmoyulong/OneCloud_OpenWrt（6.18 板级适配，只当参照）

- `https://github.com/rmoyulong/OneCloud_OpenWrt`（master，430 MB，lic=none）
- 有用的只有 `lede6.18/target/linux/amlogic/`：
  - `config-6.18`（13 KB）、`meson8b/config-6.18`（13 KB）
  - `patches-6.18/`：001 dts-s905d-fix-high-load｜002 phicomm-n1｜200 TEXT_OFFSET｜300 PCIe skip detection｜**400 net-stmmac meson8b PRG_ETH via DT**｜900 rtl8211x LED｜**901 arm-boot-add-dts-files**｜902 system LED｜**903 add-dts-and-identify-emmc**（含 mmc HS200/HS400 时序改）｜**904 net-stmmac disable hw vlan filter on meson8b**
  - `files-6.18/arch/arm/boot/dts/amlogic/meson8b-onecloud.dts`（8.5 KB，**6.18 可用，可直接改来给 7.2**）
- **不含内核源码**：OpenWrt 构建时自己从 kernel.org 取
- dts 要点（可复用）：eMMC `non-removable` + `mmc-hs200-1_8v` + `max-frequency 200MHz`；SD 走 `sdio` 的 `mmc-slot@1`；网口 `rgmii-rxid` + RTL8211F（复位 GPIOH_4、中断 GPIOH_3）；USB0 OTG host；IR；三色 LED；PWM 调压 vcc_core（V1.0 需更高电压）

## 5. rmoyulong/OneCloud_armbian（版本兼容表出处）

- `https://github.com/rmoyulong/OneCloud_armbian`（master，GPL-3.0）

| BRANCH | 内核 | eMMC | HDMI | VPU |
|---|---|---|---|---|
| current | v6.12 | ✔️¹ | ✔️² | ✔️² |
| current | **v6.18** | ✔️¹ | **✘** | ✔️² |

> ¹ 需要补丁 ² 通过补丁支持

- 结论：**6.18 能开机但 HDMI 不工作**；VPU 这列的 ✔️ 指的是显示侧（drm/VPU），不是硬解，别误读。

## 6. YoungSx/onecloud-meson8b-vcodec（我们已实物验证过的那个）

- 5.15.79 专用，三模块 + 固件 + 运行时 overlay；V4L2 M2M stateful
- 我们实测：`/dev/video1` 认 12 种格式；H.264 25/25 帧 md5 全等；硬件 129 fps vs 软解 20 fps
- 关键规则（跨版本通用，别忘）：**CAPTURE 缓冲 ≥ 32**；**要走 SOURCE_CHANGE + DEC_CMD_START 的 drain/resume**；**不能塞 bytesused=0 当 EOS**
- 证据包：`/mnt/tf/110-515-20261212/m2m-evidence/`

---

## 7. 对 7.2 路线的影响（一句话版）

> 别人已经把「vendor amports 搬到 mainline」这件事做完并验证了，**我们不需要写驱动**；我们要做的是**在 7.2.7 上编出这个模块并让它跑通**，然后（可选）补 HEVC、（要上电视再）搬 HDMI 补丁。
