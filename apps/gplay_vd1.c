/* zcg2.c —— S805 路径B2: 解码 -> GE2D(NV12->RGB888, 含缩放到 1920x1080) -> 主图层 1:1
 *   目的缓冲 = DRM dumb 1920x1080 24bpp; 物理地址从 dmesg PICO72DBG-CANVAS 读取
 *   /dev/video0 (amv4l2w) 解 H.264 -> CAPTURE NV12 缓冲 (第 0..K-1 帧缓冲)
 *   GE2D 把 NV12 转成 RGB888 写进两个专用缓冲 (索引 K, K+1; 不入 v4l2 队列)
 *   再把该缓冲 dmabuf import 成 KMS FB, 挂到 primary plane, 全屏显示
 *
 * 用法: ./zcg <file.h264> [--loop] [--frames N] [--dw 1280 --dh 720] [--quiet]
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <time.h>
#include <poll.h>
#include <sys/mman.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <signal.h>
#include <linux/videodev2.h>
#include <xf86drm.h>
#include <xf86drmMode.h>
#include <drm_fourcc.h>

#define CAP_MAX 16
#define OUT_N 4
#define OUT_CHUNK (512 * 1024)

/* ---- GE2D 结构体 (vendor ge2d_wq.h) ---- */
typedef struct { unsigned long addr; unsigned int w; unsigned int h; } config_planes_t;
typedef struct { int key_enable, key_color, key_mask, key_mode; } src_key_ctrl_t;
typedef struct {
    int canvas_index, top, left, width, height, format, mem_type, color;
    unsigned char x_rev, y_rev, fill_color_en, fill_mode;
} src_dst_para_ex_t;
typedef struct {
    src_dst_para_ex_t src_para, src2_para, dst_para;
    src_key_ctrl_t src_key, src2_key;
    int alu_const_color;
    unsigned src1_gb_alpha;
    unsigned op_mode;
    unsigned char bitmask_en, bytemask_only;
    unsigned int bitmask;
    unsigned char dst_xy_swap;
    unsigned hf_init_phase; int hf_rpt_num;
    unsigned hsc_start_phase_step; int hsc_phase_slope;
    unsigned vf_init_phase; int vf_rpt_num;
    unsigned vsc_start_phase_step; int vsc_phase_slope;
    unsigned char src1_vsc_phase0_always_en, src1_hsc_phase0_always_en;
    unsigned char src1_hsc_rpt_ctrl, src1_vsc_rpt_ctrl;
    config_planes_t src_planes[4], src2_planes[4], dst_planes[4];
} config_para_ex_t;
typedef struct { int x, y, w, h; } rectangle_t;
typedef struct { unsigned int color; rectangle_t src1_rect, src2_rect, dst_rect; int op; } ge2d_para_t;

#define GE2D_CONFIG_EX              0x46fa
#define GE2D_STRETCHBLIT_NOALPHA    0x4702
#define GE2D_BLIT_NOALPHA           0x4701
#define GE2D_CANVAS_ALLOC           0x46f0
#define GE2D_CANVAS_FREE            0x46f1
#define CANVAS_TYPE_INVALID 3
#define GE2D_LITTLE_ENDIAN  (1 << 24)
#define GE2D_FMT_M24_YUV420SP 0x20207
#define GE2D_COLOR_MAP_NV12 (15 << 20)
#define GE2D_FORMAT_M24_NV12 (GE2D_FMT_M24_YUV420SP | GE2D_COLOR_MAP_NV12)
#define GE2D_FMT_S24_RGB 0x00200
#define GE2D_FORMAT_S24_BGR (GE2D_FMT_S24_RGB | GE2D_LITTLE_ENDIAN | (5 << 20))
#define GE2D_FMT_S16_RGB (GE2D_LITTLE_ENDIAN | 0x00100)
#define GE2D_COLOR_MAP_RGB565 (5 << 20)
#define GE2D_FORMAT_S16_RGB_565 (GE2D_FMT_S16_RGB | GE2D_COLOR_MAP_RGB565)

struct ge2d_canvas_arg { unsigned int addr, w, h, index; };

struct capbuf {
    void *map;
    size_t len;
    int dmfd;
    uint32_t fb;
    unsigned long phys;
};

static int dec_fd = -1, drm_fd = -1, g2d_fd = -1;
static int bpp16 = 0;
static int rgb_mode = 1;   /* 默认开: CAPTURE=BGR24 + dmabuf 零拷贝上屏 (--norgb 关) */
static int want_vrefresh = 0;   /* --vrefresh N: 优先选 N Hz 的模式 (25fps 源配 50Hz 消除 3:2 抖动) */
static double start_delay = 0.12;   /* --latency ms: 首次显示前预解码几帧, 吸收解码耗时毛刺 */
static int vd1_mode = 0;    /* --vd1: CAPTURE=NV12 -> dmabuf 零拷贝 -> VD1 overlay 层(可缩放) */
static uint32_t ov_id = 0;
static int use_blit = 0;   /* --blit: 用 GE2D_BLIT_NOALPHA 代替 stretchblt */
static double t_gcfg;
static double t_gblt;
static uint32_t crtc_id, conn_id, pri_id;
static struct capbuf cap[CAP_MAX];
static int cap_n = 6, frame_n = 4;   /* 帧缓冲 = 0..frame_n-1, dst = frame_n/ frame_n+1 */
static int verbose = 1;
static drmModeModeInfo gmode;
static int cw, ch, bpl;
static int SW = 1280, SH = 720;
static uint32_t dumb_fb[2];
static uint32_t dumb_pitch[2];
static unsigned long dumb_phys[2];
static void *dumb_map[2];
static int dump_frame = -1;
static char dump_path[256] = "/root/zcg2_dst.raw";
static int DW = 1920, DH = 1080;
static int FBW = 0, FBH = 0;      /* GE2D 输出/framebuffer 尺寸(默认=DW/DH)；--plane-scale 时=SW/SH */
static int noscale = 0;   /* --noscale: plane CRTC size = DW x DH (不缩放) */
static unsigned cv_y[CAP_MAX], cv_uv[CAP_MAX];   /* 每个 cap buffer 的 canvas */
static unsigned cv_dst[2];
static int dst_idx[2];

static void *omap[OUT_N];
static size_t olen[OUT_N];
static int out_n = OUT_N;
static int feed_retry = 0;

static double now_s(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}

static uint32_t pid_of(int type, uint32_t id, const char *name)
{
    drmModeObjectProperties *ps = drmModeObjectGetProperties(drm_fd, id, type);
    uint32_t out = 0;
    if (!ps) return 0;
    for (uint32_t i = 0; i < ps->count_props && !out; i++) {
        drmModePropertyRes *p = drmModeGetProperty(drm_fd, ps->props[i]);
        if (p && !strcmp(p->name, name)) out = p->prop_id;
        if (p) drmModeFreeProperty(p);
    }
    drmModeFreeObjectProperties(ps);
    return out;
}

/* ---------- KMS : 只拿 mode/crtc/conn/primary ---------- */
static void cache_props(void);

