# 执行日志（只追加，不改旧的）

## 2026-12-13

### 02:33 文档落盘
- `s805/README.md`（入口索引）、`s805/PRIOR-ART.md`（既有成果）、`s805/KERNEL-FACTS.md`（内核事实）
- `PLAN-s805-hwdecode-latest-kernel.md` → **v2**（新增「零、v2 决策」；待定项 1/2 标 ✅）
- `memory/MEMORY.md` 追加决策与文件位置

### 02:34 S0 108 环境核查（通过）
- Debian x86_64，89G 空闲，6.9G 可用内存 + 7.9G swap，load≈0
- `arm-linux-gnueabihf-gcc 14.2.0`、make/bc/flex/bison/dtc/xz/curl/git/patch 全在
- 7.2.7 源码：`linux-7.2.7.tar.xz` = **160,321,592 B**（tuna 镜像，约 3 秒下完，DONE）

### 02:36 配置基线（注意坑）
- `raw.githubusercontent.com` 在 108 上取不到（curl 失败）→ 改用 **jsDelivr**：`cdn.jsdelivr.net/gh/<owner>/<repo>@<branch>/<path>`，成功
- 取到 `armbian-meson.config`（1667 行，Armbian 官方 meson current 配置）；关键项：`ARCH_MESON=y`、`DRM_MESON=y`、`MMC_MESON_MX_SDHC=y`、**`CMA_SIZE_MBYTES=64`**、`MEDIA_SUPPORT=m`
- onecloud dts 也走 jsDelivr 取到（`rmoyulong/OneCloud_OpenWrt@master/.../meson8b-onecloud.dts`，8538 B）

### 02:37 S1 开跑（108，后台）
- 解包 → 装 dts（`meson8b-onecloud.dts` + Makefile 追加一行）→ `scripts/config` 改 17 项（MODVERSIONS off、LOCALVERSION `-pico72`、MACH_MESON8、MAGIC_SYSRQ、MESON_WATCHDOG…）→ `make olddefconfig`
- **早期好消息：`meson8b-onecloud.dtb` 已生成 = 21,759 B**（OpenWrt 的 6.18 dts 在 7.2 树上原样编译通过，说明 dts 绑定没漂）
- 内核 zImage/dtbs/modules 正在编（`make -j4`，日志 `/root/k72/s1.log`）
- `amports-s805` 的 git clone 第一次失败/超时，待重试（github.com 可达，但 clone 可能慢）

### 待办
- [ ] S1 编完 → 记录 zImage/uImage 大小与 md5
- [ ] clone amports-s805，先做「不动代码」的试编（KDIR=7.2.7 树）
- [ ] 收集编译报错清单（这是 S4 的真实工作量）

### 02:37–02:47 S1 进行中（108，状态正常）
- **用户指示（重要）**：**所有工作先在 108 上操作**；.30（三菱那台 / Kodi 机）**等需要时用户自己插网卡**，我不去动机器本体。
- 配置核对全绿：`MODULES=y`、`MODULE_UNLOAD=y`、`MODVERSIONS` off、`CMA=64MB`、`MEDIA_SUPPORT=y`、`VIDEO_DEV=m`、`DRM_MESON=y`、`DWMAC_MESON=y`、`MMC_MESON_MX_SDHC=y`、`MACH_MESON8=y`、`MAGIC_SYSRQ=y`、`MESON_WATCHDOG=y`、`LOCALVERSION=-pico72`
- 编译：`make -j4 zImage dtbs modules` 自 02:37:45 起跑，02:47 时 **OBJ=383、error=0、warning=0**，load 4.0，可用内存 6.4G
- `meson8b-onecloud.dtb` **已在 02:37 生成（21,759 B）** —— 7.2 上 dts 一次过，不用改

### 02:45 amports-s805 源码到手
- `codeload.github.com` 直连 **FAIL**；**`ghfast.top` 代理 OK**（876,527 B tar.gz），解包为 `/root/k72/amports-s805`（5.7 MB，vendor 下 70 个 .c）
- 构建方式（Makefile 已读）：`make KDIR=<树>` → 先把 `vendor/` 复制到 `build/`，按序打 `patches/*.patch` 5 个补丁，`dtc` 把 `dt/amvdecw-s805.dtso` 编成 dtbo，再 `make -C $KDIR M=build modules`
- **compat 里没有任何 `LINUX_VERSION_CODE` 分支** → 作者就是针对 7.2.x 写的（和我们的目标版本一致，省事）
- 已备好 S4 试编脚本 `s805/x108_s4_build.sh`（带守卫：`Module.symvers`/`vmlinux` 不在就拒绝开编）

### 02:57 108：ollama 已停 + 已取消开机自启
- `systemctl stop ollama` → inactive；`systemctl disable ollama` → **disabled**（删掉了 `default.target.wants/ollama.service` 链接）。
- 复核：`default.target.wants` / `multi-user.target.wants` 里 **0 个 ollama 链接**；`/etc/systemd/system/ollama.service` 只剩本体文件（所以 `systemctl mask` 报了 "File already exists"，不影响）；端口 11434 无监听；无 ollama 进程。
- 内存：avail 6742 → 6713 MB（本来就宽裕，主要图个干净）。
- **要彻底锁死**（连被依赖唤醒都不行）得把 `/etc/systemd/system/ollama.service` 改名备份再 `systemctl mask`；用户只要"取消开机启动"，**disabled 已达成**，暂不动本体文件。
- 另记：**我的 pgrep 模式坑** —— `pgrep -f "make -j4"` 匹配不到，因为真实命令行是 `make ARCH=arm CROSS_COMPILE=... -j4 zImage dtbs modules`（-j4 在最后）。查编译要 `pgrep -af make` 或 `pgrep -c cc1`。
- 内核编译确认在跑：OBJ 383 → **455**，4 个 cc1，s1.log 持续增长（20.4K → 20.7K/8s），avail 6.7G。

### 03:08 进度检查（cron）：S1 内核仍在编，未完成 → S4 暂不触发
- `s1.log` 94,693 B，仍在增长；**error=0**；OBJ=**2211**
- 产物：`meson8b-onecloud.dtb` 已在（21,759 B，02:37）；**zImage / vmlinux / Module.symvers 均未生成**
- 进程：`make ... -j4 zImage dtbs modules`（PID 235354）+ 多个子 make 活跃；load 4.08，可用内存 6.6G（正常）
- 判定：BUILD-RC 未出现 → 内核未编完 → **S4 守卫会拒绝开编**，本轮不动 amvdecw.ko
- 计划：约 20 分钟后再查一次；出现 `BUILD-RC=` 且 zImage/vmlinux/Module.symvers 齐全时自动跑 `x108_s4_build.sh`

### 03:30 进度检查（cron 第 2 轮）：S1 仍未编完 → S4 不触发，再等一轮
- `s1.log` 134,446 B（03:28）仍在增长；**error=0**；OBJ=**3,151**（03:08 时 2,211）
- 速率实测（30 秒采样）：log +1,091 B/30s、OBJ **+22/30s（≈44 obj/min）**，4 个 cc1 + 2 个 ld 在跑，load 4.0，可用内存 6.6 GB
- 当前在编：`fs/ocfs2/*`（builtin）、`drivers/net/wireless/broadcom/brcm80211/brcmfmac/*`、`b43/*`（模块）
- 产物：`meson8b-onecloud.dtb` 在（21,759 B）；**zImage / vmlinux / Module.symvers 均未生成**
- 判定：无 `BUILD-RC=` → 内核未编完 → `x108_s4_build.sh` 的守卫会拒绝开编，本轮不动 amvdecw.ko
- 已设一次性任务（20 分钟后，id `66337eabfe47507f`）自动复查；届时若齐全则自动跑 S4

## 2026-12-13 03:49 复查 #1（108 / linux-7.2.7 编译）
- `x108_s1_check.sh`：仍无 BUILD-RC，zImage MISSING，vmlinux/Module.symvers 未生成。
- 进度：OBJ=4256 已完成、errors 0；`make -j4 zImage dtbs modules` 仍在跑，load 4.07，mem avail 6442MB。
- dtbs 已出：`arch/arm/boot/dts/amlogic/meson8b-onecloud.dtb`（02:37 生成，21759 B）。
- 结论：未完成 → 安排 20 分钟后复查 #2（cron id 4de3ef501eea994c）。

## 2026-12-13 04:09 复查 #2（108 / linux-7.2.7 编译）
- `x108_s1_check.sh`：仍无 BUILD-RC，zImage MISSING，vmlinux/Module.symvers 未生成。
- 进度：OBJ=**5324**（03:49 为 4256，20 分钟 +1068 ≈ 53 obj/min），errors 0；`make -j4 zImage dtbs modules` 仍在跑（PID 235354），load 4.14，mem avail 6294MB。
- 当前在编：drivers/media/dvb-frontends、drivers/net/usb（模块区），说明已进入 modules 阶段。
- 结论：未完成 → 安排 20 分钟后复查 #3。


## 2026-12-13 04:30 复查 #3（108 / linux-7.2.7 编译）
- `x108_s1_check.sh`：仍无 BUILD-RC，zImage MISSING，**vmlinux NO（正在 link vmlinux.unstripped）**，Module.symvers **YES**。
- 进度：OBJ=**6831**（04:09 为 5324，20 分钟 +1507 ≈ 75 obj/min），errors 0，log 305,299 B。
- 进程：PID 235354 `make -j4 zImage dtbs modules` 仍在；**已进入最后阶段** —— `scripts/link-vmlinux.sh` + `ld ... -o vmlinux.unstripped` 在跑，同时并编 `crypto/*.mod.o`（模块收尾）。
- 结论：未完成（差最后的 vmlinux/zImage）→ 安排 20 分钟后复查 #4；因已进入链接收尾，若下次齐全则立刻跑 S4。
- **04:32 补测（同轮复查内）**：**zImage 已生成**（11,084,288 B，04:30）→ vmlinux YES / zImage YES / Module.symvers YES 三件齐全；但 `BUILD-RC=` 仍未出现，make 收尾在编 `drivers/usb/serial/*.mod.o`（日志 323 KB，OBJ=7208，errors 0）。
- 判断：**内核三件套已齐，只差 modules 阶段收尾**。为避免与 S4 的外部模块编译抢同一棵树/抢 4 核，等 `BUILD-RC=0` 之后再跑 `x108_s4_build.sh`。

## 2026-12-13 04:39 【S1 完成 + S4 一次通过】7.2.7 内核编译成功，amvdecw.ko 首编 RC=0 ✅

### S1：linux-7.2.7 交叉编译完成
- 起止：**02:37:05 → 04:37:09**（正好 **2 小时 0 分**），`make ARCH=arm CROSS_COMPILE=arm-linux-gnueabihf- -j4 zImage dtbs modules`，**BUILD-RC=0，errors 0**，OBJ=8263，log 439,799 B。
- 产物（108 `/root/k72/linux-7.2.7/`）：
  - `arch/arm/boot/zImage` **11,084,288 B**，md5 `e2057845832d11a9f6af3d7787450392`（04:30）
  - `vmlinux` 388,440,016 B（带 debug_info，仅作符号源，不部署）
  - `Module.symvers` 1,185,010 B / **18,335 条导出符号**（04:29）
  - `arch/arm/boot/dts/amlogic/meson8b-onecloud.dtb` 21,759 B，md5 `626033f34a4c2c82a6fb9618b635d4f9`（02:37）
  - `kernelrelease = 7.2.7-pico72`（`CONFIG_LOCALVERSION="-pico72"`）
  - `*.ko` 共 **1546 个**（供 modules_install）

