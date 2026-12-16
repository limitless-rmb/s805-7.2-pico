# VD1 调试完整记录（2026-12-14）

## 目标
meson8b（S805）在 linux-7.2.7 + amvdecw 下，让 VD1（视频层）正确显示 YUV 数据。

## 现象
- VD1 输出恒为 YUV(0,0,0) → 屏幕纯绿
- OSD1（主图层）完全正常（kms24 彩条、Kodi 界面都能显示）
- 硬件解码正确（逐帧 md5 与软解全等）

## 已确认正确的部分（有证据）
| 项目 | 证据 |
|---|---|
| canvas 地址 | 内核打印 `CANVAS id=1 addr=0x3a800000 stride=1280 h=720` |
| UV 数据在内存 | `PICO72DBG-UVDATA 66 f0 66 f0...`（红色色度）|
| addr1 计算 | `addr0=0x3a800000 addr1=0x3aae1000 off1=921600`（一致）|
| VD1 输入窗口 | luma/chroma X0/Y0 已按帧尺寸填 |
| VPP 混合窗口 | 4 个（PRE/POST × H/V）全部填满 |
| VPP_MISC | 0x100054c1（PREBLEND+POSTBLEND+VD1+OSD1+COLOR_MNG）|
| VD1 FIFO 大小 | 0x00FF00C0（mainline 正常设置）|
| AFBC | 已关闭（线性模式）|
| VPU 时钟门 | VPU_CLK_GATE(0x2723)=0（全开）|
| VPU 软复位 | VPU_SW_RESET(0x2720)=0（正常）|
| VPU 内存电源 | VPU_MEM_PD_REG0/1(0x2725/2726)=0（全上电）|
| VD1_BLEND_SRC_CTRL | 0（与 OSD1 相同，正常）|
| gen_reg | 0x184a0043 |

## 试过无效的方向
1. **gen_reg 位**：+bit29(RESET_ON_GO_FIELD)、HOLD=17(bit23) — 均无变化
2. **VPP_MISC 位组合**：
   - 有 PREBLEND(bit6/14) → 绿（VD1 输出 0）
   - 无 PREBLEND（只 POSTBLEND）→ 黑（VD1 完全不参与混合）
3. **canvas 指向 OSD canvas**（1a51=0）— 无变化
4. **第三方工具 modetest**（-P 41@44:1280x720@NV12）— 全黑
5. **老式 API**（drmModeSetCrtc + drmModeSetPlane）— 全黑
6. **atomic API**（ztest/zc/gst kmssink）— 绿
7. **VD1WIN / VD1WIN2 补丁**（曾以为是修复）— 实际无帮助，已回退
8. **preblend 强制开（VD1PRE3）** — 无效，已回退
9. **VPPPER（每次提交重写 VPP_MISC）** — 无效，已回退

## 关键教训
- **dumb buffer 的 write-combine 写入在 S805 上不落盘**：ztest 的 buffer 实际全 0，所以"绿"不等于"读到 0 数据"，也可能是"buffer 本来就没写进去"
- 用 v4l2 buffer（kmssink/zc）时数据确实在内存（UVDATA 打印），但硬件仍读 0
- 摄像头 AGC 会放大绿色（4 倍），判色必须固定曝光
- `/boot/uImage72` 曾被空文件覆盖（mkimage 抢跑），已恢复备份

## 结论
mainline 的 meson8b VD1 路径缺少某个未在公开代码中出现的配置步骤。vendor 代码里有完整的 `EnableVideoLayer()` 序列，已提取部分：
- `VD1_MEM_POWER_ON()` = switch_vpu_mem_pd_vmod(VPU_VIU_VD1, ON) + (VPU_DI_POST, ON)
- 但这些位在运行时读出都是 0（已是上电状态）

## 下一步（按优先级）
1. **逐条对比 vendor `video.c` 的 `EnableVideoLayer()` / `vpp_settings_h/v()` / `EnableVideoLayer` 调用的完整寄存器序列与 mainline `meson_overlay_atomic_update()`
2. 检查 `VPP_MISC1`(0x1d76)、`VPP_SMOKE_CTRL`、`VPP_OFIFO_SIZE`(0x1d27) 等未涉及的 VPP 寄存器
3. 若仍无进展：接受 GE2D 方案（NV12→RGB888→已工作的主图层），或者移植 vendor 的 amvideo 完整显示路径