static int kms_init(void)
{
    for (int i = 0; i < 8; i++) {
        char path[32];
        snprintf(path, sizeof path, "/dev/dri/card%d", i);
        int f = open(path, O_RDWR);
        if (f < 0) continue;
        drmVersionPtr v = drmGetVersion(f);
        if (v && v->name && !strcmp(v->name, "meson")) { drm_fd = f; drmFreeVersion(v); break; }
        if (v) drmFreeVersion(v);
        close(f);
    }
    if (drm_fd < 0) { printf("FAIL no meson drm\n"); return -1; }
    drmSetClientCap(drm_fd, DRM_CLIENT_CAP_UNIVERSAL_PLANES, 1);
    drmSetClientCap(drm_fd, DRM_CLIENT_CAP_ATOMIC, 1);

    drmModeRes *res = drmModeGetResources(drm_fd);
    if (!res) { printf("FAIL resources\n"); return -1; }
    drmModeModeInfo mode;
    memset(&mode, 0, sizeof mode);
    conn_id = 0; crtc_id = 0;
    for (int i = 0; i < res->count_connectors; i++) {
        drmModeConnector *c = drmModeGetConnector(drm_fd, res->connectors[i]);
        if (!c) continue;
        if (c->connection == DRM_MODE_CONNECTED && c->count_modes > 0 && !conn_id) {
            conn_id = c->connector_id;
            mode = c->modes[0];
            for (int m = 0; m < c->count_modes; m++)
                if (c->modes[m].hdisplay > mode.hdisplay) mode = c->modes[m];
            if (want_vrefresh) {
                drmModeModeInfo m2;
                int found = 0;
                for (int m = 0; m < c->count_modes; m++) {
                    if (c->modes[m].vrefresh != want_vrefresh || c->modes[m].flags & DRM_MODE_FLAG_INTERLACE) continue;
                    if (!found || c->modes[m].hdisplay * c->modes[m].vdisplay > m2.hdisplay * m2.vdisplay) { m2 = c->modes[m]; found = 1; }
                }
                if (found) mode = m2;
            }
            if (c->encoder_id) {
                drmModeEncoder *e = drmModeGetEncoder(drm_fd, c->encoder_id);
                if (e) { crtc_id = e->crtc_id; drmModeFreeEncoder(e); }
            }
        }
        drmModeFreeConnector(c);
    }
    gmode = mode;
    if (!conn_id) { printf("FAIL no connected connector\n"); return -1; }
    if (!crtc_id) crtc_id = res->crtcs[0];
    drmModeFreeResources(res);

    drmModePlaneRes *pres = drmModeGetPlaneResources(drm_fd);
    for (uint32_t i = 0; i < pres->count_planes; i++) {
        drmModePlane *p = drmModeGetPlane(drm_fd, pres->planes[i]);
        if (!p) continue;
        drmModeObjectProperties *pp = drmModeObjectGetProperties(drm_fd, p->plane_id, DRM_MODE_OBJECT_PLANE);
        int type = -1;
        if (pp) {
            for (uint32_t k = 0; k < pp->count_props; k++) {
                drmModePropertyRes *pr = drmModeGetProperty(drm_fd, pp->props[k]);
                if (pr && !strcmp(pr->name, "type")) type = pp->prop_values[k];
                if (pr) drmModeFreeProperty(pr);
            }
            drmModeFreeObjectProperties(pp);
        }
        if (type == DRM_PLANE_TYPE_PRIMARY && !pri_id) pri_id = p->plane_id;
        if (type == DRM_PLANE_TYPE_OVERLAY && !ov_id) {
            for (uint32_t fi = 0; fi < p->count_formats; fi++)
                if (p->formats[fi] == DRM_FORMAT_NV12) { ov_id = p->plane_id; break; }
        }
        drmModeFreePlane(p);
    }
    drmModeFreePlaneResources(pres);
    if (!pri_id) { printf("FAIL no primary plane\n"); return -1; }
    cache_props();
    if (verbose) printf("KMS: mode %dx%d@%d crtc=%u conn=%u primary=%u (props cached)\n",
                        mode.hdisplay, mode.vdisplay, mode.vrefresh, crtc_id, conn_id, pri_id);
    return 0;
}

static uint32_t P_active, P_conn_crtc, P_pl_crtc, P_pl_fb, P_src_x, P_src_y, P_src_w, P_src_h,
                P_crtc_x, P_crtc_y, P_crtc_w, P_crtc_h;

static void cache_props(void)
{
    P_active    = pid_of(DRM_MODE_OBJECT_CRTC, crtc_id, "ACTIVE");
    P_conn_crtc = pid_of(DRM_MODE_OBJECT_CONNECTOR, conn_id, "CRTC_ID");
    P_pl_crtc   = pid_of(DRM_MODE_OBJECT_PLANE, pri_id, "CRTC_ID");
    P_pl_fb     = pid_of(DRM_MODE_OBJECT_PLANE, pri_id, "FB_ID");
    P_src_x     = pid_of(DRM_MODE_OBJECT_PLANE, pri_id, "SRC_X");
    P_src_y     = pid_of(DRM_MODE_OBJECT_PLANE, pri_id, "SRC_Y");
    P_src_w     = pid_of(DRM_MODE_OBJECT_PLANE, pri_id, "SRC_W");
    P_src_h     = pid_of(DRM_MODE_OBJECT_PLANE, pri_id, "SRC_H");
    P_crtc_x    = pid_of(DRM_MODE_OBJECT_PLANE, pri_id, "CRTC_X");
    P_crtc_y    = pid_of(DRM_MODE_OBJECT_PLANE, pri_id, "CRTC_Y");
    P_crtc_w    = pid_of(DRM_MODE_OBJECT_PLANE, pri_id, "CRTC_W");
    P_crtc_h    = pid_of(DRM_MODE_OBJECT_PLANE, pri_id, "CRTC_H");
}

static int kms_commit(uint32_t fb, int dw, int dh)
{
    drmModeAtomicReq *req = drmModeAtomicAlloc();
    drmModeAtomicAddProperty(req, crtc_id, P_active, 1);
    drmModeAtomicAddProperty(req, conn_id, P_conn_crtc, crtc_id);
    drmModeAtomicAddProperty(req, pri_id, P_pl_crtc, crtc_id);
    drmModeAtomicAddProperty(req, pri_id, P_pl_fb, fb);
    drmModeAtomicAddProperty(req, pri_id, P_src_w, (uint64_t)dw << 16);
    drmModeAtomicAddProperty(req, pri_id, P_src_h, (uint64_t)dh << 16);
    drmModeAtomicAddProperty(req, pri_id, P_crtc_x, 0);
    drmModeAtomicAddProperty(req, pri_id, P_crtc_y, 0);
    drmModeAtomicAddProperty(req, pri_id, P_crtc_w, DW);
    drmModeAtomicAddProperty(req, pri_id, P_crtc_h, DH);
    int r = -1;
    for (int t = 0; t < 16; t++) {
        r = drmModeAtomicCommit(drm_fd, req, 0, NULL);   /* 阻塞提交: 等上一次 commit 完成, 避免 EBUSY 丢帧 */
        if (!r || errno != EBUSY) break;
        usleep(1500);
    }
    drmModeAtomicFree(req);
    return r;
}

static int kms_commit_vd1(uint32_t fb, int w, int h, int with_mode)
{
    drmModeAtomicReq *req = drmModeAtomicAlloc();
    uint32_t p, blob = 0;
    if (with_mode) {
        drmModeCreatePropertyBlob(drm_fd, &gmode, sizeof gmode, &blob);
        if ((p = pid_of(DRM_MODE_OBJECT_CRTC, crtc_id, "MODE_ID"))) drmModeAtomicAddProperty(req, crtc_id, p, blob);
        if ((p = pid_of(DRM_MODE_OBJECT_CRTC, crtc_id, "ACTIVE"))) drmModeAtomicAddProperty(req, crtc_id, p, 1);
        if ((p = pid_of(DRM_MODE_OBJECT_CONNECTOR, conn_id, "CRTC_ID"))) drmModeAtomicAddProperty(req, conn_id, p, crtc_id);
        if ((p = pid_of(DRM_MODE_OBJECT_PLANE, pri_id, "CRTC_ID"))) drmModeAtomicAddProperty(req, pri_id, p, 0);
        if ((p = pid_of(DRM_MODE_OBJECT_PLANE, pri_id, "FB_ID"))) drmModeAtomicAddProperty(req, pri_id, p, 0);
    }
    if ((p = pid_of(DRM_MODE_OBJECT_PLANE, ov_id, "CRTC_ID"))) drmModeAtomicAddProperty(req, ov_id, p, crtc_id);
    if ((p = pid_of(DRM_MODE_OBJECT_PLANE, ov_id, "FB_ID"))) drmModeAtomicAddProperty(req, ov_id, p, fb);
    if ((p = pid_of(DRM_MODE_OBJECT_PLANE, ov_id, "SRC_X"))) drmModeAtomicAddProperty(req, ov_id, p, 0);
    if ((p = pid_of(DRM_MODE_OBJECT_PLANE, ov_id, "SRC_Y"))) drmModeAtomicAddProperty(req, ov_id, p, 0);
    if ((p = pid_of(DRM_MODE_OBJECT_PLANE, ov_id, "SRC_W"))) drmModeAtomicAddProperty(req, ov_id, p, (uint64_t)w << 16);
    if ((p = pid_of(DRM_MODE_OBJECT_PLANE, ov_id, "SRC_H"))) drmModeAtomicAddProperty(req, ov_id, p, (uint64_t)h << 16);
    if ((p = pid_of(DRM_MODE_OBJECT_PLANE, ov_id, "CRTC_X"))) drmModeAtomicAddProperty(req, ov_id, p, 0);
    if ((p = pid_of(DRM_MODE_OBJECT_PLANE, ov_id, "CRTC_Y"))) drmModeAtomicAddProperty(req, ov_id, p, 0);
    if ((p = pid_of(DRM_MODE_OBJECT_PLANE, ov_id, "CRTC_W"))) drmModeAtomicAddProperty(req, ov_id, p, DW);
    if ((p = pid_of(DRM_MODE_OBJECT_PLANE, ov_id, "CRTC_H"))) drmModeAtomicAddProperty(req, ov_id, p, DH);
    int r = -1;
    for (int t = 0; t < 16; t++) {
        r = drmModeAtomicCommit(drm_fd, req,
                with_mode ? DRM_MODE_ATOMIC_ALLOW_MODESET : 0, NULL);
        if (!r || errno != EBUSY) break;
        usleep(1500);
    }
    drmModeAtomicFree(req);
    return r;
}

/* ---------- 息屏/亮屏 (电源键控制): /root/tv_screen "1"=亮屏, "0"=息屏 ---------- */
static const char *screen_file = "/root/tv_screen";
static int screen_off = 0;          /* 1 = 已息屏 (CRTC 已关) */
static double t_scr_chk = 0;
static uint32_t last_screen_fb = 0;
static int last_screen_w = 0, last_screen_h = 0;