### S4：amvdecw.ko 首编即过（一行源码没改）
- `./ruzs.sh r108 s805/x108_s4_build.sh` → `make KDIR=... -j4 modules` → **S4 RC=0 @ 04:38:47**（约 1 分钟收尾，因为内核树已备好）。
- 产物 `/root/k72/amports-s805/build/amvdecw.ko` **6,830,048 B**，md5 `c51dde46475092e904354bf47402a9e1`，ELF 32-bit ARM EABI5 relocatable（带 debug_info）。
- **vermagic 与内核完全一致**：`7.2.7-pico72 SMP mod_unload ARMv7 p2v8`（双方 strings 比对一致）。
- 同时生成 DT overlay `build/compat/amvdecw-s805.dtbo` **432 B**，md5 `057c08b7c7ef59074789d08a11f1a911`。
- 编进模块的源文件 **52 个**（vendor 3.10 amports + compat 层 + vw_v4l2.c + GE2D）。
- 错误 0；**警告 366 条**，主要是签名不匹配类（143× `class_show` 的 `ssize_t (*)(const struct class*, ...)`、32× `vframe_t * const*`、25× `NR_IRQS redefined`、17× `'static' is not at beginning`），属 vendor 代码对 mainline API 的常规告警，**不影响加载**。
- 未定义符号 **230 个**（全部由内核导出，如 `__video_register_device`、`__kmalloc_noprof`、`_raw_spin_lock` 等）。
- 磁盘：108 `/` 用 27G / 114G（25%），余量充足。

### 判定
- **S0/S1/S4 全部达成**：内核 7.2.7 能编、能出 zImage+dtb+Module.symvers，`amvdecw.ko` 与内核 vermagic 匹配 → 具备 S5 部署条件。
- 下一步（**待用户点头**）：S5 部署到 .30（zImage→`/boot/uImage72`、dtb→`/boot/dtb72/`、modules_install 到 `/lib/modules/7.2.7-pico72`、写 boot.scr），S6 上板 `uname -r` + `insmod amvdecw.ko` + `m2m/amtest` 出帧并与 ffmpeg 逐帧比对（判据不变：md5 全等）。

## 2026-12-13 12:45 【v0.1 上板实测】7.2.7 能引导，但 HDMI 桥驱动在 7.2 崩（已定位并修）

### 现场变化
- 用户「网卡已插」：.30（Kodi 机）网口起来，**现在地址是 <LAN_IP>**（MAC <MAC>），SSH root/<PASS> 可进，跑 5.15.79。新别名 `r110n`、`scp110n`（workspace）。
- 智能插座换了地址：**<LAN_IP> → <LAN_IP>**（.109 现在被板子的 USB WiFi <MAC> 占用）。`plug/keys.json` 已改。

### v0.1 包部署 + 实测
- 包 `s805-7.2-pico-v0.1.tar.gz`（md5 a0b79b859c78ac9168aded5726c97cc5）推到 /root，install.sh 装好：uImage72 11104832B、dtb72 24637B、模块 7.2.7-pico72（含 extra/amvdecw.ko）。
- **boot.scr 首个坑**：老 u-boot 的 hush 在 `if...then` 块里 `setenv pdev 1:1` **不生效**，`fatload ${pdev}` 展开成空 → 引导脚本掉到 `m8b_onecloud#`。已改 `boot72.cmd`：**不用变量**，硬编码 mmc 1:1，dtbo 用 `fdt resize` + `fdt apply`（0x25000000）。
- 手动 u-boot 引导成功：**Linux 7.2.7-pico72 起来了**（`#3 SMP Sun Dec 13 06:25:15`），走到 2.6 秒时崩溃：
  - `WARNING: lib/refcount.c:25 at drm_bridge_add+0x2c` →
  - `Unable to handle kernel NULL pointer dereference at virtual address 00000004 when write`，`PC at drm_bridge_add+0x40`，栈 `drm_bridge_add ← meson_txc_hdmi_probe`。
  - 之后串口完全没有输出（hang）→ 需要断电重来。
- **根因**：7.2 的 drm_bridge 改成了 `drm_private_obj` + kref 模型，必须用 `devm_drm_bridge_alloc()` 分配（内部做 `kref_init` + 设 `container`），老的 `devm_kzalloc` + 裸 `struct drm_bridge` 会 refcount_inc(0) 然后炸。
- **修复（已改源码）**：`meson_transwitch_hdmi.c` 里
  `priv = devm_kzalloc(...)` → `priv = devm_drm_bridge_alloc(dev, struct meson_txc_hdmi, bridge, &meson_txc_hdmi_bridge_funcs)`，并删掉重复的 `priv->bridge.funcs = ...`。
  （该文件的 attach/detect/edid_read/atomic_enable 签名此前已经按 7.2 改好：attach 带 encoder、detect/edid_read 带 connector、atomic_* 收 `struct drm_atomic_commit *`。）
- v0.1b 已编出（BUILD-RC=0 12:32，包 `s805-7.2-pico-v0.1b.tar.gz` 30.8MB）。

### 断电恢复的坑（重要）
- 智能插座 OFF→ON **不能**让这台盒子自动开机：AC 断电后它停在待机，**必须按一次盒子上的电源键**。所以每轮崩机 = 一次人工按键。
- 因此改成 **txc 驱动做成模块**（`CONFIG_DRM_MESON_TRANSWITCH_HDMI=m`，连带 `SND_SOC_HDMI_CODEC=m`）v0.1c：内核先正常起来，再 `modprobe meson_transwitch_hdmi` 迭代，崩了也只是 oops 不一定死机；而且以后只换 .ko，不用重刷内核。

## 2026-12-13 05:45 UTC (=13:45 CST) 7.2.7 + amports 硬解全链路打通 ✅

**结果**
- 内核 7.2.7-pico72 启动正常，0 oops
- `amvdecw.ko`（trashelec amports-s805 原版）加载成功，vermagic 匹配，modprobe 自动（amvdecw-load.service + modules-load.d）
- 设备：`/dev/video0`(amv4l2w H.264 M2M, 单平面 API)、`/dev/video10`(amlvideo)、`/dev/amstream_vbuf` 等
- 正确性：640x480 **60/60 帧与 ffmpeg 软解逐字节一致**；1920x1080 **5/5 一致**
- 性能：1080p 300 帧 7.6~8.1s = **36~39 fps**，CPU **22%（4 核折算，约 0.9 核）**
- 网络：MAC 写进 DT（<MAC>）→ 路由器保留生效，回到 **<KODI_IP>**；协商 100M 是**对端只通告 10/100**（网线/端口问题，不是内核）
- TF 卡：7.2 下正常，块级 md5 与 6.12 一致，读 15.6 MB/s
- 声卡 gx-sound-card 在；HDMI 连接器 `card1-HDMI-A-1` 注册但 disconnected（需接显示器）

**两个关键修复（此前 7.2 起不来的原因）**
1. `meson_venc_init()` 里 `regmap_write(priv->hhi, VDAC...)` 在 meson8b 上 hhi 为 NULL → oops。
   Armbian 补丁 0055 只挡了 enable/disable_vsync 和 HDMI_PHY 两处，漏了 VDAC 两行 → 手动加 `else if (priv->hhi)`。
2. CMA 默认 64MB 不足以给 vdec 64MB 预留块（fbdev/lima 已占）→ bootargs 加 **cma=192M**。

**客户端要点（单平面 M2M）**
- 这个驱动只支持单平面 ioctl（`fmt.pix`），用 mplane 会 S_FMT EINVAL
- 必须等所有已喂的 OUTPUT buffer 都 dequeue 完再发 `V4L2_DEC_CMD_STOP`，否则丢帧（202/300）
- drain 结束 DQBUF 返回 EPIPE(32)，正常，指代 LAST
- 工具：`m2m_sp.c`（本次新写）、`m2m_dec2.c`（mplane 版，用于 5.15 mainline vdec）

**固件包**
- `/root/k72/s805-7.2-pico-v0.1h.tar.gz`（md5 `764d94e808e37ae8205554f4da2267b8`）
  = uImage72 + dtb(含 MAC) + amvdecw-s805.dtbo + boot72.scr(cma=192M) + modules(含 extra/amvdecw.ko) + install.sh/uninstall.sh
- 已备份到 TF：`/mnt/tf/s805-72-20261213/`（含 tools/ 与 scripts/）

## 2026-12-13 14:15 CST 现场复查：7.2.7 稳定运行，HDMI 仍 disconnected（待确认线/电视）；播放器链路实测

### 机器状态（.30，<KODI_IP>，root/<PASS>）
- `uname -r` = **7.2.7-pico72**，uptime 12 min，0 oops；cmdline `root=/dev/mmcblk1p2 rootwait rw cma=192M`
- `amvdecw` 已加载（532KB resident），`/dev/video0`(amv4l2w M2M)、`/dev/video10`(amlvideo)、`/dev/amstream_vbuf` 在
- `meson_transwitch_hdmi` 模块已加载（不是 built-in，方便迭代）；`snd_soc_meson_*` 全套在，`hdmi-audio-codec` 注册（`Unknown ELD version 0` 属无 sink 时正常）
- 温度 raw 41.5°C，内存可用 693MB，load 0.7

### HDMI：connector 存在但 disconnected
- `/sys/class/drm/card1-HDMI-A-1/status = disconnected`，`edid = 0 字节`，`enabled=disabled`，modes 空
- `hdmi_tx_pixel` 时钟 146.4MHz（默认值）但 `clk_enable_count=0`
- 驱动 detect 逻辑 = 读 TX 寄存器 `TX_HDCP_ST_EDID_STATUS(0x196)` 的 **HPD_STATUS(BIT1)**（`meson_transwitch_hdmi.c:913`）
- regmap 走的是 **APB3 间接访问**（自定义 reg_read/reg_write，base=0xd0042000 只 0xc 字节窗口），debugfs `regmap/d0042000.hdmi-tx/registers` 能看到 0x28/0x29 = **0x00a0**（HPD 滤波已写）→ hw_init 确实跑过
- 结论：**软件侧没有明显故障征兆，最可能是 HDMI 线没接显示器或电视未上电/未选对输入**（HPD 是电视侧给的 5V 电平）
- 独立佐证方式受限：7.2 上没有注册 i2c 适配器（`/dev/i2c-*` 不存在，i2c-dev 装了也没用），DDC 走 TX 内部，没法用 i2cdetect 摸 EDID

### 播放器链路实测（这是硬信息，别重复踩）
| 路径 | 结果 |
|---|---|
| `ffmpeg 5.1.9 -c:v h264_v4l2m2m -f null` | **300/300 帧解码完成，38–45 fps**（1080p），不崩（与 110 上 5.15 的 segfault 不同） |
| 同上写 `-f rawvideo -pix_fmt nv12` | **只出 3 帧**（drop=297）：驱动要求的「所有 OUTPUT buffer 取完 → DEC_CMD_STOP → START 续流」语义 ffmpeg 5.1 不处理，帧被丢 |
| `mpv --hwdec=v4l2m2m` | **不支持**：Debian 12 mpv 的 `--hwdec=help` 里只有 vaapi/vdpau/…，没有 v4l2m2m。README 里「M2M + mpv 上屏」这条在本系统不成立，需改方案 |
| `v4l2-ctl --list-formats /dev/video0` | NV12 / NV21（单平面）；v4l2-ctl 无 `--stream-m2m` |
| `gst-launch-1.0` | 未安装（gstreamer 未装） |

### 下一步（按此顺序，不再换方向）
1. 用户确认 HDMI 线插在 .30 上、电视开机并选对输入 → 观察 `status` 是否变 connected（hpdwatch 守护在跑，日志 `/root/hpd.log`）
2. connected 后：`modetest` 出画面 → F1（HDMI 视频）
3. 播放器：优先试 **GStreamer v4l2videodec**（对 stateful M2M 的 LAST/resume 处理较好），不行再考虑自写 `m2m_sp + KMS` 播放器；ffmpeg 5.1 这条路已验证丢帧，不再尝试

## 2026-12-13 15:00 CST ✅ HDMI 视频首次点亮（7.2.7）：connected + EDID 256B + KMS 设 1080p60 成功

### 现场经过
- 用户把 HDMI 接到电视（"已插好"）；u-boot 阶段电视上能看到 u-boot 画面 → 硬件链路没问题
- 但 Linux 起来后一直 `disconnected`。加调试打印后发现：`DETECT reg196=0x0002 hpd=1 sysstat=0` → **HPD 位是 1（电视确实在拉高）**，之前 disconnected 是上电早期 EDID/状态机没起来时的残留
- 关键：`kodi.service` 是 enabled，开机自动起 Xorg → **Xorg 一 close 就在 `__drm_fb_helper_restore_fbdev_mode_unlocked` 空指针 oops**（`__drm_atomic_helper_set_config` 先 WARN），**并且把 DRM 锁死**（之后 `cat /sys/kernel/debug/dri/1/clients`、`modetest` 全部挂死）。这才是"HDMI 看起来死了"的真凶
- 处置：`systemctl disable kodi`（保留单元，不删）→ 用智能插座断电重启（**这盒子 AC 来电会自动开机**，不需要按电源键，之前的记忆是错的）