## 当前板子状态
- .30 运行 7.2.7-pico72（r6 内核，无 VD1WIN/VD1WIN2 补丁）
- 内核备份齐全（/boot/uImage72.bak-*）
- 回滚 6.12：`cp /boot/boot.scr.612 /boot/boot.scr && reboot`
- 断电重启：`sh s805/x_pc1.sh`（reboot 会卡死，必须插座断电）

---

## 2026-12-15 07:10 恢复攻坚：用「原厂通路能出画面」当参照做寄存器对比

### 读寄存器方法（/dev/mem 不可用）
- /dev/mem mmap 读回来的全是 0（两种基址都试过），不能用。
- 用内核已有的 debugfs：`/sys/kernel/debug/pico72_reg`（写 16进制寄存器号 → dmesg 打印 `PICO72-REGDBG rd XXXX = VVVV`），
  批量脚本 `s805/regdump.sh`（先 `dmesg -C`，再逐条写，最后 grep dmesg 存文件）。
  - **注意**：编号是 mainline 头文件的寄存器号（如 VPP_MISC=1d26），内核 `writel(io_base + (reg<<2))`。
  - 写值：`echo "1d26 10004481" > /sys/kernel/debug/pico72_reg`（会打印回读）。
- 采集范围：`1a00-1a80 1d00-1d40 1d60-1d80 1df0-1e00 2700-2730`。

### 参照对比（同一台机、同一内核）
- A = 原厂显示通路：`amvtest /root/sintel.h264 854 480 24 1`（vfm decoder→amlvideo→amvideo，video.c 写 VPP/VD1，电视有画面）
- B = mainline DRM：`ztest dumb 120`（NV12 上 VD1 平面，实测屏幕纯绿 mean=[22,178,15]）
- 两次 dump：`s805/dump_vendor.txt` / `s805/dump_main.txt`（各 293 行），比较脚本 `s805/diff_dumps.py`。

### 差异（除分辨率导致的比例/窗口值以外的控制位）
| 寄存器 | vendor(A) | mainline(B) | 说明 |
|---|---|---|---|
| VPP_MISC 0x1d26 | 0x10004481 | 0x10000481 | B 少 **bit14 = VPP_VD1_PREBLEND** |
| VD1_IF0_GEN_REG 0x1a50 | 0x388a0043 | 0x184a0043 | HOLD=17(bit19+23) + bit29 RESET_ON_GO_FIELD；B 是 HOLD=9 |
| 其余 |  |  | 均为分辨率相关（VPP_LINE_IN_LENGTH、VPP_SC_MISC 相位、HSC/VSC region/phase、LUMA/CHROMA X0/Y0、POSTBLEND 窗口等） |

### 现场验证（ztest 运行中写寄存器，摄像头看屏幕）
1. 写 VPP_MISC = 0x10004481（加 VD1_PREBLEND bit14）→ 屏幕仍纯绿（mean 21.6/177.7/15.1，与之前一致）→ 无效。
2. 再写 VD1_IF0_GEN_REG = 0x38880043（HOLD=17 + RESET_ON_GO_FIELD，回读 0x388a0043 与 vendor 完全相同）→ 仍绿 → 无效。
3. 备份证据：`s805/cam/vz_ztest_a.jpg`（初始绿）、`vz_ztest_b.jpg`（写 VPP_MISC 后）、`vz_ztest_c.jpg`（写 GEN_REG 后）
   摄像头脚本 `s805/camshot2.sh <out.jpg>`，ztest 启动 `s805/x30_ztest_bg.sh`。

### 下一步（关键）
- **同分辨率对比**：把 ztest 的 W/H 改成 854x480（或 a 用 1280x720 的 h264）再对比一次，把「分辨率导致的差异」全部消掉，
  剩下就是真正缺的控制位。改动最小的做法：在 .30 上编译一个 W=854 H=480 的 ztest 变体（ztest.c 里 W/H 是常量）。
- 另看：B 的 VD1_IF0_CANVAS0/1 与 LUMA_X0/Y0 等（同分辨率下会暴露是否写错/没写）。


---

## 2026-12-15 10:20–11:00 CST  VD1 攻坚（第二轮）：全寄存器对比 → 排除寄存器差异