static int read_screen_on(void)
{
    FILE *f = fopen(screen_file, "r");
    if (!f) return 1;
    int c = fgetc(f);
    fclose(f);
    return (c == '0') ? 0 : 1;
}

/* 关闭 CRTC + 断开 connector: 停掉 HDMI 输出 -> 电视黑屏/无信号 */
static int kms_screen_off(void)
{
    drmModeAtomicReq *req = drmModeAtomicAlloc();
    uint32_t p;
    if ((p = pid_of(DRM_MODE_OBJECT_CRTC, crtc_id, "ACTIVE")))
        drmModeAtomicAddProperty(req, crtc_id, p, 0);
    if ((p = pid_of(DRM_MODE_OBJECT_CRTC, crtc_id, "MODE_ID")))
        drmModeAtomicAddProperty(req, crtc_id, p, 0);     /* 关 CRTC 必须同时清 MODE_ID，否则 -EINVAL */
    if ((p = pid_of(DRM_MODE_OBJECT_CONNECTOR, conn_id, "CRTC_ID")))
        drmModeAtomicAddProperty(req, conn_id, p, 0);
    if (ov_id) {
        if ((p = pid_of(DRM_MODE_OBJECT_PLANE, ov_id, "CRTC_ID"))) drmModeAtomicAddProperty(req, ov_id, p, 0);
        if ((p = pid_of(DRM_MODE_OBJECT_PLANE, ov_id, "FB_ID")))   drmModeAtomicAddProperty(req, ov_id, p, 0);
    }
    if ((p = pid_of(DRM_MODE_OBJECT_PLANE, pri_id, "CRTC_ID"))) drmModeAtomicAddProperty(req, pri_id, p, 0);
    if ((p = pid_of(DRM_MODE_OBJECT_PLANE, pri_id, "FB_ID")))   drmModeAtomicAddProperty(req, pri_id, p, 0);
    int r = drmModeAtomicCommit(drm_fd, req, DRM_MODE_ATOMIC_ALLOW_MODESET, NULL);
    drmModeAtomicFree(req);
    return r;
}

static int kms_commit_simple(uint32_t fb, int w, int h, int with_mode);

/* 重新点亮: 有 vd1 走 kms_commit_vd1(with_mode=1), 其他走 kms_commit_simple(with_mode=1) */
static int kms_screen_on(void)
{
    if (!last_screen_fb) return -1;
    if (vd1_mode) return kms_commit_vd1(last_screen_fb, last_screen_w, last_screen_h, 1);
    return kms_commit_simple(last_screen_fb, last_screen_w, last_screen_h, 1);
}

/* ---------- GE2D ---------- */
static int get_phys_from_dmesg(int n, unsigned long *out)
{
    FILE *p = popen("dmesg | grep 'amv4l2w: buf' | tail -40", "r");
    char line[256];
    int i, got = 0;
    if (!p) return -1;
    while (fgets(line, sizeof line, p)) {
        unsigned idx; unsigned long long dma;
        char *q = strstr(line, "amv4l2w: buf");
        if (q && sscanf(q, "amv4l2w: buf%u dma=0x%llx", &idx, &dma) == 2)
            if ((int)idx < n) out[idx] = (unsigned long)dma;
    }
    pclose(p);
    for (i = 0; i < n; i++) if (out[i]) got++;
    return got == n ? 0 : -1;
}

/* ---------- 解码器 ---------- */
/* 驱动是否支持 CAPTURE=BGR24 (新 amvdecw)；不支持就自动退回老路 */
static int probe_bgr24(void)
{
    int fd = open("/dev/video0", O_RDWR);
    int ok = 0;
    if (fd < 0) return 0;
    for (int i = 0; i < 8; i++) {
        struct v4l2_fmtdesc d;
        memset(&d, 0, sizeof d);
        d.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        d.index = i;
        if (ioctl(fd, VIDIOC_ENUM_FMT, &d)) break;
        if (d.pixelformat == V4L2_PIX_FMT_BGR24) { ok = 1; break; }
    }
    close(fd);
    return ok;
}

static int dec_init(int w, int h)
{
    dec_fd = open("/dev/video0", O_RDWR);
    if (dec_fd < 0) { printf("FAIL open /dev/video0: %s\n", strerror(errno)); return -1; }

    struct v4l2_format f;
    memset(&f, 0, sizeof f);
    f.type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
    f.fmt.pix.width = w; f.fmt.pix.height = h;
    f.fmt.pix.pixelformat = V4L2_PIX_FMT_H264;
    f.fmt.pix.field = V4L2_FIELD_NONE;
    if (ioctl(dec_fd, VIDIOC_S_FMT, &f)) { printf("FAIL S_FMT out: %s\n", strerror(errno)); return -1; }
    memset(&f, 0, sizeof f);
    f.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    f.fmt.pix.width = w; f.fmt.pix.height = h;
    f.fmt.pix.pixelformat = vd1_mode ? V4L2_PIX_FMT_NV12 : (rgb_mode ? V4L2_PIX_FMT_BGR24 : V4L2_PIX_FMT_NV12);
    f.fmt.pix.field = V4L2_FIELD_NONE;
    if (ioctl(dec_fd, VIDIOC_S_FMT, &f)) { printf("FAIL S_FMT cap: %s\n", strerror(errno)); return -1; }
    cw = f.fmt.pix.width; ch = f.fmt.pix.height; bpl = f.fmt.pix.bytesperline;
    if (verbose) printf("CAP %dx%d bpl=%d size=%u\n", cw, ch, bpl, f.fmt.pix.sizeimage);

    struct v4l2_requestbuffers rb;
    memset(&rb, 0, sizeof rb);
    rb.count = cap_n; rb.type = V4L2_BUF_TYPE_VIDEO_CAPTURE; rb.memory = V4L2_MEMORY_MMAP;
    if (ioctl(dec_fd, VIDIOC_REQBUFS, &rb)) { printf("FAIL REQBUFS cap: %s\n", strerror(errno)); return -1; }
    cap_n = rb.count;
    if (verbose) printf("capture buffers = %d (frames 0..%d, dst %d,%d)\n", cap_n, frame_n - 1, frame_n, frame_n + 1);
    for (int i = 0; i < cap_n; i++) {
        struct v4l2_buffer b;
        memset(&b, 0, sizeof b);
        b.type = V4L2_BUF_TYPE_VIDEO_CAPTURE; b.memory = V4L2_MEMORY_MMAP; b.index = i;
        if (ioctl(dec_fd, VIDIOC_QUERYBUF, &b)) { printf("FAIL QUERYBUF %d\n", i); return -1; }
        cap[i].len = b.length;
        cap[i].map = mmap(NULL, b.length, PROT_READ | PROT_WRITE, MAP_SHARED, dec_fd, b.m.offset);
        if (cap[i].map == MAP_FAILED) { printf("FAIL mmap cap %d: %s\n", i, strerror(errno)); return -1; }
        struct v4l2_exportbuffer eb;
        memset(&eb, 0, sizeof eb);
        eb.type = V4L2_BUF_TYPE_VIDEO_CAPTURE; eb.index = i; eb.flags = O_RDWR;
        if (ioctl(dec_fd, VIDIOC_EXPBUF, &eb)) { printf("FAIL EXPBUF %d: %s\n", i, strerror(errno)); return -1; }
        cap[i].dmfd = eb.fd;
        if (rgb_mode || vd1_mode) {
            uint32_t gem = 0, fb = 0, mod = DRM_FORMAT_MOD_LINEAR;
            if (drmPrimeFDToHandle(drm_fd, cap[i].dmfd, &gem)) {
                printf("FAIL PrimeFDToHandle %d: %s\n", i, strerror(errno)); return -1;
            }
            int rr;
            if (vd1_mode) {
                uint32_t hd[4] = { gem, gem, 0, 0 };
                uint32_t pi[4] = { (uint32_t)bpl, (uint32_t)bpl, 0, 0 };
                uint32_t of[4] = { 0, (uint32_t)bpl * ch, 0, 0 };
                rr = drmModeAddFB2WithModifiers(drm_fd, cw, ch, DRM_FORMAT_NV12, hd, pi, of, &mod, &fb, 0);
                if (rr) rr = drmModeAddFB2(drm_fd, cw, ch, DRM_FORMAT_NV12, hd, pi, of, &fb, 0);
                if (rr) { printf("FAIL addfb nv12 %d: %s\n", i, strerror(errno)); return -1; }
                cap[i].fb = fb;
                if (verbose) printf("vd1 buf%d fb=%u pitch=%u\n", i, fb, bpl);
            } else {
                uint32_t hd[4] = { gem, 0, 0, 0 };
                uint32_t pi[4] = { (uint32_t)bpl, 0, 0, 0 };
                uint32_t of[4] = { 0, 0, 0, 0 };
                rr = drmModeAddFB2WithModifiers(drm_fd, cw, ch, DRM_FORMAT_RGB888, hd, pi, of, &mod, &fb, 0);
                if (rr) rr = drmModeAddFB2(drm_fd, cw, ch, DRM_FORMAT_RGB888, hd, pi, of, &fb, 0);
                if (rr) { printf("FAIL addfb rgb %d: %s\n", i, strerror(errno)); return -1; }
                cap[i].fb = fb;
                if (verbose) printf("rgb buf%d fb=%u pitch=%u\n", i, fb, bpl);
            }
        }
        if (i < frame_n) {
            if (ioctl(dec_fd, VIDIOC_QBUF, &b)) { printf("FAIL QBUF cap %d: %s\n", i, strerror(errno)); return -1; }
        }
    }
    memset(&rb, 0, sizeof rb);
    rb.count = OUT_N; rb.type = V4L2_BUF_TYPE_VIDEO_OUTPUT; rb.memory = V4L2_MEMORY_MMAP;
    if (ioctl(dec_fd, VIDIOC_REQBUFS, &rb)) { printf("FAIL REQBUFS out: %s\n", strerror(errno)); return -1; }
    out_n = rb.count;
    for (int i = 0; i < out_n; i++) {
        struct v4l2_buffer b;
        memset(&b, 0, sizeof b);
        b.type = V4L2_BUF_TYPE_VIDEO_OUTPUT; b.memory = V4L2_MEMORY_MMAP; b.index = i;
        if (ioctl(dec_fd, VIDIOC_QUERYBUF, &b)) { printf("FAIL QUERYBUF out %d\n", i); return -1; }
        olen[i] = b.length;
        omap[i] = mmap(NULL, b.length, PROT_READ | PROT_WRITE, MAP_SHARED, dec_fd, b.m.offset);
        if (omap[i] == MAP_FAILED) { printf("FAIL mmap out %d: %s\n", i, strerror(errno)); return -1; }
    }
    /* phys 地址 (vw_v4l2 buf_init 打到 dmesg) */
    unsigned long phys[CAP_MAX] = {0};
    if (!rgb_mode && !vd1_mode && get_phys_from_dmesg(cap_n, phys)) { printf("FAIL: no dma addr in dmesg\n"); return -1; }
    for (int i = 0; i < cap_n; i++) cap[i].phys = phys[i];
    if (verbose) printf("phys buf0=0x%lx buf1=0x%lx dst0=0x%lx dst1=0x%lx\n",
                        cap[0].phys, cap[1].phys, cap[frame_n].phys, cap[frame_n + 1].phys);

    enum v4l2_buf_type t = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    if (ioctl(dec_fd, VIDIOC_STREAMON, &t)) { printf("FAIL STREAMON cap\n"); return -1; }
    t = V4L2_BUF_TYPE_VIDEO_OUTPUT;
    if (ioctl(dec_fd, VIDIOC_STREAMON, &t)) { printf("FAIL STREAMON out\n"); return -1; }
    return 0;
}