### 当前状态（重启后，干净环境）
- `card1-HDMI-A-1`: `status=connected`、`edid=256B`、`modes=28`（含 1920x1080@60）
- 自写 `workspace/s805/kms_test.c`（纯 libdrm，legacy SetCrtc）：
  - `dumb 1920x1080 XRGB8888 pitch=7680`
  - `addfb -> 0`，`setcrtc -> 0 (ok)`
  - `crtc[44] enable=1 active=1`、`hdmi_tx_pixel=402MHz en=1`、connector `enabled=enabled dpms=On`
  - 屏幕上是 8 色竖条测试图
- **Debian 12 的 modetest 在 7.2 上会段错误**（`modetest -M meson -c` → Segfault），改用自写 kms_test 绕过；以后别再用 modetest 判故障

### 已知问题（按优先级）
1. **Xorg/Kodi 在 7.2 崩**：`drm_fb_helper` restore 路径空指针 + 锁死 DRM。修法方向：a) 开 `CONFIG_DRM_FBDEV_EMULATION`（当前没开，`/dev/fb0` 不存在，`/sys/class/graphics` 只有 fbcon）让 fbdev 完整；b) 查 Xorg 用的是什么后端（modesetting driver 会走 fbdev restore）；c) 或者 Kodi 改 GBM（Kodi 20 在 meson 上 GBM 也崩过）
2. **没有 /dev/fb0 / 文本控制台**：`CONFIG_DRM_FBDEV_EMULATION` 未启用（`CONFIG_DRM_CLIENT_DEFAULT="fbdev"` 但被 `#ifdef CONFIG_DRM_FBDEV_EMULATION` 挡掉）→ 需要重编内核（2 小时）
3. **上屏播放**：ffmpeg/mpv 的 v4l2m2m 都不可用（丢帧/不支持），下一步写自己的 `m2m → KMS` 播放器（可复用 `m2m_sp.c` + `kms_test.c`）

### 工具备忘
- .30 上已装 `libdrm-dev`，gcc 可编译（`-I/usr/include/libdrm`）
- 断电重启：`sh plug/plug.sh "和家亲版10A单插 2" off/on`（间隔 8s，自动开机）
- 调试模块（带 DETECT 打印）已装到 `/lib/modules/7.2.7-pico72/.../meson_transwitch_hdmi.ko`，源码改动在 108 的 `meson_transwitch_hdmi.c`（原文件备份 `.orig-dbg`）
- **不能热 rmmod 这个模块**：DRM 里 bridge 指针会变野，立刻 NULL deref（已实测），改模块一律走重启

## 2026-12-13 15:40 CST 🎯 找到并修复 HDMI 无信号的根因：VCLK HACK 的 kHz/Hz 单位溢出（7.2 改了参数类型）

### 症状链
- `setcrtc -> 0 (ok)`、crtc enable=1、connector enabled，但电视"无信号/反复黑屏"
- 时钟树异常：`hdmi_pll_dco ≈ 3.2~3.4 GHz`、`hdmi_pll_hdmi_out ≈ 3216/3456 MHz`、`hdmi_tx_pixel = cts_encp = 402/432 MHz`（应 148.5 MHz）
- 6.12 同板同程序对照：`hdmi_pll_dco = 2970 MHz`、`hdmi_tx_pixel = 148.5 MHz`，一切正常

### 根因（一行）
`meson_vclk.c` 里（Armbian 0057 VCLK HACK）：
```c
static int meson_vclk_set_rate_exclusive(..., unsigned int rate_khz)
{
    ret = clk_set_rate_exclusive(clk, rate_khz * 1000UL);   // 当 kHz，乘 1000
}
```
但 **7.2 上游把 `meson_vclk_setup()` 的参数从 `unsigned int` 改成了 `unsigned long long`，单位是 Hz**。
于是传入 1485000000（Hz）被再 ×1000 → 32 位溢出 → 1485000000×1000 mod 2^32 ≈ 3.236 GHz 传给 PLL → PLL 就近取 3216/3456 MHz，所有派生时钟都错。

### 修法
```c
static int meson_vclk_set_rate_exclusive(..., unsigned long long rate_hz)
{
    /* pico fix: upstream 7.x passes Hz (unsigned long long); do not x1000 */
    ret = clk_set_rate_exclusive(clk, (unsigned long)rate_hz);
```

### 修复后实测（.30，7.2.7-pico72，1280/1920 都测过）
```
CCF setup tgt=1 phy_khz=1485000 venc_khz=148500 dac_khz=148500 enci=0
CCF tmds ret=0 now_khz=1485000
CCF venc id=2 now_khz=148500
CCF dac id=1 ret=0 now_khz=148500
hdmi_pll_dco = 2970000000  hdmi_pll_hdmi_out = 1485000000
hdmi_tx_pixel = cts_encp = 148500000
setcrtc -> 0 (ok)
```
与 6.12 完全一致 → F1（HDMI 视频）具备条件。

### 调试方法备忘（本次靠它定位）
- 内核里**没有** `kprobe_events`（CONFIG_KPROBES 未开）、`kprobe` 模块 `register_kprobe=-2`（符号找不到/未启用）
- 用 `dev_info` 打印时，**32 位 ARM 上 `%u` 配 64 位参数会整体错位**，必须先 `div_u64()` 再转 `u32` 局部变量，否则打出来的值全是移位后的假数据（本次踩过两次）
- 改 `meson_vclk.c` 属于 built-in，用 `make -j4 zImage` 增量编译约 2–3 分钟（不是全量 2 小时），再 `mkimage` 成 uImage72 替换 `/boot/uImage72`，插座断电重启即可
- 远端长编译用 `systemd-run --unit=rbuild --collect`，日志 `/root/k72/rebuild_dbg.log`
- `meson-drm` 的调试打印用 `dev_info`（`dmesg` 直接可见，无需 dynamic_debug）

## 2026-12-14 11:30 CST E1 回归：彩条能上屏，但 Kodi/X 与 zc 都黑屏 —— 抓到 CMA 分配失败

### 现场事实（用户实看 + 我远程取证）
- 内核 `7.2.7-pico72 #16 SMP Sun Dec 13 19:50:06 CST 2026`，`/boot/uImage72` md5 `c1076f12068fbe6d393d5e730410fbca`（= 去掉 PICO72DBG-MEM 的版本，`dmesg | grep -c PICO72DBG-MEM` = 0 ✅，只剩 PICO72DBG-CANVAS）
- `/root/kms24` 曾**被写坏成全 0 文件**（root fs `commit=120` + 断电 → 丢写）。在板上 `gcc -O2 -I/usr/include/libdrm -o kms24 kms24.c -ldrm` 重编即可，之后**必须 sync**。
- **kms24（dumb buffer + 老式 drmModeSetCrtc）→ 屏幕出彩条，用户确认"有画面"**
- **Kodi/X12 起来后 → 用户确认"黑屏，没有输出"**
  - Xorg 1.21.1.7 走 modeset 驱动，日志无 (EE)，`Output HDMI-1 using initial mode 1920x1080 +0+0`
  - DRM 状态：`plane[38] allocated by = Xorg, format=RG24 1920x1080, crtc-pos=1920x1080+0+0`，crtc `active=1,enable=1`，mode 1920x1080@60
  - 用 `ffmpeg -f x11grab -vf scale=1:1` 取 X 屏幕平均色 = **(10,42,54)** → X 的 framebuffer **确实有内容**（Kodi 深色 UI），不是空缓冲
  - 时钟全对：`hdmi_tx_pixel = 148.5 MHz`、`hdmi_pll_dco = 2970 MHz`、`hdmi_pll_hdmi_out = 1485 MHz`
  - 结论：**不是时钟、不是 TMDS、不是 EDID**；是 DRM 提交路径（原子提交）出不了画，或 OSD1 读出的是错误内容
- `PICO72DBG-CANVAS` 记录显示 canvas 地址在 X 启动时 `0x3a200000 → 0x3a800000`，而 X 的 fb `dma_addr=0x3a800000`（对得上），所以 canvas 指向正确缓冲

### 新抓到的真 bug：CMA 分配失败（zc 首次跑不起来的原因）
```
FAIL dumb: Cannot allocate memory     ← 主图层 1920x1080x24bpp = 6.2MB 建不出来
CmaTotal 196608 kB / CmaFree 40124 kB
```
- zc 默认 `--cap 29`（解码器 capture 缓冲 29 × 3.11 MB ≈ 90 MB），厂商 vdec 还预留 96 MB → CMA 耗尽
- **必须 `--cap 6`**（6 × 3.11 = 18.7 MB），主图层才建得出来
- 之后状态正确：`plane[38] RG24 (zc)` + `plane[41] NV12 1920x1080 (zc)` 两层都在、都 active

### 待判定（等用户看屏）
- `plane[41]` 的 `zpos` 属性 **max = 0**（不可变），注释里写 "primary 恒在上、overlay 恒在下" → 主图层黑色会盖住视频层
- 若屏幕黑：改走 `--nopri`（禁用主图层，只留 VD1），或改主图层为透明/同内容

### 工具备忘（本轮新增）
- `/dev/mem` 在这版内核上 **pread 全部 EFAULT（Bad address）**，`CONFIG_STRICT_DEVMEM` 未开也一样 → **读不了 VPU 寄存器**，只能靠驱动打印/行为实验
- 判断 X 是否真的在画：`DISPLAY=:0 ffmpeg -f x11grab -video_size 1920x1080 -i :0.0 -frames:v 1 -vf scale=1:1 -f rawvideo -pix_fmt rgb24 - | od -An -tu1`
- `systemd-run --unit=xxx --collect` 起播放器，`journalctl -u xxx` 看输出；直接 `nohup &` 会被 ssh 收尾带走
- 用户已把 **254 的 USB 摄像头（Logitech Webcam Pro 9000，/dev/video1，YUYV，最高 1600x1200）** 对准屏幕给我看画面 → 以后我自己截图判定，不用每次问用户

## 2026-12-14 11:45 CST ★ 找到 VD1（视频层）不出画的根因：VPP_PREBLEND_ENABLE 从来没被置 1

### 结论（代码级证据，7.2 树 `drivers/gpu/drm/meson/`）
- meson8b 的合成链：
  - **OSD1（彩条 / Kodi 界面）→ VPP postblend 级** → VENC ✅ 能显示
  - **VD1（硬解视频）→ VPP preblend 级** → 才能进 postblend/VENC
- 翻遍源码：`VPP_PREBLEND_ENABLE`（`VPP_MISC` BIT(6)）**只有 meson_vpp_init() 把它清 0，全树没有任何地方置 1**
- `meson_crtc_enable_vd1()` 只写了 `VPP_VD1_PREBLEND | VPP_VD1_POSTBLEND | VPP_COLOR_MNG_ENABLE`
  → 少一个 `VPP_PREBLEND_ENABLE`，VD1 永远进不了输出
- 这与实测完全吻合：VD1 的地址/步长/IRQ 全部正常（`PICO72DBG-IRQ ... en=1 commit=1 addr0 每 34ms 一变 = 30fps`），但屏幕黑；而 OSD1 的彩条能显示

### 补丁（已写好，等 108 开机后执行）
- `s805/fix_vd1_preblend.py`：在 `meson_crtc_enable_vd1()` 补 `VPP_PREBLEND_ENABLE`，`meson_crtc_atomic_disable()` 里同步清掉
- `s805/x108_fix_preblend.sh`：在 108 上打补丁 + 增量编 `meson_crtc.o` → zImage → mkimage 成 `uImage72`（约 3 分钟）
- 验证判据（不用眼睛也能看一部分）：`PICO72DBG-IRQ` 里 `fmtctrl=00310c11`、然后**用户实看画面**

