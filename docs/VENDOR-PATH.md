# S805 原厂 3.10 显示通路（amvideo / amlvideo）验证记录

机器：.30 (Kodi / <KODI_IP>)，内核 7.2.7-pico72 + amvdecw.ko (d6739c2c)
时间：2026-12-15

## 结论：原厂显示通路已跑通 ✅

```
H.264 ES → /dev/amstream_vbuf        （amstream 输入，同 libamcodec）
         → vfm 链 decoder → amlvideo → amvideo
         → /dev/video10 (amlvideo V4L2 capture): 每帧 DQBUF + QBUF
         → video.c (amvideo receiver) → VPP/VD1 → HDMI 出画面（电视实拍确认）
```

### 必须的 4 个设置

| # | 设置 | 值 | 说明 |
|---|---|---|---|
| 1 | vfm map | `add default decoder amlvideo amvideo` | 先 `rm default`。amlvideo 插在 decoder 和 amvideo 之间 |
| 2 | `/sys/module/amvdecw/parameters/freerun_mode` | **1** | amlvideo 自己的 freerun：DQBUF 把 vframe 从 decoder 队列挪进 amlvideo 的 q_ready 给 amvideo |
| 3 | `/sys/class/video/freerun_mode` | **1** | video.c 自己的 freerun（**另一套变量**！）。不改它 vpts_expire() 恒 false → 收到帧也不显示（黑屏） |
| 4 | 用户态 | open /dev/video10 → VIDIOC_S_FMT(NV12 w h) → 循环 VIDIOC_DQBUF / VIDIOC_QBUF | omx_secret_mode=true 后（decoder 发 VFRAME_EVENT_PROVIDER_START）DQ/Q 变成「帧令牌传递」，不需要 REQBUFS/mmap |

> 注意 `freerun_mode` 有**两个同名不同变量**：
> - `/sys/module/amvdecw/parameters/freerun_mode` = amlvideo.c 的 `freerun_mode`（DQ 路径）
> - `/sys/class/video/freerun_mode` = video.c 的 `freerun_mode`（vpts_expire）
> 只看名字会踩坑；两个都要设 1。

### 实测数据（amvtest / sintel.h264 854x480@24）

- feed 3,510,627 B（0.03 s 灌完）→ **dq=1237 / qb=1237 / err=0**（约 9 秒播完，之后无人出帧）
- 摄像头实拍（254 的 USB 摄像头对电视）：帧 2 mean=[76.6,70.1,49.6] stddev 45 → **画面正常**
- 对照：不设 `/sys/class/video/freerun_mode=1` 时 dq 只到 18（q_ready 满 16 卡住），电视黑屏
- 现有 amtest（/dev/amstream_vbuf，vfm 链 decoder→amvideo，不插 amlvideo）也仍然正常（画面 mean 60~80）

### 工具

- `s805/amvtest.c` → .30 `/root/amvtest`（编译：`gcc -O2 -pthread -o amvtest amvtest.c`）
  - 用法 `./amvtest file.h264 [w h fps] [mode 1|3]`；环境变量 `AMPLAY_HOLD=N` 控制 feed 完后再撑 N 秒
  - mode 1: DQBUF 直接把帧放进 q_ready（freerun 播放）；mode 3: DQBUF 拿 index → QBUF(index) 才放行（Kodi AMLCodec 风格）
- 运行脚本：`s805/p30_amv_start2.sh`（先 stop kodi + rm/add vfm map + 两个 freerun_mode=1 + 后台跑 amvtest）
- 状态检查：`s805/p30_amv_read.sh`（amvtest.log、/sys/class/video/*、dmesg tail）

### 遗留 / 下一步（2026-12-15 05:10 更新：已全部补齐）

- ~~目前靠 video.freerun_mode=1 硬跑~~ → **PTS 同步播放已实现并验证**：`amvsync.c` 每帧
  `AMSTREAM_IOC_TSTAMP` + `/dev/amvideo` `AMSTREAM_IOC_SET_OMX_VPTS (0xaf)`，
  `/sys/class/video/freerun_mode=0`：1253 帧 52.06 s（理论 52.21）、0 次 wait timeout、dq=qb=1237 err=0。
- ~~mode 3 还没测~~ → 已测：`freerun_mode=3`（DQ→QBUF index 式，Kodi AMLCodec 风格）同样 dq=qb=1237 err=0，
  摄像头连拍确认画面在动（`s805/t_camseq.sh` + `cam_seq_an.py`）。
- 三种模式汇总：freerun_mode=1（硬跑）/ =3（index 令牌）/ 同步（SET_OMX_VPTS）全部验证通过。
- 恢复 Kodi：`echo "rm default" > /sys/class/vfm/map; echo "add default decoder amvideo" > /sys/class/vfm/map;
  echo 0 > /sys/class/video/freerun_mode; echo 0 > /sys/module/amvdecw/parameters/freerun_mode; systemctl start kodi`