static int ge2d_init(void)
{
    g2d_fd = open("/dev/ge2d", O_RDWR);
    if (g2d_fd < 0) { printf("FAIL open /dev/ge2d: %s\n", strerror(errno)); return -1; }
    struct ge2d_canvas_arg ca;
    for (int i = 0; i < frame_n; i++) {
        ca.addr = (unsigned)cap[i].phys; ca.w = bpl; ca.h = ch; ca.index = 0;
        if (ioctl(g2d_fd, GE2D_CANVAS_ALLOC, &ca)) { printf("FAIL cv Y %d\n", i); return -1; }
        cv_y[i] = ca.index;
        ca.addr = (unsigned)(cap[i].phys + (unsigned long)bpl * ch); ca.w = bpl; ca.h = ch / 2; ca.index = 0;
        if (ioctl(g2d_fd, GE2D_CANVAS_ALLOC, &ca)) { printf("FAIL cv UV %d\n", i); return -1; }
        cv_uv[i] = ca.index;
    }
    for (int k = 0; k < 2; k++) {
        ca.addr = (unsigned)dumb_phys[k]; ca.w = dumb_pitch[k]; ca.h = FBH; ca.index = 0;
        if (ioctl(g2d_fd, GE2D_CANVAS_ALLOC, &ca)) { printf("FAIL cv DST %d\n", k); return -1; }
        cv_dst[k] = ca.index;
    }
    if (verbose) printf("GE2D canvases: Y0=%u UV0=%u ... DST=%u/%u\n", cv_y[0], cv_uv[0], cv_dst[0], cv_dst[1]);
    return 0;
}

static int ge2d_convert(int src_i, int dst_k)
{
    config_para_ex_t c;
    memset(&c, 0, sizeof c);
    c.src_para.canvas_index = cv_y[src_i] | (cv_uv[src_i] << 8);
    c.src_para.mem_type = CANVAS_TYPE_INVALID;
    c.src_para.format = GE2D_FORMAT_M24_NV12 | GE2D_LITTLE_ENDIAN;
    c.src_para.width = SW; c.src_para.height = SH;
    c.src2_para.mem_type = CANVAS_TYPE_INVALID;
    c.dst_para.canvas_index = cv_dst[dst_k];
    c.dst_para.mem_type = CANVAS_TYPE_INVALID;
    c.dst_para.format = bpp16 ? GE2D_FORMAT_S16_RGB_565 : GE2D_FORMAT_S24_BGR;
    c.dst_para.width = FBW; c.dst_para.height = FBH;
    double tg0 = now_s();
    if (ioctl(g2d_fd, GE2D_CONFIG_EX, &c)) return -1;
    t_gcfg += now_s() - tg0;
    ge2d_para_t p;
    memset(&p, 0, sizeof p);
    p.src1_rect.x = 0; p.src1_rect.y = 0; p.src1_rect.w = SW; p.src1_rect.h = SH;
    p.dst_rect.x = 0; p.dst_rect.y = 0; p.dst_rect.w = FBW; p.dst_rect.h = FBH;
    double tg1 = now_s();
    if (use_blit) {
        if (ioctl(g2d_fd, GE2D_BLIT_NOALPHA, &p)) return -1;
    } else {
        if (ioctl(g2d_fd, GE2D_STRETCHBLIT_NOALPHA, &p)) return -1;
    }
    t_gblt += now_s() - tg1;
    return 0;
}

/* 建 2 个 1920x1080 24bpp dumb buffer, 并用一次 commit 从 dmesg 拿它的 DMA 地址 */
static unsigned long dmesg_last_canvas_addr(void)
{
    FILE *p = popen("dmesg | grep 'PICO72DBG-CANVAS' | tail -1", "r");
    char line[256];
    unsigned long addr = 0;
    if (!p) return 0;
    if (fgets(line, sizeof line, p)) {
        char *q = strstr(line, "addr=0x");
        if (q) addr = strtoul(q + 5, NULL, 16);
    }
    pclose(p);
    return addr;
}

static int kms_commit_simple(uint32_t fb, int w, int h, int with_mode)
{
    drmModeAtomicReq *req = drmModeAtomicAlloc();
    uint32_t p, blob = 0;
    if (with_mode) {
        drmModeCreatePropertyBlob(drm_fd, &gmode, sizeof gmode, &blob);
        if ((p = pid_of(DRM_MODE_OBJECT_CRTC, crtc_id, "MODE_ID"))) drmModeAtomicAddProperty(req, crtc_id, p, blob);
        if ((p = pid_of(DRM_MODE_OBJECT_CRTC, crtc_id, "ACTIVE"))) drmModeAtomicAddProperty(req, crtc_id, p, 1);
        if ((p = pid_of(DRM_MODE_OBJECT_CONNECTOR, conn_id, "CRTC_ID"))) drmModeAtomicAddProperty(req, conn_id, p, crtc_id);
    }
    if ((p = pid_of(DRM_MODE_OBJECT_PLANE, pri_id, "CRTC_ID"))) drmModeAtomicAddProperty(req, pri_id, p, crtc_id);
    if ((p = pid_of(DRM_MODE_OBJECT_PLANE, pri_id, "FB_ID"))) drmModeAtomicAddProperty(req, pri_id, p, fb);
    if ((p = pid_of(DRM_MODE_OBJECT_PLANE, pri_id, "SRC_X"))) drmModeAtomicAddProperty(req, pri_id, p, 0);
    if ((p = pid_of(DRM_MODE_OBJECT_PLANE, pri_id, "SRC_Y"))) drmModeAtomicAddProperty(req, pri_id, p, 0);
    if ((p = pid_of(DRM_MODE_OBJECT_PLANE, pri_id, "SRC_W"))) drmModeAtomicAddProperty(req, pri_id, p, (uint64_t)w << 16);
    if ((p = pid_of(DRM_MODE_OBJECT_PLANE, pri_id, "SRC_H"))) drmModeAtomicAddProperty(req, pri_id, p, (uint64_t)h << 16);
    if ((p = pid_of(DRM_MODE_OBJECT_PLANE, pri_id, "CRTC_X"))) drmModeAtomicAddProperty(req, pri_id, p, 0);
    if ((p = pid_of(DRM_MODE_OBJECT_PLANE, pri_id, "CRTC_Y"))) drmModeAtomicAddProperty(req, pri_id, p, 0);
    if ((p = pid_of(DRM_MODE_OBJECT_PLANE, pri_id, "CRTC_W"))) drmModeAtomicAddProperty(req, pri_id, p, gmode.hdisplay);
    if ((p = pid_of(DRM_MODE_OBJECT_PLANE, pri_id, "CRTC_H"))) drmModeAtomicAddProperty(req, pri_id, p, gmode.vdisplay);
    int r = drmModeAtomicCommit(drm_fd, req, with_mode ? DRM_MODE_ATOMIC_ALLOW_MODESET : 0, NULL);
    drmModeAtomicFree(req);
    return r;
}