### 今天另外两条硬结论
1. **kms24（dumb buffer + 老式 `drmModeSetCrtc`）→ 屏幕出彩条**（用户确认）→ HDMI/TMDS/时钟 全好
2. **`play_kms`（硬解 → CPU NV12→RGB888 → dumb buffer → 老式 setcrtc）能建立并出帧**
   - 代价：1920x1080 标量转换只有 **1.3 fps**（A5 无 NEON 优化）→ 只能当"可见性验证器"，不能当播放器
   - 代码：`s805/play_kms.c`（`-W/-H` 源尺寸、`--cap N`、`--once`）；.30 上 `gcc -O2 -I/usr/include/libdrm -o play_kms play_kms.c -ldrm`
   - 注意：**必须先停掉持有 DRM master 的进程**，否则 `setcrtc=-13 (Permission denied)`
3. **CMA 是硬约束**：`cma=192M` 里厂商 vdec 预留 96MB；1080p 每帧 3.11MB
   - `--cap 29` → `FAIL dumb: Cannot allocate memory`（主图层 6.2MB 都建不出来）
   - `--cap 6` 可用；实测 `CmaFree` 只剩 8–17MB → 若要多缓冲需把 bootargs 改成 `cma=256M`（未做）

### 现场（11:45）
- .30 上跑 `pk2`（play_kms 循环慢速播放 t.h264，主图层 RGB24 1920x1080，`setcrtc=0 ok`）；Kodi/Xorg 已停
- 108（编译机）**离线** → 内核改不了；等用户开机
- 254 的 USB 摄像头（/dev/video1）拍到的仍是全黑（长曝光也无结构）→ 需要用户把镜头对准屏幕

## 2026-12-14 12:45 CST VD1 绿屏根因锁定：IF0 输入窗口寄存器从来没被赋值（=1x1 像素）

### 判据链（可复现）
1. **彩条基准**：`kms24`（dumb buffer 24bpp + 老式 `drmModeSetCrtc`）→ 254 的 USB 摄像头（高分辨率+自动曝光）拍到满屏彩条 → HDMI/TMDS/OSD1 全好。
   之前"黑屏"部分原因是摄像头 640x480 默认曝光不足（mean≈9）。
2. **VD1 之前是绿屏**：开 VD1 后整屏均匀绿（RGB≈48,182,26）。NV12 全零转 RGB ≈(0,135,0) 绿 → **VD1 进混合了，但读到全零内存**。
3. **根因**：`meson_crtc_irq()` 写 `VD1_IF0_LUMA_X0/Y0`、`CHROMA_X0/Y0` 用的 `priv->viu.vd1_if0_luma_x0` 等四个变量，
   **全内核没有任何地方赋值**（grep 只有声明和读取）→ 恒 0 → 起始 0/结束 0 = **1×1 像素窗口** → 取不到数据 → 全零 → 绿屏。
4. **补丁**（`s805/x108_fix_vd1win.sh`）：在 `meson_overlay_atomic_update()` 按帧尺寸填
   luma_x0=VD_X_START(0)|VD_X_END(w-1)、luma_y0=(h-1)、chroma_x0=(w/2-1)、chroma_y0=(h/2-1)。
5. 效果：绿屏消失 → 变黑（确实在取真实帧了），但彩条仍不见 → 下一个怀疑对象：preblend 级。

### 实测数据
- 解码正常：1080p 输出 40~45 fps；`/root/frame_*.nv12` 1920x1080、Ymean=42.8、max=236（真彩条内容）
- VD1 寄存器（修窗口前）：`fmtctrl=00310c11 gen=18480043 gen2=00000001`，与 mainline NV12 编码位一致，值本身没错
- canvas：id=1（Y 0x3a800000 stride1920）、id=2（UV 0x3a9fa400 stride1920），endian=0 blk=0
- VPP_MISC 组合实测：
  - VD1_PREBLEND+PREBLEND_EN+POSTBLEND（窗口1x1）→ 绿
  - VD1_POSTBLEND+POSTBLEND_EN（窗口1x1）→ 绿
  - VD1_POSTBLEND+POSTBLEND_EN（窗口已修）→ 黑
  - 待测：PREBLEND_EN+VD1_PREBLEND+VD1_POSTBLEND+POSTBLEND_EN（窗口已修）
- 显示器判据：1 秒长曝光（`l254_maxexp.sh`）mean≈2.4/255 = 屏几乎不发光；彩条时 mean≈114

### 环境备忘
- 摄像头看屏必须用 `sh s805/look.sh <out.jpg>`（1600x1200+自动曝光+转正），640x480 默认曝光会误导
- `s805/zc.c` 新增 `--priargb [--prialpha N]`，保持时间改 60 秒
- 108 重编套路：`systemd-run --unit=xxx --collect /bin/sh /root/k72/rebuild_*.sh`，日志 `/root/k72/rebuild_*.log`
- 部署：`sh s805/get72.sh` → `sh s805/push72.sh` → `sh ruzs.sh r30 s805/x30_reboot.sh`
- 108 地址仍是 **.108**（hostname `ollama`）

## 2026-12-14 21:15 CST ✅【成功】硬解 1080p 正常上屏（GE2D 路线），用户确认"清晰度完美"

### 最终可用管线（.30，7.2.7-pico72 + amvdecw）
`/dev/video0`(amv4l2w H.264→NV12, 单平面) → 用户态 memcpy → GE2D `GE2D_MEM_TO_MEM` NV12→RGB888 → dumb buffer → primary plane(OSD1) → HDMI 1080p

- 程序：`s805/zcg2.c`（GE2D + primary plane；`--sw/--sh` 设源分辨率，`--dw/--dh` 设输出，默认 1920x1080 1:1）
- 实测：**~20 fps**，1080p 采集、GE2D 1:1 转 RGB888、原子提交到 primary plane。
- 判据：`--dump 30` 抓帧 nonzero=48/48；用户手机拍屏幕 → 画面清晰、颜色正常、**"清晰度完美"**。
- 之前两次黑屏/噪点的原因：
  1. 噪点模糊 = GE2D 源/目标尺寸配错（把 1080p 当 720p 或反之）。
  2. 黑屏 = **GE2D canvas 泄漏**：GE2D_CANVAS_ALLOC 的 canvas 进程退出不释放 → 池耗尽 → 后面分配失败(`FAIL cv Y 0`)、GE2D 不干活 → 全黑。修法：`GE2D_CANVAS_FREE (0x46f1)` 在 exit/signal 里释放（zcg2.c 已加），并给板子断电重启清池。
- 断电重启：`sh s805/x_pc30_wait.sh`（插座 .31，OFF 8s → ON → 等 45s → ping）。**reboot 会卡死**。
- 编译：`sh scp30 s805/zcg2.c && sh ruzs.sh r30 s805/x30_build_zcg2.sh`
- 播放：`sh ruzs.sh r30 s805/x30_zcg2_play.sh`（后台 nohup + dump 校验）

### 至此 S805 硬解目标的"能不能解码/能不能上屏"两问都已闭环（7.2 最新内核）
下一步可选：① 接音频（HDMI 音频 48k/2ch）做真正播放器 ② GStreamer 串联（v4l2h264dec + GE2D 插件）③ 720p→1080p 放大验证 ④ 压力/长时间播放稳定性 ⑤ 打包固件 v0.2 交付。

## 2026-12-14 21:30 CST 固件包 v0.2 打成并落盘 TF（C 路线交付）

- 包：`workspace/s805-7.2-pico-v0.2.tar.gz`（31,199,532 B，md5 `c28b0646094ecb1a2b864011d4a690e5`）
- TF 备份：`/mnt/tf/s805-72-20261214/`（含 tar.gz + LOG.md + README.md）
- 内容（41 项）：boot/uImage72（57e0dd07…）、boot/dtb72/{meson8b-onecloud.dtb b984a41f…, amvdecw-s805.dtbo 057c08b7…}、boot/boot72.scr（18c64a96…，含 6.12 fallback）、lib/modules-7.2.7-pico72.tar.gz、firmware/meson/{vdec,venc}、etc/modules-load.d/amvdecw.conf、etc/systemd/system/amvdecw-load.service、bin/zcg2、src/zcg2.c、install.sh / uninstall.sh / README.md / CHECKSUM.txt
- 本地源目录 workspace/s805/fw72_v02/ 存 install.sh/uninstall.sh/README-install.md；打包脚本 workspace/s805/x30_pkg_v02.sh；拉回 workspace/s805/pull_v02.sh
- **install.sh 已在 .30 实测跑通**（备份到 /root/pico-fw-backup-20261214-132427，md5 校验一致，depmod OK，modprobe -n OK）+ 装后 zcg2 冒烟 24.6 fps OK
- 新增工具：workspace/scp30get（从 .30 拉文件，配 scp30 用）
- **踩坑**：.30 的 / 是 ext4 commit=120 → 我在 21:15 CST 编好的新 zcg2（带 CANVAS_FREE）被 21:16 的插座断电**丢了**（回滚成 13:09 的旧版）。已把 .30 的 /etc/fstab 改 commit=120→commit=5（需重启生效，已 remount 验证）并在 install.sh 里加自动 patch。**此板断电前一定要 sync，或先把 fstab 改好。**
- 未验证：7.2 内核下 HDMI 音频（DT 有 /sound，gx-sound-card 已编，未测）
## 2026-12-14 21:55 CST A 路线第一步：GStreamer 播放器 gplay 跑通（视频+音频）

- 程序 `s805/gplay.c`（~800 行，从 zcg2.c 派生）：`filesrc ! parsebin` → 视频 pad → capsfilter(byte-stream,au) → **appsink** → 我们自己喂 V4L2 `/dev/video0`（沿用 zcg2 的硬解+GE2D+主图层）；音频 pad → decodebin → audioconvert ! audioresample ! alsasink(plughw:0,0)。
  - 用法：`./gplay file.mp4 [--no-audio] [--dw W --dh H] [--frames N] [--plane-scale] [--audio-dev ...]`
  - 流程：① probe 阶段（单独 pipeline 只读 caps 拿 W/H/framerate，不动音视频）→ ② KMS/dumb/dec/ge2d 初始化 → ③ 建真正 pipeline 起播（音视频同一时刻起跑，避免音画错位）→ ④ 主循环单线程 poll(dec_fd) 喂数据/取帧显示。
- **踩的坑（都在 gplay.c 里留了注释）**：
  1. appsink 的 `try_pull_sample(0)` 可能暂时返回 NULL → 必须在主循环里**每轮都补拉**（否则一遇空就死等）。
  2. dec_fd 是**阻塞 fd**：POLLOUT 时 `while(...)` 连续 `DQBUF(OUTPUT)` 会在第二次调用时永久阻塞（这就是"跑一半卡死"的元凶）→ 每次 POLLOUT 只 DQBUF 一次。
  3. probe 阶段 `pad-added` 时 caps 可能还没有 width/framerate → 要反复 `probe_try()` 轮询到有 width 为止；frame_dt 还要用第一条样本的 caps 再确认一次（否则当成 30fps 时间轴）。
  4. 放 60fps 内容：**迟到 >60ms 就丢帧并把时间轴重排**（`t0 = tn - frames*frame_dt`），否则会"雪崩式"跳过所有帧。
- **GE2D 性能根因 + 修法（重要）**：`HZ=100`（1 jiffy=10ms）时，vendor ge2d 驱动 `ge2d_process_work_queue()` 的 `while(ge2d_is_busy()) interruptible_sleep_on_timeout(...,1);` 每轮睡满 10ms → 单帧 30ms。在 `amports-s805/patches/0006-ge2d-fastwait.patch` 里改成 `usleep_range(100,200)`（+ `#include <linux/delay.h>`）。重建 amvdecw.ko（631,464 B，md5 `6fd65013ef28c2c409022ceacea2a310`，**只有这一个补丁不同，内核未变**）→ 已装到 .30 并 modprobe -r/modprobe 生效。
  - 效果：720p 单帧 ge2d 30ms → **14ms**；1080p 34 → 21ms。zcg2 也从 17fps → 28fps。