### 结论速览
- **同分辨率（720p 源 + 1080p 输出）全量寄存器对比**：dump 0x1600–0x1fff + 0x2700–0x27ff（含 DI/VENC/VIU/VIU2/VPP/VPU），
  两路（原厂 amvtest 可出画 vs mainline ztest 绿屏）**只有 20 处不同**，且都是：
  VD1_IF0_GEN_REG（HOLD 17 vs 9、bit29）、canvas id（0x60/61/62 vs 1/2）、scaler 相位/窗口 +/-1、
  VPP_MISC bit14（VD1_PREBLEND）、以及几个 status 寄存器（1d25/1d28/1dcc/271d/1b6e VENC_INTCTRL/1731 DI_INFO_ADDR）。
- **把这些差异值一次性全部写进 mainline 运行态（debugfs 逐条写）→ 仍纯绿**。
  所以「寄存器没配齐」这个方向基本可以排除。

### 已排除 / 已确认
| 项 | 结果 |
|---|---|
| VPU 时钟 | 两路都是 vpu 182.142857 MHz（clk_summary），相同 |
| VPU_MEM_PD_REG0/1 (2725/2726) | 都是 0（=全部上电）|
| canvas LUT | meson_canvas_config 写入成功；加 RD_EN 回读与写入一致（不过 mainline 回读的是 DATAL 不是 vendor 的 RDATAL，参考价值有限）|
| canvas id | 改用 96/97/98（与原厂一致，改 meson_canvas_alloc 起始=96）→ 仍绿 |
| 内存数据 | ztest2 的 READBACK Y=235/UV=128 正确；UVDATA 16 字节 = 80 80… 正确 |
| dumb buffer 内容 vs 显示 | 白（Y=235）和黑（Y=16）**屏幕完全一样** → VD1 读到的是常量 0（不是「Y 对、UV 错」）|
| VPP 合成是否生效 | 清 VPP_MISC bit10（VD1_POSTBLEND）→ 屏幕立刻变成 primary 的内容（不是绿）→ 绿确实来自 VD1 通路 |
| VPP_MISC 各种组合 | bit14(VD1_PREBLEND)、bit6(PREBLEND_ENABLE) 加上去都还是绿 |
| **曾经以为「720p 模式能出画面」** | **假象**：那张彩条照片（cam/m720_bars.jpg）拍到的其实是**还在跑的 amvtest（原厂 amvtest hold=90s 没结束）**；
  颜色还是 U/V 对调的（原厂 GEN_REG2=1 的语义和 mainline 的 VD_COLOR_MAP(1) 不同）。之后单个 mainline 跑 720p 也是绿。|

### 工具（本轮新增，都在 s805/）
- `ztest2.c` / `/root/ztest2`（.30）：ztest + 环境变量 **ZMODE=1280x720 / ZW / ZH**（选 CRTC mode、改源尺寸）+ **argv[3..5] = Y U V**。
- `x30_ztest_col.sh <mode>`、`x30_ztest2.sh`、`x30_ztest2_720.sh` / `_1080p.sh` / `x30_z2_720h.sh` / `x30_z2_1080h.sh`
- `p30_vddump2.sh`（同分辨率全套 dump 0x1600–0x1fff+0x2700–0x27ff）、`getdumps2.sh` / `getdumps4.sh`、`dump_v2/v3/v4.txt` `dump_m2/m3/m4.txt`
- `x30_regwrite.sh`（写 1 个寄存器：读 /root/regcmd.txt）`x30_regwrite_multi.sh`（/root/regcmds.txt 批量）
- `p30_vpuclk.sh`（两路 vpu 时钟对比）、`x30_amv720.sh`、`x30_amv_then_z2.sh`
- 摄像头：`camshot2.sh <out.jpg>`（254 的 USB 摄像头），判色 `cam/*.jpg`
- 内核调试版：**#33（uImage72-lut，md5 cb0a6c27…）** = r6 + meson-canvas 加 LUT 回读打印 + canvas alloc 从 96 起
  （.30 `/boot/uImage72.bak-r6` = 原 r6，md5 57e0dd07…）

### 仍然无解的点
**硬件状态（能读到的）全等，行为却不同** —— 说明差异在「读不到/没比」的地方。候选：
1. HHI / DMC 块（syscon 映射，不在 pico72_reg 的 io_base 里）→ 需要再加一个 debugfs 读 hhi；
2. 0x1000–0x15ff / 0x2000–0x2fff 这些没 dump 的块（有 RDMA 0x1100、DVIN 0x1200、VPP2 0x1900 等）；
3. 写寄存器的**顺序/时机**（vendor 用 VSYNC_WR 影子写 + RDMA，mainline 直接写）；
4. 上游 mainline 的 meson8b VD1 是否本来就有未修的 bug（GXL 侧正常）。