static int dumb_init(void)
{
    for (int k = 0; k < 2; k++) {
        struct drm_mode_create_dumb cd;
        memset(&cd, 0, sizeof cd);
        cd.width = FBW; cd.height = FBH; cd.bpp = bpp16 ? 16 : 24;
        if (drmIoctl(drm_fd, DRM_IOCTL_MODE_CREATE_DUMB, &cd)) { printf("FAIL dumb%d: %s\n", k, strerror(errno)); return -1; }
        struct drm_mode_map_dumb md; memset(&md, 0, sizeof md); md.handle = cd.handle;
        if (drmIoctl(drm_fd, DRM_IOCTL_MODE_MAP_DUMB, &md)) { printf("FAIL mapdumb\n"); return -1; }
        void *m = mmap(NULL, cd.size, PROT_READ | PROT_WRITE, MAP_SHARED, drm_fd, md.offset);
        if (m == MAP_FAILED) { printf("FAIL mmap dumb\n"); return -1; }
        memset(m, 0, cd.size);
        dumb_map[k] = m;
        dumb_pitch[k] = cd.pitch;
        int depth = bpp16 ? 16 : 24;
        if (drmModeAddFB(drm_fd, FBW, FBH, depth, cd.bpp, cd.pitch, cd.handle, &dumb_fb[k])) {
            printf("FAIL addfb dumb%d: %s\n", k, strerror(errno)); return -1;
        }
        if (k == 0) {
            int r = kms_commit_simple(dumb_fb[0], FBW, FBH, 1);
            if (r) printf("WARN initial commit: %s\n", strerror(errno));
        } else {
            int r = kms_commit_simple(dumb_fb[1], FBW, FBH, 0);
            if (r) printf("WARN commit1: %s\n", strerror(errno));
        }
        usleep(120000);
        dumb_phys[k] = dmesg_last_canvas_addr();
        printf("dumb%d fb=%u pitch=%u phys=0x%lx\n", k, dumb_fb[k], dumb_pitch[k], dumb_phys[k]);
        if (!dumb_phys[k]) { printf("FAIL no phys from dmesg for dumb%d\n", k); return -1; }
    }
    return 0;
}


/* 释放所有 canvas（GE2D_CANVAS_FREE），进程退出/被杀时必须调用，否则 canvas 池泄漏 */
static void ge2d_cleanup(void)
{
    unsigned int idx;
    if (g2d_fd < 0) return;
    for (int i = 0; i < frame_n; i++) {
        idx = cv_y[i]; ioctl(g2d_fd, GE2D_CANVAS_FREE, &idx);
        idx = cv_uv[i]; ioctl(g2d_fd, GE2D_CANVAS_FREE, &idx);
    }
    for (int k = 0; k < 2; k++) {
        idx = cv_dst[k]; ioctl(g2d_fd, GE2D_CANVAS_FREE, &idx);
    }
    g2d_fd = -1;
}

static void sig_cleanup(int sig)
{
    (void)sig;
    ge2d_cleanup();
    _exit(0);
}

/* ================== gplay: GStreamer demux/parse (+audio) -> our V4L2 harddec -> GE2D -> primary plane ================== */
#include <gst/gst.h>
#include <gst/app/gstappsink.h>

static GstElement *pipeline = NULL, *appsink_v = NULL;
static int audio_enable = 1;
static int nodisp = 0;
static int ge2d_bench = 0;
static char audio_dev[64] = "plughw:0,0";
static GstElement *vol_elem = NULL;
static int mute_state = -1;
static const char *mute_file = "/root/tv_mute";
static double t_mute_chk = 0;
static int read_mute_file(void)
{
    FILE *f = fopen(mute_file, "r");
    if (!f) return 0;
    int c = fgetc(f);
    fclose(f);
    return (c == '1') ? 1 : 0;
}
static long n_dropped = 0, n_samples = 0, n_dispdrop = 0;
static double maxgap = 0; static int gapn = 0; static double t_lastdisp = 0;
static double frame_dt = 1.0 / 30.0;
static int force_fps = 0;
static double t_ge2d = 0, t_commit = 0;

static long n_ge2d = 0;

static void audio_pad_added(GstElement *d, GstPad *pad, gpointer data);

static int probe_done = 0;
static GstPad *probe_pad = NULL;

static int probe_try(void)
{
    if (probe_done) return 1;
    if (!probe_pad) return 0;
    GstCaps *caps = gst_pad_get_current_caps(probe_pad);
    if (!caps) caps = gst_pad_query_caps(probe_pad, NULL);
    if (!caps) return 0;
    const GstStructure *st = gst_caps_get_structure(caps, 0);
    int w = 0, h = 0, fn = 0, fd = 0;
    const char *name = gst_structure_get_name(st);
    if (name && !strncmp(name, "video/", 6)) {
        gst_structure_get_int(st, "width", &w);
        gst_structure_get_int(st, "height", &h);
        if (w > 0 && h > 0) {
            SW = w; SH = h;
            if (gst_structure_get_fraction(st, "framerate", &fn, &fd) && fn > 0 && fd > 0)
                frame_dt = (double)fd / (double)fn;
            probe_done = 1;
        }
    }
    gst_caps_unref(caps);
    return probe_done;
}

static void probe_pad_added(GstElement *src, GstPad *pad, gpointer data)
{
    (void)src; (void)data;
    if (probe_pad) return;
    GstCaps *caps = gst_pad_get_current_caps(pad);
    if (!caps) caps = gst_pad_query_caps(pad, NULL);
    const char *name = caps ? gst_structure_get_name(gst_caps_get_structure(caps, 0)) : "?";
    if (caps) gst_caps_unref(caps);
    if (name && !strncmp(name, "video/", 6)) {
        probe_pad = (GstPad *)gst_object_ref(pad);
        probe_try();
    }
}

static void on_pad_added(GstElement *src, GstPad *pad, gpointer data)
{
    (void)src; (void)data;
    GstCaps *caps = gst_pad_get_current_caps(pad);
    if (!caps) caps = gst_pad_query_caps(pad, NULL);
    const char *name = caps ? gst_structure_get_name(gst_caps_get_structure(caps, 0)) : "?";
    if (verbose) printf("pad-added: %s\n", name ? name : "?");

    if (name && !strncmp(name, "video/", 6)) {
        GstElement *cf = gst_element_factory_make("capsfilter", NULL);
        GstElement *as = gst_element_factory_make("appsink", NULL);
        GstCaps *vc = gst_caps_new_simple("video/x-h264",
                                          "stream-format", G_TYPE_STRING, "byte-stream",
                                          "alignment", G_TYPE_STRING, "au", NULL);
        g_object_set(cf, "caps", vc, NULL);
        gst_caps_unref(vc);
        g_object_set(as, "sync", FALSE, "max-buffers", 4, "drop", FALSE,
                     "emit-signals", FALSE, "async", FALSE, NULL);
        gst_bin_add_many(GST_BIN(pipeline), cf, as, NULL);
        gst_element_link(cf, as);
        gst_element_sync_state_with_parent(cf);
        gst_element_sync_state_with_parent(as);
        appsink_v = as;
        GstPad *sinkpad = gst_element_get_static_pad(cf, "sink");
        GstPadLinkReturn lr = gst_pad_link(pad, sinkpad);
        gst_object_unref(sinkpad);
        if (verbose) printf("video link lr=%d\n", lr);
        if (caps) gst_caps_unref(caps);
        return;
    }
    if (audio_enable && name && !strncmp(name, "audio/", 6)) {
        GstElement *db = gst_element_factory_make("decodebin", NULL);
        gst_bin_add(GST_BIN(pipeline), db);
        g_signal_connect(db, "pad-added", G_CALLBACK(audio_pad_added), NULL);
        gst_element_sync_state_with_parent(db);
        GstPad *sinkpad = gst_element_get_static_pad(db, "sink");
        gst_pad_link(pad, sinkpad);
        gst_object_unref(sinkpad);
        if (verbose) printf("audio branch attached (decodebin)\n");
    }
    if (caps) gst_caps_unref(caps);
}