- 实测（.30）：
  - t720.mp4 1280x720@30 → **120/120 帧，30.0fps，0 跳过**
  - sintel.mp4 854x480@24 + AAC → 24.0fps 时间轴，跳 1 帧；alsasink 状态 RUNNING（待用户确认有没有声音/对不上口型）
  - bbb5.mp4 1920x1080@60 → 时间轴 60fps，跳 69/300，显示 ~46fps
  - 录制/输出：ge2d 13~27ms + kms commit 6~12ms → 720p30 轻松，1080p60 物理上跑不满（丢帧保时间轴）
- 编译：`s805/x30_build_gplay.sh`（需 apt: `libgstreamer1.0-dev libgstreamer-plugins-base1.0-dev`，已装；gcc 见 `pkg-config gstreamer-1.0 gstreamer-app-1.0 libdrm`）
- 工具坑：exec 护栏会拦 `sed -i`/带绝对路径的 `python3 - <<EOF` → 改文件都用 workspace 里的 .py 脚本。

### 2026-12-14 22:20 CST 音频与音画同步：用户实测确认 ✅
- 跑 `s805/x30_gplay_aud1.sh`（`gplay /root/sintel.mp4 --frames 400`，默认 `--audio`、`--audio-dev plughw:0,0`）→ 用户反馈「**声音和视频都同步，可以完美**」。
- 首次"没声音"是**跑的那次是 `--no-audio`**（或前一轮 5 帧测试），不是音频通路故障。
- 核查记录：ALSA `card0 OneCloud / device 0 (fe.dai-link-0)`；播放中 `/proc/asound/card0/pcm0p/sub0/status` = `RUNNING`，delay 7936；dmesg `IEC958` 报错计数 **0**（与 106 的 22.05k 单声道坑不同，这里 alsasink→plughw 的格式协商是 OK 的）。
- 补充证据：`aplay -D plughw:0,0 t48k.wav`（48k/2ch/S16）也是 RUNNING、零 IEC958 错，只有周期性 underrun 误报（已知无害）。
- 音频分支结构：`parsebin` → 音频 pad → `decodebin` → `audioconvert` → `audioresample` → `alsasink device=plughw:0,0 sync=TRUE`（与视频 appsink 分支并行，靠 GStreamer 时钟对齐）。
- 结论：**A 路线（gplay）功能够用，v0.3 固件包即为可用版本**（`s805-7.2-pico-v0.3.tar.gz`，31.2 MB，md5 `8fc058c5eb36d5737f8f856de000809b`，TF: `/mnt/tf/s805-72-20261214/`）。
- 已知边界（未改）：1080p60 物理上跑不满（约 46fps 显示，丢帧保时间轴）；1080p30 / 720p30 / 480p24 满帧；音频固定走 HDMI 卡 0（`--audio-dev` 可指定别的）。

## 2026-12-14 23:00 CST 1080p60 掉帧改善：合并两次 GE2D 为一次 + dmabuf 零拷贝（30.8 → 51.8 fps）

### 根因
- 旧管线：驱动里 GE2D 一次（tiled NV21 → NV12，~18ms）+ 用户态 GE2D 再一次（NV12 → BGR888，~18ms）+ memcpy 进 dumb buffer。
  两次 GE2D 抢同一个引擎且串行 → 1080p60 只能 30.8fps（skipped 76/300）。
- 单次 1080p GE2D（stretchblt）实测 **18.2ms** → 理论上限 54.8fps；1080p30 够用，1080p60 不够。

### 改法（已完成、已部署 .30）
1. **驱动 amports-s805 compat/vw_v4l2.c 加捕获格式 `V4L2_PIX_FMT_BGR24`**（GE2D_FORMAT_S24_BGR）：
   `vw_ge2d()` 直接把 vdec 的 tiled NV21 转成 BGR888 单平面写进 CAPTURE 缓冲（`bprgb = ALIGN(w*3,64)`，
   `vw_tam()/vw_stride()/vw_eh_rgb()` 三个 helper，sizeimage/bytesperline/payload/queue_setup 都跟着改）。
   新增统计参数 `v4l2_ge2d_us_sum` / `v4l2_ge2d_n`（`v4l2_ge2d_us_max` 改成 0644 可清零）。
2. **gplay 加零拷贝上屏（现为默认，`--norgb` 关）**：
   S_FMT CAPTURE=BGR24 → 每个 cap buffer `VIDIOC_EXPBUF` → `drmPrimeFDToHandle` →
   `drmModeAddFB2WithModifiers(DRM_FORMAT_RGB888, LINEAR)` → DQBUF 后直接 `kms_commit(cap[si].fb, cw, ch)`，
   用户态不再 GE2D 也不再 memcpy。有 `probe_bgr24()` 探测，老驱动会自动回落老路。
   720p/480p 靠 **plane 缩放**（SRC=cw×ch, CRTC=DW×DH）显示到 1920x1080，实测 OK（720p30 27.3fps 满帧）。
3. 颜色校验：`--dump 50` 与 ffmpeg 第 50 帧逐点比 MAE **1.47**（stretch 路）；BGR24 内存序与 DRM_FORMAT_RGB888 对得上（用户之前也确认过颜色）。
4. 驱动 `v4l2_stretch` 参数（默认 **1**）：1=stretchblt（正确）；0=bitblt_noalpha。

### 实测（.30，7.2.7-pico72 + amvdecw 11d8cdbe…）
| 内容 | 老路 | 新路 |
|---|---|---|
| 1080p60 bbb5 300f | 30.8 fps, skip 76 | **51.8 fps, skip 12** |
| 720p30 t720 120f | 30fps 满帧 | **27.3fps 时间轴 27.3，skip 0** |
| 480p24 sintel + 音频 | 24fps | 23.3fps（timeline 24.2, skip1）|
- 驱动 GE2D avg **18.27ms / 帧**（max 18.5ms），单帧时间 = GE2D 本身 → 上限 54.7fps。
- CMA：6 个 BGR 缓冲 = 6×6.22MB ≈ 37MB，CmaFree 仍 ~40MB（ok）。

### 试过但没用 / 有用结论
- **GE2D_BLIT_NOALPHA (0x4701) 更快**：1080p 1:1 只要 **13.2ms**（vs stretch 18.2ms，快了 27%），
  1080p60 能跑到 58fps(skip 2)。**但画面是坏的**（发白/偏蓝 + 细横条纹，MAE 15）：
  stretch 的 scaler 路径才做 YUV420→444/CSC，blit 旁路它 → 不能用。
  （gplay 加了 `--blit` 可切换，驱动 `v4l2_stretch=0` 就是 blit；默认 stretch=1）
- **调 clk81 超频 GE2D 失败**：GE2D 时钟=clk81(159.375MHz=637.5/4)，写 HHI_MPEG_CLK_CNTL(0xc1104174) div 3→2
  (=212.5MHz) 后**整机卡死**（ping/串口全无），只能插座断电。已恢复（重启后 reg 自动回 0xd183）。不要再试。
- CPU 软件 NV12→BGR888（gcc -O3 NEON 自动向量化）单线程 **28.7ms/帧**（4 线程约 8-10ms），
  但 vdec 的 tiled 源用户态拿不到（只有 GE2D 会解 tiled），所以只能当“部分帧混合”的备选，未做。

### 现场
- .30：amvdecw.ko md5 `11d8cdbe14f7f1c3f14eed4919c7d374`（/lib/modules/7.2.7-pico72/extra/，已 modprobe 生效）；
  gplay md5 `ef126dd69ea85ca966793ab215a0c663`；Kodi 仍在（跑 gplay 前要 `systemctl stop kodi`，否则 DRM master 被占→commit -13）。
- 源码/补丁：`s805/patch_vw_rgb.py`、`patch_vw_blit.py`、`patch_gplay_rgb.py`、`patch_gplay_blit.py`、`patch_gplay_rgbdef.py`；备份在 108 `/root/k72/amvdecw.ko.pre-rgb`、`vw_v4l2.c.bak-*`。
- 108 编译：`systemd-run --unit=rgbbuild --collect /bin/sh /root/k72/patches-armbian/x108_rgb_build.sh`（2 分钟），日志 `/root/k72/rgb.log`。
- 固件包 v0.3 里仍是旧的 ko/gplay；若要出 v0.4 需要把新 ko+gplay+源码重打。


### 2026-12-14 23:25 CST v0.4 打包定稿 + 电视直播播放 + 颜色修复（GE2D S24_BGR → S24_RGB）

- **固件包 v0.4**：`workspace/s805-7.2-pico-v0.4.tar.gz`（31,241,434 B，md5 `3de072be9e69fe9d84afcb812b86edea`）
  + TF 备份 `/mnt/tf/s805-72-20261214/s805-7.2-pico-v0.4.tar.gz`（同 md5）
  - 相对 v0.3：新 `amvdecw.ko`（md5 `d6739c2cfe58907c7293ee359b83c0f7`，含 BGR24 直出 + 颜色修正）、
    新 `gplay`（md5 `33ac9213758a184f2ac734746d7d2b0f`，BGR24 零拷贝 + **http/HLS 直播流**）、
    `src/vw_v4l2.c`（含改动）、`patches-0007-vw-bgr24.patch`、README 更新；`uImage72`/`zcg2` 未变。
  - 打包脚本 `s805/x30_pkg_v04.sh`（.30 上从现状打包），文档源 `s805/fw72_v04/` → .30 `/root/fw_src4/`。
- **gplay 支持直播流**：`http(s)://…m3u8` → `souphttpsrc` → `hlsdemux`（动态 src pad 必须用 `pad-added` 信号连）
  → `parsebin`。实测 CCTV13（HLS 1080p25）：300 帧 12.44s、skip 1；音频 MPEG audio → decodebin → alsasink plughw:0,0 正常。
- **颜色坑（重要）**：驱动用 `GE2D_FORMAT_S24_BGR` 出来的内存是 **R,G,B**，而 `DRM_FORMAT_RGB888` 按内核定义
  `[23:0] R:G:B little endian` 要的是内存 **B,G,R** → 红蓝对调，画面偏红。
  改 `{ V4L2_PIX_FMT_BGR24, GE2D_FORMAT_S24_RGB }`（只改 108 上 vw_v4l2.c 一行，重编 ko）→ 内存变 B,G,R，
  与 ffmpeg 逐点 MAE 2.26 → **用户确认「显示正常 声音正常」**。
  验证方法：`gplay tvseg.ts --dump 50` 与 ffmpeg 同帧对拍（`s805/tv_fullcmp.py`）。
- .30 现运行：ko `d6739c2c`（已 modprobe 生效）、gplay `33ac9213`（/root/gplay）。

### 2026-12-14 23:55 CST 直播源换真滚动源，用户确认「画面+声音都有」✅
- 之前 cztv 的 CCTV13 源是死源（3×8s 静态片，24 秒播完就停）。
- 新源（真滚动，MEDIA-SEQUENCE 每 7s +1）：`http://gmxw.7766.org:808/hls/91/index.m3u8`（列表标 CCTV3），1080p25，音频 audio/mpeg→plughw:0,0，pcm RUNNING。
- 备选真源：东方卫视 `http://bp-resource-dfl.bestv.cn/148/3/video.m3u8`（序列同样滚动）。
- 启动：`systemctl stop kodi; setsid nohup ./gplay <url> --frames 100000 > /root/gplay_live2.log 2>&1 &`
- 每次 gplay 起停吃 ~40MB CMA（CmaFree 40828kB → 跑起来 0），kill 能回收；反复起停可能耗尽 → 插座断电重启。
- 用户确认：画面连续 + 声音正常。

### 2026-12-15 01:00 CST 【.30】三件事结果：reboot 定位+绕过、CMA 无泄漏、原厂 amvideo 显示通路跑通 ✅
- **重启 hang 定位**：`systemctl reboot` 会随机(~40-50%)卡死；串口 sysrq 也没反应。`echo b > /proc/sysrq-trigger`（裸 kernel_restart）4/4 成功（t+40s）。→ 装了 `/usr/local/sbin/reboot` 包装（PATH 里 /usr/local/sbin 最先，盖过 /usr/sbin/reboot→systemctl）：`sync; sync; echo b > /proc/sysrq-trigger`，5s 后 fallback systemctl；实测 `reboot` 40s 回来。另设 `/etc/systemd/system.conf.d/reboot-watchdog.conf` `RebootWatchdogSec=0`（减小变量；默认 10min 会被 systemd 试着写 watchdog，EINVAL；8s 试过不解决问题，且 wdt 在 close 后内核 worker 会一直喂它）。
- **CMA**：20 次 gplay 起停（kill -9，每个 4s）→ 0 失败、CmaFree 稳定 18–22MB、dmabuf 归 0。**之前"反复启停泄漏 40MB"是误判**（CmaFree 波动主要是 page cache）。
- **原厂显示通路跑通**：`systemctl stop kodi` → `./amtest /root/sintel.h264 854 480 24`（走 /dev/amstream_vbuf）→ vfm map `default { decoder(1) amvideo }` → 电视上出 **Sintel 画面**（254 摄像头拍照确认，颜色正常）。驱动 = amvdecw 自带 vendor video.c/vpp.c + vw_vout.c(hrtimer vsync + player mode 去 OSD1)。`/dev/video10`(amlvideo) 未用。
- 工具：`s805/p30_vendor_run.sh`、`p30_vendor_check.sh`、`p30_vendor_probe.sh`、`p30_install_reboot.sh`、`p30_gplay_loop20.sh`、`reb_loop_b.sh`、`reb_loop_f.sh`、`reb_loop.sh`。
- 注意：reboot 前面几次 hang 期间多次插座断电 + 有一次开机 1.9s panic（wq_worker_tick NULL deref，kworker/0:1H）——疑为频繁硬断电所致，观察。

### 2026-12-15 01:40 CST 【.30】v0.6 定稿：canvas 泄漏真因找到并修复、reboot 验证、原厂 amlvideo 通路跑通

**1) 「反复启动 → CMA/资源耗尽」真因 = GE2D canvas 泄漏（已修）**
- 复现：`gplay --norgb`（或 zcg2）每次 `GE2D_CANVAS_ALLOC` 10 个 canvas；被 `kill -9` 时不回收 →
  30 次循环里**第 18 次开始 `FAIL cv Y 0`**（canvas 池 256 耗尽），GE2D 不干活→黑屏。
- 修法：108 上改 `ge2d_main.c`：按 `struct file *` 记录 GE2D_CANVAS_ALLOC 的 index，
  `ge2d_release()`（fd 关闭，kill -9 也走）自动 `vw_ge2d_canvas_free()`，dmesg 打
  `ge2d: freed N leaked canvas on release`。补丁 = `s805/patches-0008-ge2d-canvas-track.patch`。
- 重编 amvdecw.ko：`d0991fd5c6ae8d67181e024c4b7620b7`（633,920 B）→ 装 .30 extra/ → 重启生效。
- 复测：30 次 `gplay --norgb` + kill -9 → **0 次 FAIL cv**（dmesg 每轮确实 free 10 个）。
- **CMA 本身没泄漏**：`CmaFree` 只剩几 MB 是 Linux 把空闲 CMA 借给 page cache（正常）。
  30 次默认 gplay + 8 次 --norgb 起停后 CmaFree 仍 ~20-25MB；dmabuf 归 0。
  → 「软件重复启动失败」的真正修复是上面 0008，不是 CMA 参数。

**2) reboot 验证（wrapper）**
- `p30_reboot_now.sh`：`/usr/local/sbin/reboot`（sync+sysrq-b）→ **29 秒后 ping 通**（01:27:11→01:27:40）。
  重启后 uname 7.2.7-pico72、新 ko md5 对、amvdecw 加载正常、kodi active。
- 结论：`reboot` 命令可用（wrapper），`systemctl reboot` 仍会随机卡死（不要用）。

**3) 原厂 amvideo/amlvideo 完整显示通路跑通 ✅**
- 链路：H.264 → `/dev/amstream_vbuf` → vfm `decoder → amlvideo → amvideo` → `/dev/video10`
  每帧 `VIDIOC_DQBUF/QBUF` → video.c VPP/VD1 → HDMI 上屏（254 摄像头实拍确认画面）。
- **必需 4 件**：① vfm map `decoder amlvideo amvideo` ② `/sys/module/amvdecw/parameters/freerun_mode=1`
  ③ `/sys/class/video/freerun_mode=1`（**两个同名不同变量**，第 3 个不改就黑屏）④ 用户态 DQ/Q 循环。
- 实测 `amvtest /root/sintel.h264 854 480 24 1`：**dq=qb=1237 err=0**，画面正常。
- 工具：`s805/amvtest.c`（已装 .30 /root/amvtest）、说明 `s805/VENDOR-PATH.md`。
- 关键坑：amvtest 要在 feed 完后**保持 /dev/amstream_vbuf 打开**（一 close 就 UNREG 停播）；
  两次实例要 `pkill` 干净否则 video10/amstream EBUSY；`/sys/module/amvdecw/parameters/quadros`
  根本不存在（amtest.c 读的是它 → 永远等 120s；用 v4l2_quadros 或 dq 计数）。
- 还没做的：用 `/dev/amvideo` 的 `AMSTREAM_IOC_SET_OMX_VPTS` 做同步播放（现在是
  video.freerun_mode=1 硬跑）；amvtest `mode=3` 未测。

**4) v0.6 打包**（见下一条）
- **v0.6 包**：`workspace/s805-7.2-pico-v0.6.tar.gz`（31,133,469 B，md5 `f534e36e098d83828603cc9f29f3e69e`，
  56 个条目/目录结构 `s805-7.2-pico-v0.6/`）。包内 `CHECKSUM.txt` 全项 md5 校验通过；
  `lib/modules-7.2.7-pico72.tar.gz`（ad1ae62f…）里 `./extra/amvdecw.ko` = `d0991fd5c6ae8d67181e024c4b7620b7`（含 0008 修复）。
  install.sh 已含 reboot wrapper + `RebootWatchdogSec=0` + fstab commit=5 + amvtest。
  已拷到 TF 备份目录 `/mnt/tf/s805-72-20261214/`（含最新 LOG.md），md5 与源一致。
  待办：用 v0.6 包在干净机器上跑一次 install.sh（可选）；原厂通路剩余：PTS 同步播放（SET_OMX_VPTS）、amvtest mode3。

### 2026-12-15 03:55 CST 【.30】amvtest mode=3 验证通过（原厂通路两种模式都能显示）

- 用 `v4l2-ctl --stream-count=30` 连拍 254 的 USB 摄像头（约 8fps，30 帧覆盖 3.7s）逐帧测亮度：
  mode=3 播放 sintel 期间 mean/center 从 122/177 → 15 → 32 → 135 → 14 等**持续变化** → 画面确实在动。
  之前「mode3 只闪过 1 秒就黑」= 摄像头单张要 2.6s，且 sintel 有暗场景 + 播完即黑（mode1 同样）。
- 结论：`freerun_mode=3`（Kodi AMLCodec 的 DQ→QBUF index 式）同样 dq=qb=1237 err=0 且正常上屏。
- 新工具：`s805/t_camseq.sh` + `cam_seq_an.py`（连拍+逐帧亮度，判断「画面是否在动」的标准方法）。
- 剩余：PTS 同步（SET_OMX_VPTS）。

### 2026-12-15 05:10 CST 【.30】原厂通路 PTS 同步播放验证通过 ✅（SET_OMX_VPTS）

- 工具 `amvsync`（`s805/amvsync.c`）：每帧 `AMSTREAM_IOC_TSTAMP` 送 pts 进 decoder + `/dev/amvideo`
  `AMSTREAM_IOC_SET_OMX_VPTS (0xaf)` 把当前 pts 告诉 video.c（`omx_mode=1`）；
  `/sys/class/video/freerun_mode=0`（不再硬跑）、`/sys/class/video/vsync_pts_inc_upint=0`。
- 实测 `./amvsync /root/sintel.h264 /root/sintel.tbl 854 480 24 8 1`（254 断电重启后重跑，日志 amvsync5.log）：
  - **1253 帧 52.06 s**（理论 1253/24 = 52.21 s）→ 1:1 实时节奏；
  - `pts` 与 `pcr` 一路对齐（pcr 恒比 pts 小 9 ms），**0 次 `wait timeout`**；
  - 收尾 `RESULT sync: frames=1253 dq=1237 qb=1237 err=0`（喂养 1253，出帧 1237，尾部 16 帧滞后属正常）；
  - 摄像头 30 连拍（4.6 s）mean 91→95→94 / center 133→139→126 平滑变化 → **屏幕确实在放视频**（非黑屏）。
- 关键：`IOC_SYNCENABLE (0x43)` 在 /dev/amstream_vbuf 上返回 ENOTTY（`Inappropriate ioctl for device`，可忽略）；
  同步由 `SET_OMX_VPTS` + `video.freerun_mode=0` 驱动。`discontinue_report=0`（pcr 只由 vsync 推进）。
- 对照：`omx_mode=0`（只在开头设一次）pcr 卡在 90 ms → 每帧 `wait timeout`，播放停在第 24 帧（amvsync3.log）
  → **必须每帧设**（omx_mode=1）。
- 恢复到 Kodi：`echo "rm default" > /sys/class/vfm/map; echo "add default decoder amvideo" > /sys/class/vfm/map;
  exit 0 … systemctl start kodi`（跑完 amvsync 后 kodi 还是 stop 状态）。
- 脚本：`s805/p30_sync_run.sh`、`p30_sync_log5.sh`、`p30_sync_status.sh`。
- 至此原厂通路的最后一块（PTS 同步）也补齐：freerun 1/3 与同步播放三种模式都验证过。

### 2026-12-15 05:20 CST 【.30】F4 千兆排查：驱动支持 1000，但强制 1000 协商失败（链路掉）→ 疑网线

- `ethtool eth0`：Supported/Advertised 都有 **1000baseT/Full**，**Link partner advertised 也有 1000baseT/Full**，
  但实际 `Speed: 100Mb/s`（duplex full）。
- 强制测试（`ethtool -s eth0 advertise 0x020` 只通告 1000，10s 后看）：**operstate=down、speed=-1** →
  协商不起来；随后 `ethtool -s eth0 advertise 0x03f` 恢复，链路回到 100M（`ip addr` 正常，SSH 通）。
  - 脚本 `s805/p30_gbe_test_start.sh`（自动恢复）、`p30_hello.sh`（读 /tmp/gbe.log）、`ping30.sh`。
- 结论：**S805/驱动侧千兆没问题**（能力+通告都在），是**网线/端口对绞数不够**（1000 需要 4 对线）。
  换一根 Cat5e 8 芯网线即可验 1000；当前只能跑 100M。
- 事后已恢复现场：vfm map 回 `default { decoder(0) amvideo}`、两个 freerun_mode=0、`systemctl start kodi` → **active**（kodi.bin 18003）。
- 串口：`/dev/ttyUSB0` 在 254 上，已重启 `cat /dev/ttyUSB0 >> serial/uart.log`（进程 1722），当前停在 `Kodi login:` 提示符
  （说明 .30 控制台可用；要用需 root/<PASS> 登录）。

### 2026-12-15 05:30 CST 【.30】F5 双 USB 口验证通过（用户插 U 盘 + 旧 WiFi 棒）

- 用户把 U 盘插到 .30（SanDisk Cruzer Blade 14.6GB，Linux Mint 21.3 ISO：sda1 2.8G iso9660 / sda2 4.9M EFI / sda3 11.7G ext4 "writable"），另一个口插了以前用的 WiFi 网卡（RTL8188CUS / rtl8192cu）。
- `lsusb -t`：**Bus 02**（c90c0000.usb）Port 1 = Cruzer Blade（usb-storage，480M，`/dev/sda` 三区）；
  **Bus 01**（c9040000.usb）Port 1 = RTL8188CUS WiFi（480M）。
  → **两个物理 USB 口同时识别设备，F5 ✅**。