static void audio_pad_added(GstElement *d, GstPad *pad, gpointer data)
{
    (void)d; (void)data;
    GstCaps *caps = gst_pad_get_current_caps(pad);
    const char *name = caps ? gst_structure_get_name(gst_caps_get_structure(caps, 0)) : "?";
    if (caps) gst_caps_unref(caps);
    if (!name || strncmp(name, "audio/", 6)) return;

    GstElement *conv = gst_element_factory_make("audioconvert", NULL);
    GstElement *res = gst_element_factory_make("audioresample", NULL);
    GstElement *vol = gst_element_factory_make("volume", NULL);
    GstElement *sink = gst_element_factory_make("alsasink", NULL);
    if (!conv || !res || !vol || !sink) { printf("WARN no audio sink elements\n"); return; }
    g_object_set(sink, "device", audio_dev, "sync", TRUE, NULL);
    if (mute_state < 0) mute_state = read_mute_file();
    g_object_set(vol, "mute", mute_state ? TRUE : FALSE, NULL);
    vol_elem = vol;
    gst_bin_add_many(GST_BIN(pipeline), conv, res, vol, sink, NULL);
    gst_element_link_many(conv, res, vol, sink, NULL);
    gst_element_sync_state_with_parent(conv);
    gst_element_sync_state_with_parent(res);
    gst_element_sync_state_with_parent(vol);
    gst_element_sync_state_with_parent(sink);
    GstPad *sp = gst_element_get_static_pad(conv, "sink");
    gst_pad_link(pad, sp);
    gst_object_unref(sp);
    if (verbose) printf("audio sink: %s\n", audio_dev);
}


static void link_to_parsebin(GstElement *src, GstPad *pad, gpointer data)
{
    GstElement *pb = (GstElement *)data;
    GstPad *sp = gst_element_get_static_pad(pb, "sink");
    if (sp) {
        GstPadLinkReturn lr = gst_pad_link(pad, sp);
        if (verbose) printf("hls pad-added link lr=%d\n", lr);
        gst_object_unref(sp);
    }
}

/* --- RTSP: rtspsrc -> rtph264depay -> h264parse (打包成 bin) --- */
static void rtsp_pad_added(GstElement *rs, GstPad *pad, gpointer data)
{
    GstElement *dep = GST_ELEMENT(data);
    GstCaps *caps = gst_pad_get_current_caps(pad);
    if (!caps) caps = gst_pad_query_caps(pad, NULL);
    const GstStructure *st = caps ? gst_caps_get_structure(caps, 0) : NULL;
    const char *enc = st ? gst_structure_get_string(st, "encoding-name") : NULL;
    if (verbose) printf("rtsp pad-added enc=%s\n", enc ? enc : "?");
    if (enc && !strcasecmp(enc, "H264")) {
        GstPad *sink = gst_element_request_pad_simple(dep, "sink");
        if (sink) {
            GstPadLinkReturn lr = gst_pad_link(pad, sink);
            if (verbose) printf("rtsp link rtp->depay lr=%d\n", lr);
            gst_object_unref(sink);
        } else if (verbose) printf("WARN rtsp request_pad sink failed\n");
    }
    if (caps) gst_caps_unref(caps);
}

static GstElement *rtsp_bin_new(const char *url)
{
    GstElement *bin = gst_bin_new("rtspbin");
    GstElement *rs = gst_element_factory_make("rtspsrc", NULL);
    GstElement *dep = gst_element_factory_make("rtph264depay", NULL);
    GstElement *par = gst_element_factory_make("h264parse", NULL);
    if (!bin || !rs || !dep || !par) { printf("FAIL rtsp elements (rtspsrc/rtph264depay/h264parse)\n"); return NULL; }
    /* protocols: 1=UDP only (这台相机 TCP 会被拒) */
    g_object_set(rs, "location", url, "protocols", 1, "latency", 200, NULL);
    gst_bin_add_many(GST_BIN(bin), rs, dep, par, NULL);
    g_signal_connect(rs, "pad-added", G_CALLBACK(rtsp_pad_added), dep);
    if (!gst_element_link(dep, par)) printf("WARN rtsp depay->h264parse link fail\n");
    GstPad *sp = gst_element_get_static_pad(par, "src");
    GstPad *gp = gst_ghost_pad_new("src", sp);
    gst_element_add_pad(bin, gp);
    gst_object_unref(sp);
    return bin;
}

/* --- URL/HLS: http(s) -> souphttpsrc (+ hlsdemux for .m3u8) --- */
static GstElement *gplay_src_new(const char *path, GstElement **hls_out)
{
    GstElement *src = NULL;
    *hls_out = NULL;
    if (!strncmp(path, "rtsp://", 7) || !strncmp(path, "rtsps://", 8)) {
        return rtsp_bin_new(path);
    }
    /* udp://[host]:port  -> udpsrc (MPEG-TS) , 配合 ffmpeg -c copy 转出来的 TS 流 */
    if (!strncmp(path, "udp://", 6)) {
        const char *p = strrchr(path, ':');
        int port = p ? atoi(p + 1) : 5000;
        src = gst_element_factory_make("udpsrc", NULL);
        if (src) {
            GstCaps *ucaps = gst_caps_new_simple("video/mpegts",
                "systemstream", G_TYPE_BOOLEAN, TRUE,
                "packetsize", G_TYPE_INT, 188, NULL);
            g_object_set(src, "port", port, "caps", ucaps, NULL);
            gst_caps_unref(ucaps);
            if (verbose) printf("udpsrc port %d (mpegts)\n", port);
        }
        return src;
    }
    if (!strncmp(path, "http://", 7) || !strncmp(path, "https://", 8)) {
        src = gst_element_factory_make("souphttpsrc", NULL);
        if (src) g_object_set(src, "location", path, NULL);
        size_t n = strlen(path);
        const char *q = strchr(path, '?');
        if (q) n = (size_t)(q - path);
        if (n >= 5 && !strncmp(path + n - 5, ".m3u8", 5)) {
            GstElement *h = gst_element_factory_make("hlsdemux", NULL);
            if (h) *hls_out = h;
        }
    } else {
        src = gst_element_factory_make("filesrc", NULL);
        if (src) g_object_set(src, "location", path, NULL);
    }
    return src;
}