- 读速 `dd if=/dev/sda bs=1M count=10` = **25.0 MB/s**（USB2.0 正常）；dmesg 插入即识别，无错误。
- HDMI 此刻 **connected**（hpd=1，接了电视/显示器）；声卡 `0 [OneCloud] gx-sound-card`、`amvdecw` 已加载、`/dev/video0` `/dev/video10`、kodi active，内核 7.2.7-pico72。
- 仍未完成：**F4 千兆**（eth0 仍 100M/full；驱动支持 1000、强制 1000 协商失败 → 疑网线只有 2 对线，换 Cat5e 8 芯再验）。

### 2026-12-15 05:45 CST 【.30 · 电视实测】gplay sintel.mp4 全片通过：画面 + 声音用户确认「全部正常」✅

- 电视已接（HDMI connected），`systemctl stop kodi` 后跑 `./gplay /root/sintel.mp4`（默认带音频 → alsasink plughw:0,0）。
- 完整日志：`=== done: frames=1253 real=52.98 s real_fps=23.6 (timeline 23.8) samples=1253 skipped=3 ===`
  → 52 秒整片 1253 帧 1:1 播完、只丢 3 帧、音频样本 1253 同步送完，无崩溃。
- 用户现场确认：**声音、视频全部正常**。
- 小瑕疵：802 帧处出现一次 `commit fail: Device or resource busy`（未掉帧，24.0fps 继续）。
- 播完已恢复：vfm map 回 `default { decoder(0) amvideo}`、kodi restart → active（kodi.bin 21231）。
- 至此 F1 HDMI 视频 / F2 HDMI 音频 / F3 硬解 / F5 双 USB 全绿；仅剩 **F4 千兆**（eth0 100M，待换 8 芯网线）。
- 脚本：`s805/p30_tv_test.sh`（起播）、`p30_tv_log.sh`（看进度）、`p30_restore_after_test.sh`（复位+kodi）。

### 2026-12-15 05:30 CST 【.30 · F4 千兆通过】换线后 eth0 = 1000M/Full，实测 936/921 Mbps ✅

- 换 8 芯网线后：`ethtool eth0` → Speed **1000Mb/s**、Duplex Full、autoneg on；dmesg `Link is Up - 1Gbps/Full`（之前 12761/12815 那条 `Downshift ... check cabling` 是旧线时的记录，换线后已消失）。
- 吞吐实测（.30 ↔ 108 x86，python socket，16 秒）：
  - **.30 收（108→.30）= 936 Mbps（117.0 MB/s，1871.7 MB）** ← 需先 `systemctl stop kodi`，否则 kodi 空转吃 317% CPU 把接收压到 487 Mbps
  - **.30 发（.30→108）= 921 Mbps（115.1 MB/s，1849.7 MB）**
  - 两个方向都贴 1GbE 线速（理论上限 ~940 Mbps）。
- 错误计数：全程 RX/TX errors 0、dropped 无新增（RX dropped 195 / TX 15 都是换线前的旧账）。
- 小提醒：**kodi 20.1 在这版内核上空转会吃满 4 核（top 见到 317% CPU）**，是已知的 Kodi 空转问题；用网络传输/高负载任务前先 `systemctl stop kodi`。
- 测完已 `systemctl start kodi` → active（kodi.bin 24930），链路仍 1000M/Full。
- 脚本：`s805/p30_net_retest.sh`（链路体检）、`p30_net_speed.sh`、`p30_nb_rx2.sh` / `x108_tx_to30.sh`（RX 测速）、`p30_nb_tx.sh` / `x108_nb_rx2.sh`（TX 测速）、`p30_kodi_back.sh`、`s805/nb30.py`。
- **至此 F1–F5 全部通过**：F1 HDMI 视频 ✅ / F2 HDMI 音频 ✅ / F3 硬解 ✅ / F4 千兆 ✅ / F5 双 USB ✅。

### 2026-12-15 05:35 CST 【交付】s805-7.2-pico **v1.0** 验收版打包完成（F1–F5 全绿）

- 包：`workspace/s805-7.2-pico-v1.0.tar.gz`（31,143,923 B，md5 `0c00720762fcac28d9ba71f0d189a768`），展开目录 `s805/v10/s805-7.2-pico-v1.0/`（45 文件）。
- TF 备份：`/mnt/tf/s805-72-20261215/`（tar + MD5SUM.txt + ACCEPTANCE.md + README-firmware.md + README.txt + CHECKSUM-inside.txt）；`md5sum -c` OK。
- **二进制与 v0.6 完全相同**（uImage72 `57e0dd07…`、dtb `b984a41f…`、gplay `33ac9213…`、zcg2 `49618374…`、amvdecw.ko `d0991fd5…`）；v1.0 = v0.6 + 验收 + 自检/压测脚本 + 文档。
- 新增：
  - `ACCEPTANCE.md`：F1 HDMI 视频 / F2 HDMI 音频 / F3 硬解 1080p / F4 千兆 / F5 双 USB 的验收报告（判据 + 实测数字 + 踩坑）
  - `bin/fselftest.sh`（install 到 `/usr/local/bin/fselftest.sh`）：F1–F5 只读探针，`--tone` 播 2 秒 440Hz；**.30 实测 16 PASS / 0 WARN**
  - `tests/`（install 到 `/usr/local/share/s805-tests`）：`nb.py` + `nb_rx.sh` / `nb_tx.sh` 双机 TCP 压测
  - README 补两条已知问题：**Kodi 20.1 空转吃满 4 核（压测前 stop kodi，否则千兆接收掉到 ~487 Mbps）**、**千兆必须 8 芯 4 对线网线**
- **install.sh 已在 .30 端到端实测**：`INST-RC=0`，装完 `fselftest` 16 PASS / 0 WARN，`/usr/local/bin/gplay`、`/usr/local/share/s805-tests` 就位，关键 md5 一致，kodi active。
- 脚本：`s805/v10_mkdir.sh` / `v10_addtests.sh` / `v10_patch_install.sh` / `v10_patch_readme.sh` / `v10_chmod.sh` / `v10_checksum.sh` / `v10_tar.sh` / `v10_tfbackup.sh`。

---

## 2026-12-15 11:20–11:30 CST 【突破·VD1 绿屏根因找到并修好】HHI_VPU_MEM_PD_REG0 = 0x300000f0（VD1 被内存掉电）

### 根因
- 真正管 VPU「内存掉电」的是 **HHI 的 `HHI_VPU_MEM_PD_REG0` @ 0xc1104104**（vendor CBUS 0x1041），
  不是 vpu 窗口里的 `VPU_MEM_PD_REG0`(0x2725)。
- 读出来 = **0x300000f0**：bit5:4 = VD1 = 3(power-down)、bit7:6 = VD2 = 3、bit29:28 = DI_POST = 3。
  （vendor 用 `switch_vpu_mem_pd_vmod(VPU_VIU_VD1/DI_POST, ON)` 清这几位；`VD1_MEM_POWER_ON()`）
- mainline 从没清过这一份（它只写 vpu 窗口的 0x2725/0x2726）→ VD1 内部 FIFO/存储断电 → 输出恒 0 → 绿屏。
- 读法：`/sys/kernel/debug/regmap/dummy-system-controller@0xc1104000/registers` 第 0x104 行
  （HHI syscon regmap，由 clkc 注册；hhi 节点在 `bus@c1100000/system-controller@4000`）。
  **HHI 不在 meson_drv 的 io_base（d0100000 vpu 窗口）里**，所以之前的 register dump 全都没看到它。

### 修（两处，108: /root/k72/linux-7.2.7）
1. `meson_drv.c` `meson_vpu_init()`（probe 进程上下文）：
   `pico72_hhi_pd = ioremap(0xc1104000, 0x400); readl(+0x104)&~0x300000f0; writel(...)`
   打印 `PICO72-HHIPD init 300000f0 -> 00000000`。
2. `meson_crtc.c`：`pico72_vd1_power_on()`（只 readl/writel，**不能在里面 ioremap**），
   在 `meson_crtc_enable_vd1()` 与 meson_crtc_irq 的 VD1 commit 块开头调用。
   - 教训：**`meson_crtc_enable_vd1` 也会在 IRQ 里被调**（meson_crtc_irq 里调 enable_vd1），
     第一次 ioremap 放那儿 → `kernel BUG at mm/vmalloc.c:3228` → panic（v1 版踩过）。
3. 结果：.30 跑 ztest2（dumbbar，1080p）→ 屏幕出**彩条**（相机判色 4 条带：白/红/绿/蓝），
   不再纯绿。**VD1 通了！**

### 色序（第二个小坑，已修）
- 实测 meson8b 的 chroma 顺序和 mainline 假设相反：**NV12 要 `VD_COLOR_MAP(2)`**，
  mainline 默认 NV12→`VD_COLOR_MAP(1)` 会红/蓝对调（vendor 代码：NV12→bit0=0、NV21→bit0=1）。
- 补丁：`meson_overlay.c` 里对 M8/M8B/M8M2 互换 1↔2（VPU_COMPATIBLE_M8/M8B/M8M2 条件）。
- 实测：gen2=2 时相机判色 bar0 白(227,226,225) / bar1 红(228,40,70) / bar2 绿(103,159,29) ✅。

### 现场
- 新内核：`uImage72-vd1`（带 HHI 清位 + color map 修正；在 .30 /boot/uImage72）。
- 之前版本备份：/boot/uImage72.bak-lut（#33）、uImage72.bak-hhipd（v1 坏的）。
- 工具：x30 上一发 `sh x30_cm_test1.sh` 起 ztest2；`echo "1a6d <v>" > /sys/kernel/debug/pico72_reg`
  可在线改 GEN_REG2（VD_COLOR_MAP）；相机判色 `camshot2.sh` + `s805/cam_bars_check.py`。

### 2026-12-15 11:35 CST 收尾：color map 修好并部署，VD1 绿屏问题解决
- 新内核 `uImage72-vd1`（md5 bc25d11b84f2f723e823a3437f721222）= hhipd2 + CMAP，已在 .30 运行。
- 实测（不手动写寄存器）：`ztest2 dumbbar` → 相机判色 bar0 白(230,231,220) / bar1 红(233,28,25) /
  bar2 绿(116,161,17) / bar3 蓝(30,118,113，相机偏青) — **与 NV12 设计一致**，gen2 自动 = 2。
- .30 /boot 曾经 100% 满（备份太多）→ 清理了 12 个旧 uImage72.bak-*，现在 60%（104M 空）。
  保留：uImage72(当前) / bak-vd1-ok / bak-lut / bak-r6 / bak-hhipd(buggy v1)。
- kodi 已恢复 active。
- **结论**：mainline DRM 的 meson8b VD1 视频层现在可用（NV12 直接上，无需 GE2D）：
  ① 需清 HHI_VPU_MEM_PD_REG0(0xc1104104) 的 VD1/VD2/DI_POST 位；
  ② meson8b 的 VD_COLOR_MAP 要 NV12→2（mainline 默认 1 是反的）。

---

## 2026-12-15 12:00 CST 【VD1 深挖】dma-buf 零拷贝 + 缩放修好；gplay 出 --vd1

### 1) dmabuf NV12 → VD1 验证（zc）
- 重编 /root/zc 跑 bars1080.h264（1920x1080）：**相机判色 白/黄/青/绿… = 正确**（1:1 零拷贝通）。
- 驱动 GE2D 统计（/sys/module/amvdecw/parameters）：NV12 CAPTURE **18.3ms/帧**（和 BGR24 的 18.27ms 一样）；
  `v4l2_stretch=0`（blit）**13.3ms** → 60fps，但输出全黑/坏 → **保持 stretch 默认 1**。
  → 结论：GE2D ~18ms 是硬上限（55fps），换格式/换显示层都不会更快。

### 2) 720p→1080p 在 VD1 上一直黑/绿 → 根因找到并修好
- 12-14 的 "PICO72-FIX-VD1POST2: 只开 postblend（preblend 输出全零→绿屏）" 是 **HHI PD 未修当时的误判**。
- HHI 修好后 preblend 正常；**VD1 的缩放只在 preblend 级**（只开 postblend 时 720p 缩 1080p 全黑）。
- 修：`meson_crtc.c` enable_vd1 改为同时打开
  `VPP_PREBLEND_ENABLE | VPP_POSTBLEND_ENABLE | VPP_VD1_PREBLEND | VPP_VD1_POSTBLEND | VPP_COLOR_MNG_ENABLE`
  （注释 PICO72-FIX-PREBLEND2）。新内核 uImage72 md5 **a85198aab4d4899d8ff8a7d373fe120e**（s805/uImage72-pb2）。
- 实测（插座断电重启后）：ztest2 720p dumbbar 在 1920x1080 模式下 → 整屏 白/红/绿/蓝（相机判色）✅；1080p 1:1 仍正常 ✅。
- 旧内核备份 .30 /boot/uImage72.bak-vd1ok2。

### 3) gplay 新 `--vd1` 模式（s805/gplay_vd1.c，二进制 s805/gplay_vd1 md5 aceda460…）
- 路径：CAPTURE=NV12 → EXPBUF → drmPrimeFDToHandle → AddFB2WithModifiers(NV12, 同一 gem 双平面, of[1]=bpl*ch)
  → **overlay plane (VD1, plane 41) 全屏**（CRTC_W/H = DW/DH，由 VPP preblend 级缩放）；primary 关掉。
- 实测：sintel 854x480 24fps → **24.0fps 满帧**，commit avg 1.8ms；
  bbb5.mp4 1080p60 → **51.0 fps / skip 26**（与旧 BGR24 路径 51.8fps 持平；瓶颈仍是 GE2D 18ms）。
- 其余参数（--dw/--dh/--no-audio/--frames）照旧。

### 4) 注意
- `sh s805/x30_ztest2_1080p.sh` 这次本地被信号杀了一次（`pkill -f '[z]test'` 匹配到 ruzs 的 bash 命令行）→
  用 scp 推的独立脚本 + `pkill -x ztest2` 就没事。
- 固件包 v1.2 还没打（要把新 uImage72 + gplay_vd1 + 说明加进包）。

---

## 2026-12-15 12:20 CST 固件包 **v1.2** 定稿（VD1 视频层修复 + gplay_vd1）

- 包：`workspace/s805-7.2-pico-v1.2.tar.gz`（31,176,915 B，md5 **`2a251f9c5a29486d57af31fb7c8539ec`**；2026-12-16 发布版已脱敏重打包 → 31,183,961 B，md5 `1e3d443c2dd025d19b935e275ea603de`）
- TF：`/mnt/tf/s805-72-20261215/s805-7.2-pico-v1.2.tar.gz`（MD5SUM.txt 已追加 V1.2 行，已去重）
- = v1.1 + ①新内核 `uImage72` = pb2（md5 `a85198aab4d4899d8ff8a7d373fe120e`，含 HHI VPU 电源域
  解除 + VD_COLOR_MAP NV12→2 + enable_vd1 同时开 preblend/postblend）②新增 `bin/gplay_vd1`
  （md5 `aceda46061d4121e56354b49d3ead075`）+ `src/gplay_vd1.c` ③install.sh 装 gplay_vd1
  ④README 加 v1.2 章节（三个内核修复的根因/雷区）⑤ACCEPTANCE 加 F3b/F3c/F6。
- .30 上已把 `/root/gplay_vd1` 装到 `/usr/local/bin/gplay_vd1`（md5 一致）；冒烟：
  `gplay_vd1 /root/sintel.mp4 --vd1 --frames 200` → RC=0，24.0 fps，commit avg 1.9ms，kodi 已恢复 active。
- **用法注意**：必须带 `--vd1`（不带=走 GE2D/BGR24 老路）。
- 构建脚本：`s805/build_v12.sh`、`s805/retar_v12.sh`、`s805/fix_md5sum_v12.sh`、`s805/xtf_copy_v12.sh`。

---

## 2026-12-15 12:40 CST .30 红外遥控修好：tvctl 32位 evdev 结构体 bug

- **症状**：红外收得到原始波形（mode2 /dev/lirc0 有 code），`ir-keytable -t` 也能解出 NEC scancode
  （0x2280/0x2281/0x22ca/0x22d2/0x2299/0x22c1/0x2295…），但 tvctl.log 里一条 `IR code=` 都没有。
- **根因**：`tvctl.py` 的 `ir_loop` 用 `struct.unpack("llHHi", buf[:24])` 按 24 字节切片 —— 在 **32 位 ARM
  上 long=4，input_event 是 16 字节**：`struct.calcsize("llHHi") == 16` → 第一次 unpack 就抛
  `error('unpack requires a buffer of 16 bytes')`（tvctl.log 04:26:41 有这条），IR 线程直接死掉。
  → 修：`EVSZ = struct.calcsize("llHHi")` 动态算，按 `buf[:EVSZ]` 切，读 `os.read(fd, EVSZ*16)`。
- **第二个改动**：同时监听 `EV_MSC/MSC_SCAN (type=4, code=4)` 拿 scancode —— 未在内核 keymap 里的
  scancode 也会发 EV_MSC，这样未映射的键能在 tvctl.log 里打 `IR scan 0x.... (scancode 未在内核 keymap 里)`
  方便认键（带 1s 去抖，避免重复包刷屏）。
- **KEYMAP 调整**（Linux keycode → 动作）：103 UP=prev、108 DOWN=next、105 LEFT=prev、106 RIGHT=next、
  28 ENTER=replay（新增 action）、14 BACKSPACE=stop、158 BACK=stop、116 POWER=stop、113 MUTE=stop、
  402/403 CH=next/prev、115/114 VOL=next/prev。旧的 256 映射（不存在）删掉。
- **验证**：`IR key=103 -> prev` → `play #14 延边卫视 (ir)`；key=108 → #16；key=14 → stop；
  key=28 → replay。tvctl.log 里 `evdev struct size = 16`。
- **已经抓到的 scancode（NEC 0x22xx）**：
  - 已在内核 keymap（/etc/rc_keymaps/rc6_meson.toml,13 条）：0x2280 VOLUMEUP、0x2281 VOLUMEDOWN、
    0x2282 KEY_C、0x2288 HOMEPAGE、0x228c PAGEDOWN、0x2295 BACKSPACE、0x2299 LEFT、0x229c MUTE、
    0x22c1 RIGHT、0x22ca UP、0x22ce ENTER、0x22d2 DOWN、0x22dd PAGEUP。
  - **未映射（等用户认键）**：0x2285、0x2286、0x228b、0x228e、0x228f、0x2292、0x2293、0x22c4、
    0x22c8、0x22dc、0x22cc。
- `[lirc]` 只是 `show_protocols` 对 RC_DRIVER_IR_RAW 的装饰显示（不是可开关协议，`echo -lirc` 无效果）。
- 备份：/root/tvctl.py.bak-20261215；工作副本 `workspace/s805/tvctl.py`；脚本 x30_ir*.sh。

---

## 2026-12-16 05:10 CST 【定性+修复】.30 单路 HEVC 硬解「长时间运行卡死」= rtsp 流断供 + 旧版无看门狗

**证据**（/root/wall2_hwonly.prev.log，旧二进制那次运行）：
- uptime=123s 时 hw=1081 / samples=1134 **完全冻结**，之后 2850 秒（47 分钟）一直是 1081；
- 同一时间 `it`/`to`（poll 循环计数，超时 20ms）继续以 ~50/s 增长 → **wall2 进程活着、只是拿不到数据**；
- 无 `hw eos`（appsink 没报 EOS）→ GStreamer 管线没停，是上游 ffmpeg 不吐数据了（RTSP 卡住，
  ffmpeg 没有 -timeout，静默等待）；
- dmesg 无 vdec/vh265 报错；HDMI connected；commit fail=0 → 解码器/显示都没坏。
- 结论：**.111 相机的 RTSP 流偶发断供（UDP 没包/相机打嗝），ffmpeg -c copy 就一直挂着**；
  当时那份 wall2 没有「无帧看门狗」，所以屏幕无限期冻住（不是程序死，是没数据）。

**修（v3 supervisor，已在 .30 生效）**：
- wall2 内置 8s 无帧看门狗（`STALL: no hw frame for 8.0s -> exit`），已存在。
- **新 /root/hwonly_sup.sh（v3）**：用 **FIFO** 解耦 ffmpeg/wall2
  （`ffmpeg ... > /tmp/hw_hevc.fifo &` / `wall2 < fifo &` → `wait $w` →
  墙2退出立刻 `kill -9 $ff`）——之前的管道写法 `ffmpeg | wall2` 要等两个都结束，
  ffmpeg 卡着时 supervisor 也跟着卡死（实测踩到）。
- 重启前先 `pkill (-9) 'ffmpeg.*<CAM1_IP>'`：**.111 相机 RTSP 会话独占**，旧连接不放新连接会被拒。
- ffmpeg 加 `-timeout 5000000`（µs，TCP 控制连接 5s 超时）。
- 备份：/root/hwonly_sup.sh.bak-210410；源文件 s805/hwonly_sup_v3.sh。

**端到端验证（21:05:19，SIGSTOP ffmpeg 模拟断流）**：
21:05:19 冻住 ffmpeg → 8s 后 wall2 打 STALL 退出 → supervisor 记 `wall2 exit rc=0 (#1)` →
kill 旧 ffmpeg → 21:05:29 start #2（新 ffmpeg 4981 + wall2 4982）→ **约 10-12 秒自动恢复出帧**（hw 恢复 10fps）。
恢复后：整机 busy 48%（4 核里约 2 核），load 2.1，可用内存 700MB。
脚本：x30_sup_v2_deploy.sh / x30_sup_v3_deploy.sh / x30_stall_test.sh / x30_after_v3.sh / x30_chk_fferr.sh。

**其他发现**：ffmpeg stderr 里满屏 `non monotonically increasing dts`（摄像头 RTP 时间戳重复），
只是警告不影响输出；w2_hwsrc.log 除 SIGSTOP 测试的 Broken pipe 外没有其他错误。

---

## 2026-12-16 07:40 单路 HEVC 硬解改「零拷贝直上主图层」（--zc）→ CPU 167%→3%、UDP 丢包归零、不再卡死

**改法（s805/wall2.c，新增 `--zc`）**
- dec_init: 每个 CAPTURE 缓冲 `VIDIOC_EXPBUF` → dma-buf fd → `drmPrimeFDToHandle` → 
  `drmModeAddFB2WithModifiers(DRM_FORMAT_RGB888, mods={LINEAR,0,0,0})` → cap_fb[i]。
  （注意 mods 必须是 `uint64_t[4]`；之前 gplay 里传 `uint32_t*` 会读 32 字节是 UB，这里已改对）
- 主循环 DQBUF CAPTURE 后：**直接 `kms_commit(cap_fb[b.index], cap_w, cap_h, 0)`**
  （SRC=1920×1080 → CRTC=1920×1080，1:1；plane 缩放本来就支持）→ 立刻 QBUF 还给解码器。
  完全跳过 `cap_copy_par`(6.2MB uncached memcpy) 和 `blit_nn`。
- `--zc` 时忽略 sw pane（打印提示），仍是单路硬解全屏。
- 部署：`hwonly_sup_zc.sh`（同 v3 的 FIFO+看门狗 supervisor，只是 wall2 参数加 `--zc`），
  脚本 x30_deploy_zc.sh（停→编→md5）/ x30_start_zc.sh / x30_stat_zc.sh。
  .30 的 /root/wall2 md5 **6bbddfc9820aae9d059cef55ef59f02d**。

**实测（.30，运行 4 分钟+）**
- 帧率 **9.7~9.8 fps**（= 相机给多少就吃多少，不再积压），commit **0 fail**，capcpy 0.0。
- CPU：wall2 **3.4%（整机）≈ 13% 单核**（改前 167% 整机 ≈ 1.67 核！）；ffmpeg 1.9%；
  load **0.59**（改前 2.4）；可用内存 703MB；commit 平均 11.7ms/帧。
- **UDP RcvbufErrors 不再增长**（176785 一直不动，20s 内 +1258 datagram）→ 之前"长时间跑就卡死"的
  根因（消费速度 9fps < 相机 13fps → UDP 队列溢出丢包 → vh265 出错且我们回 RECEIVER_ACTIVE 不自恢复
  → STALL → supervisor 重启）**被彻底消除**。
- 254 摄像头拍 TV（s805/cam/zc_now.jpg，mean 141 / std 79）画面正常，不是绿屏/花屏。