int main(int argc, char **argv)
{
    const char *path = NULL;
    long maxframes = -1; int hold = 3; int plane_scale = 0;
    for (int i = 1; i < argc; i++) {
        if (argv[i][0] != '-') { if (!path) path = argv[i]; continue; }
        if (!strcmp(argv[i], "--dw") && i + 1 < argc) DW = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--dh") && i + 1 < argc) DH = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--frames") && i + 1 < argc) maxframes = atol(argv[++i]);
        else if (!strcmp(argv[i], "--hold") && i + 1 < argc) hold = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--quiet")) verbose = 0;
        else if (!strcmp(argv[i], "--no-audio")) audio_enable = 0;
        else if (!strcmp(argv[i], "--nodisp")) nodisp = 1;
        else if (!strcmp(argv[i], "--bpp16")) bpp16 = 1;
        else if (!strcmp(argv[i], "--rgb")) rgb_mode = 1;
        else if (!strcmp(argv[i], "--norgb")) rgb_mode = 0;
        else if (!strcmp(argv[i], "--vd1")) vd1_mode = 1;
        else if (!strcmp(argv[i], "--vrefresh") && i + 1 < argc) want_vrefresh = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--latency") && i + 1 < argc) start_delay = atoi(argv[++i]) / 1000.0;        else if (!strcmp(argv[i], "--blit")) use_blit = 1;
        else if (!strcmp(argv[i], "--fps") && i + 1 < argc) force_fps = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--capn") && i + 1 < argc) { cap_n = atoi(argv[++i]); frame_n = cap_n - 2; }
        else if (!strcmp(argv[i], "--ge2dbench") && i + 1 < argc) ge2d_bench = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--plane-scale")) plane_scale = 1;
        else if (!strcmp(argv[i], "--audio")) audio_enable = 1;
        else if (!strcmp(argv[i], "--audio-dev") && i + 1 < argc) strncpy(audio_dev, argv[++i], sizeof audio_dev - 1);
        else if (!strcmp(argv[i], "--sw") && i + 1 < argc) SW = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--sh") && i + 1 < argc) SH = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--dump") && i + 1 < argc) dump_frame = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--dumppath") && i + 1 < argc) strncpy(dump_path, argv[++i], sizeof dump_path - 1);
    }
    if (!path) { printf("usage: %s <file|uri> [--no-audio] [--dw W --dh H] [--frames N] [--audio-dev plughw:0,0]\n", argv[0]); return 1; }
    if (rgb_mode && !vd1_mode && !probe_bgr24()) { rgb_mode = 0; if (verbose) printf("driver sem BGR24 -> caminho antigo (GE2D userland)\n"); }
    setvbuf(stdout, NULL, _IONBF, 0);

    gst_init(NULL, NULL);

    /* ---- 阶段1: 预探测 caps (海外源偶发回源慢 -> 重试 3 次) ---- */
    for (int pa = 0; pa < 3 && !probe_done; pa++) {
        if (probe_pad) { gst_object_unref(probe_pad); probe_pad = NULL; }
        GstElement *pr = gst_pipeline_new("probe");
        GstElement *phls = NULL;
        GstElement *pps = gplay_src_new(path, &phls);
        GstElement *ppb = gst_element_factory_make("parsebin", NULL);
        if (!pps || !ppb) { printf("FAIL probe elements\n"); return 1; }
        gst_bin_add_many(GST_BIN(pr), pps, ppb, NULL);
        if (phls) {
            gst_bin_add(GST_BIN(pr), phls);
            g_signal_connect(phls, "pad-added", G_CALLBACK(link_to_parsebin), ppb);
            gst_element_link(pps, phls);
        } else {
            gst_element_link(pps, ppb);
        }
        g_signal_connect(ppb, "pad-added", G_CALLBACK(probe_pad_added), NULL);
        gst_element_set_state(pr, GST_STATE_PLAYING);
        double t_p = now_s();
        while (!probe_done && now_s() - t_p < 10.0) { probe_try(); usleep(20000); }
        gst_element_set_state(pr, GST_STATE_NULL);
        gst_object_unref(pr);
        if (!probe_done && verbose) printf("probe 第 %d 次失败, 重试\n", pa + 1);
    }
    if (!probe_done) { printf("FAIL probe caps\n"); return 1; }
    if (force_fps > 0) { frame_dt = 1.0 / (double)force_fps; printf("force fps=%d\n", force_fps); }
    if (verbose) printf("GPLAY caps: %dx%d  frame_dt=%.4f s (%.1f fps)\n", SW, SH, frame_dt, 1.0 / frame_dt);

    /* 帧率匹配刷新率: 25/50fps 源用 50Hz 模式 (25 整除 50), 30/60fps 用 60Hz.
     * 60Hz 放 25fps 会把帧间隔量化成 33/50ms 交替, 看起来轻微抖. */
    if (!want_vrefresh) {
        double f = 1.0 / frame_dt;
        want_vrefresh = (f <= 28.0) ? 50 : 60;
        if (verbose) printf("auto vrefresh: %d Hz (source %.1f fps)\n", want_vrefresh, f);
    }

    if (plane_scale) { FBW = SW; FBH = SH; } else { FBW = DW; FBH = DH; }
    if (verbose) printf("GE2D out %dx%d -> plane %dx%d (%s)\n", FBW, FBH, DW, DH,
                        plane_scale ? "plane-scale" : "ge2d-scale");

    if (kms_init()) return 1;
    if (rgb_mode || vd1_mode) {
        if (dec_init(SW, SH)) return 1;
        if (vd1_mode) {
            if (!ov_id) { printf("FAIL no NV12 overlay plane (VD1)\n"); return 1; }
            if (kms_commit_vd1(cap[0].fb, cw, ch, 1)) printf("WARN initial commit vd1: %s\n", strerror(errno));
        } else if (kms_commit_simple(cap[0].fb, cw, ch, 1)) printf("WARN initial commit rgb: %s\n", strerror(errno));
        usleep(120000);
    } else {
        if (dumb_init()) return 1;
        if (dec_init(SW, SH)) return 1;
        if (ge2d_init()) return 1;
        atexit(ge2d_cleanup);
    }
    if (ge2d_bench > 0) {
        double tb0 = now_s();
        t_gcfg = t_gblt = 0;
        for (int i = 0; i < ge2d_bench; i++) ge2d_convert(0, i & 1);
        double tb1 = now_s();
        printf("GE2DBENCH %dx%d -> %dx%d  %d iters, total %.1fms, avg %.2fms (cfg %.2fms + blt %.2fms)\n",
               SW, SH, FBW, FBH, ge2d_bench, (tb1 - tb0) * 1000, (tb1 - tb0) * 1000 / ge2d_bench,
               t_gcfg * 1000 / ge2d_bench, t_gblt * 1000 / ge2d_bench);
        return 0;
    }
    signal(SIGTERM, sig_cleanup);
    signal(SIGINT, sig_cleanup);

    /* ---- 阶段2: 建真正的 pipeline 并开始播放 (音视频同一时刻起跑) ---- */
    pipeline = gst_pipeline_new("gplay");
    GstElement *hlsd = NULL;
    GstElement *src = gplay_src_new(path, &hlsd);
    GstElement *pb = gst_element_factory_make("parsebin", NULL);
    if (!src || !pb) { printf("FAIL gst elements\n"); return 1; }
    gst_bin_add_many(GST_BIN(pipeline), src, pb, NULL);
    if (hlsd) {
        /* gplay-buf-queue: hlsdemux -> queue(25s) -> parsebin，让 demuxer 提前下载分段 */
        GstElement *bq = gst_element_factory_make("queue", NULL);
        gst_bin_add(GST_BIN(pipeline), hlsd);
        if (bq) {
            g_object_set(bq, "max-size-bytes", 0, "max-size-buffers", 0,
                         "max-size-time", (guint64)25 * GST_SECOND, NULL);
            gst_bin_add(GST_BIN(pipeline), bq);
            g_signal_connect(hlsd, "pad-added", G_CALLBACK(link_to_parsebin), bq);
            if (!gst_element_link(bq, pb)) printf("WARN bufq link fail\n");
            if (verbose) printf("buffer queue: 25 s\n");
        } else {
            g_signal_connect(hlsd, "pad-added", G_CALLBACK(link_to_parsebin), pb);
        }
        gst_element_link(src, hlsd);
    } else {
        gst_element_link(src, pb);
    }
    g_signal_connect(pb, "pad-added", G_CALLBACK(on_pad_added), NULL);
    if (gst_element_set_state(pipeline, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE) {
        printf("FAIL pipeline state\n"); return 1;
    }

    /* 等 appsink 出现 + 第一条样本 */
    GstSample *cur = NULL;
    double t_wait = now_s();
    while (!appsink_v) { usleep(5000); if (now_s() - t_wait > 10.0) { printf("FAIL no appsink\n"); return 1; } }
    while (!cur) {
        cur = gst_app_sink_try_pull_sample(GST_APP_SINK(appsink_v), 200 * GST_MSECOND);
        if (!cur && gst_app_sink_is_eos(GST_APP_SINK(appsink_v))) { printf("FAIL empty stream\n"); return 1; }
    }
    {
        /* probe 时 pad 刚加, framerate 可能还没解析出来 -> 用第一条样本的 caps 再取一次 */
        GstCaps *caps = gst_sample_get_caps(cur);
        if (caps) {
            const GstStructure *st = gst_caps_get_structure(caps, 0);
            int fn = 0, fd = 0;
            if (force_fps <= 0 && gst_structure_get_fraction(st, "framerate", &fn, &fd) && fn > 0 && fd > 0)
                frame_dt = (double)fd / (double)fn;
        }
        if (force_fps <= 0 && verbose) printf("frame_dt=%.4f s (%.1f fps)\n", frame_dt, 1.0 / frame_dt);
    }

    int out_free[OUT_N], out_nfree = 0;
    for (int i = 0; i < out_n; i++) out_free[out_nfree++] = i;

    long frames = 0;
    int dbl = 0, eos_sent = 0, idle_ticks = 0;
    double t0 = now_s() + start_delay, t_last = now_s(), t_real0 = now_s();
    double t_feed = 0, t_poll = 0;
    long f_last = 0;
    long n_feed = 0;
    size_t cur_off = 0;
    GstBuffer *cur_buf = NULL;
    GstMapInfo cur_map;
    int cur_mapped = 0;

    for (;;) {
        struct pollfd pfd = { dec_fd, POLLIN | POLLOUT, 0 };
        int timeout = (eos_sent || (cur && out_nfree > 0)) ? 20 : 50;
        int pr = poll(&pfd, 1, timeout);
        if (pr < 0) { printf("poll: %s\n", strerror(errno)); break; }
        {
            static double t_dbg = 0;
            double nd_ = now_s();
            if (t_dbg == 0) t_dbg = nd_;
            if (nd_ - t_dbg >= 1.0) {
                t_dbg = nd_;
                if (verbose) printf("[stat] frames=%ld samples=%ld outfree=%d cur=%d cur_off=%zu pr=%d rev=%x maxgap=%.0fms gapn=%d skip=%ld\n",
                                    frames, n_samples, out_nfree, cur ? 1 : 0, cur_off, pr, (unsigned)pfd.revents,
                                    maxgap * 1000.0, gapn, n_dispdrop);
                maxgap = 0; gapn = 0;
            }
        }
        /* 静音键: 每 0.15s 看一次 /root/tv_mute (1=静音) */
        {
            double nm = now_s();
            if (nm - t_mute_chk > 0.15) {
                t_mute_chk = nm;
                int m = read_mute_file();
                if (mute_state < 0) mute_state = m;
                if (m != mute_state) {
                    mute_state = m;
                    if (vol_elem) {
                        g_object_set(vol_elem, "mute", m ? TRUE : FALSE, NULL);
                        printf("MUTE %s\n", m ? "on" : "off");
                    }
                }
            }
        }

        /* 息屏/亮屏: 每 0.2s 看一次 /root/tv_screen ("0"=息屏) */
        {
            double ns_ = now_s();
            if (ns_ - t_scr_chk > 0.2) {
                t_scr_chk = ns_;
                int on = read_screen_on();
                if (!on && !screen_off) {
                    int sr = kms_screen_off();
                    screen_off = 1;
                    printf("SCREEN off rc=%d (%s)\n", sr, sr ? strerror(errno) : "ok");
                } else if (on && screen_off) {
                    screen_off = 0;
                    int sr = kms_screen_on();
                    t0 = now_s() + start_delay - frames * frame_dt;   /* 重排时间轴，避免亮屏瞬间跳帧 */
                    printf("SCREEN on rc=%d (%s)\n", sr, sr ? strerror(errno) : "ok");
                }
            }
        }

        /* 输出队列回收 */
        if (pfd.revents & (POLLOUT | POLLERR | POLLNVAL)) {
            struct v4l2_buffer ob;
            memset(&ob, 0, sizeof ob);
            ob.type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
            ob.memory = V4L2_MEMORY_MMAP;
            /* 注意: dec_fd 是阻塞 fd, 每次 POLLOUT 只能 DQBUF 一帧,
             * 否则第二次 DQBUF 会在队列空时永久阻塞（之前卡死就是这个） */
            if (out_nfree < out_n && ioctl(dec_fd, VIDIOC_DQBUF, &ob) == 0) {
                if (out_nfree < OUT_N) out_free[out_nfree++] = ob.index;
            }
        }

        /* 没样本时随时补拉（关键：pull 可能暂时为空） */
        if (!cur && !eos_sent) {
            cur = gst_app_sink_try_pull_sample(GST_APP_SINK(appsink_v), 0);
            if (cur) cur_off = 0;
        }
        /* 喂数据：不节流，能喂就喂（保持解码器有前瞻） */
        while (!eos_sent && cur && out_nfree > 0) {
            if (!cur_mapped) {
                cur_buf = gst_sample_get_buffer(cur);
                if (!cur_buf || !gst_buffer_map(cur_buf, &cur_map, GST_MAP_READ)) { printf("WARN map fail\n"); break; }
                cur_mapped = 1;
            }
            int idx = out_free[--out_nfree];
            size_t nleft = cur_map.size - cur_off;
            size_t chunk = nleft > olen[idx] ? olen[idx] : nleft;
            double tf0 = now_s();
            memcpy(omap[idx], cur_map.data + cur_off, chunk);
            t_feed += now_s() - tf0; n_feed++;
            struct v4l2_buffer b;
            memset(&b, 0, sizeof b);
            b.type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
            b.memory = V4L2_MEMORY_MMAP;
            b.index = idx;
            b.bytesused = chunk;
            if (ioctl(dec_fd, VIDIOC_QBUF, &b)) {
                int e = errno;
                out_free[out_nfree++] = idx;
                if (e == EINVAL || e == EAGAIN) break;
                printf("QBUF out: %s\n", strerror(e));
                return 1;
            }
            cur_off += chunk;
            if (cur_off < cur_map.size) continue;
            n_samples++;
            gst_buffer_unmap(cur_buf, &cur_map);
            cur_mapped = 0;
            gst_sample_unref(cur);
            cur = gst_app_sink_try_pull_sample(GST_APP_SINK(appsink_v), 0);
            cur_off = 0;
            if (!cur && gst_app_sink_is_eos(GST_APP_SINK(appsink_v))) break;
        }

        /* 取帧显示（按帧率节流） */
        if (pfd.revents & POLLIN) {
            struct v4l2_buffer b;
            memset(&b, 0, sizeof b);
            b.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
            b.memory = V4L2_MEMORY_MMAP;
            if (ioctl(dec_fd, VIDIOC_DQBUF, &b)) {
                if (errno == EPIPE) { if (verbose) printf("drain done\n"); break; }
                if (errno != EAGAIN) { printf("DQBUF cap: %s\n", strerror(errno)); break; }
            } else {
                int si = b.index;
                if (si >= frame_n) { ioctl(dec_fd, VIDIOC_QBUF, &b); }
                else {
                    double target = t0 + frames * frame_dt;
                    double tn = now_s();
                    if (tn < target) {
                        double d = target - tn;
                        if (d > 0.2) d = 0.2;
                        usleep((useconds_t)(d * 1e6));
                        tn = now_s();
                    }
                    int skip = (tn > target + 0.06);   /* 落后 60ms 以上 -> 丢该帧并重排时间轴 */
                    if (skip) { n_dispdrop++; t0 = tn - frames * frame_dt; }
                    if (!skip && !nodisp && !screen_off) {
                        if (rgb_mode || vd1_mode) {
                            double td0 = now_s();
                            if (dump_frame >= 0 && frames == dump_frame) {
                                FILE *df = fopen(dump_path, "wb");
                                if (df) { fwrite(cap[si].map, 1, (size_t)bpl * ch * (vd1_mode ? 3 : 2) / 2, df); fclose(df);
                                          printf("dumped frame %ld -> %s\n", frames, dump_path); }
                            }
                            double tb = now_s();
                            { int cr = vd1_mode ? kms_commit_vd1(cap[si].fb, cw, ch, 0) : kms_commit(cap[si].fb, cw, ch); if (cr) printf("commit fail: %s\n", strerror(errno)); }
                            double tc = now_s();
                            t_commit += tc - tb; n_ge2d++;
                            { double g = td0 - t_lastdisp; if (t_lastdisp > 0) { if (g > maxgap) maxgap = g; if (g > frame_dt * 1.45) gapn++; } t_lastdisp = td0; }
                            last_screen_fb = cap[si].fb; last_screen_w = cw; last_screen_h = ch;
                        } else {
                            double ta = now_s();
                            if (ge2d_convert(si, dbl)) printf("ge2d_convert fail: %s\n", strerror(errno));
                            double tb = now_s();
                            if (dump_frame >= 0 && frames == dump_frame) {
                                FILE *df = fopen(dump_path, "wb");
                                if (df) { fwrite(dumb_map[dbl], 1, (size_t)dumb_pitch[dbl] * FBH, df); fclose(df);
                                          printf("dumped frame %ld -> %s\n", frames, dump_path); }
                            }
                            { int cr = kms_commit(dumb_fb[dbl], FBW, FBH); if (cr) printf("commit fail: %s\n", strerror(errno)); }
                            double tc = now_s();
                            t_ge2d += tb - ta; t_commit += tc - tb; n_ge2d++;
                            { double g = ta - t_lastdisp; if (t_lastdisp > 0) { if (g > maxgap) maxgap = g; if (g > frame_dt * 1.45) gapn++; } t_lastdisp = ta; }
                            last_screen_fb = dumb_fb[dbl]; last_screen_w = FBW; last_screen_h = FBH;
                            dbl ^= 1;
                        }
                    }
                    frames++;
                    ioctl(dec_fd, VIDIOC_QBUF, &b);
                    idle_ticks = 0;

                    tn = now_s();
                    if (tn - t_last >= 1.0) {
                        if (verbose) printf("  %ld frames, %.1f fps\n", frames, (frames - f_last) / (tn - t_last));
                        t_last = tn; f_last = frames;
                    }
                    if (maxframes > 0 && frames >= maxframes) break;
                    continue;
                }
            }
        }

        /* EOS：等输出队列清空后发 DEC_CMD_STOP */
        if (!eos_sent && !cur && out_nfree == out_n && gst_app_sink_is_eos(GST_APP_SINK(appsink_v))) {
            struct v4l2_decoder_cmd cmd;
            memset(&cmd, 0, sizeof cmd);
            cmd.cmd = V4L2_DEC_CMD_STOP;
            if (ioctl(dec_fd, VIDIOC_DECODER_CMD, &cmd) == 0 && verbose) printf("sent DEC_CMD_STOP\n");
            eos_sent = 1;
        }
        if (eos_sent && pr == 0) {
            if (++idle_ticks > 20) { if (verbose) printf("(end)\n"); break; }
        }
    }
    if (cur_mapped) { gst_buffer_unmap(cur_buf, &cur_map); }
    if (cur) gst_sample_unref(cur);
    double dt = now_s() - t0;
    double dre = now_s() - t_real0;
    printf("=== done: frames=%ld real=%.2f s real_fps=%.1f (timeline %.1f) samples=%ld skipped=%ld ge2d %ld avg %.1fms commit avg %.1fms feed_memcpy avg %.2fms (x%ld) ===\n",
           frames, dre, frames / dre, frames / dt, n_samples, n_dispdrop, n_ge2d,
           n_ge2d ? t_ge2d * 1000 / n_ge2d : 0, n_ge2d ? t_commit * 1000 / n_ge2d : 0,
           n_feed ? t_feed * 1000 / n_feed : 0, n_feed);
    if (n_ge2d) printf("    ge2d split: cfg %.2fms blt %.2fms\n",
                       t_gcfg * 1000 / n_ge2d, t_gblt * 1000 / n_ge2d);
    gst_element_set_state(pipeline, GST_STATE_NULL);
    sleep(hold);
    return 0;
}
