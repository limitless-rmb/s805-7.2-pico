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
#define GE2D_CANVAS_ALLOC           0x46f0
#define GE2D_CANVAS_FREE            0x46f1
#define CANVAS_TYPE_INVALID 3
#define GE2D_LITTLE_ENDIAN  (1 << 24)
#define GE2D_FMT_M24_YUV420SP 0x20207
#define GE2D_COLOR_MAP_NV12 (15 << 20)
#define GE2D_FORMAT_M24_NV12 (GE2D_FMT_M24_YUV420SP | GE2D_COLOR_MAP_NV12)
#define GE2D_FMT_S24_RGB 0x00200
#define GE2D_FORMAT_S24_BGR (GE2D_FMT_S24_RGB | GE2D_LITTLE_ENDIAN | (5 << 20))

struct ge2d_canvas_arg { unsigned int addr, w, h, index; };

struct capbuf {
    void *map;
    size_t len;
    int dmfd;
    uint32_t fb;
    unsigned long phys;
};

static int dec_fd = -1, drm_fd = -1, g2d_fd = -1;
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
        drmModeFreePlane(p);
    }
    drmModeFreePlaneResources(pres);
    if (!pri_id) { printf("FAIL no primary plane\n"); return -1; }
    if (verbose) printf("KMS: mode %dx%d@%d crtc=%u conn=%u primary=%u\n",
                        mode.hdisplay, mode.vdisplay, mode.vrefresh, crtc_id, conn_id, pri_id);
    return 0;
}

static int kms_commit(uint32_t fb, int dw, int dh)
{
    drmModeAtomicReq *req = drmModeAtomicAlloc();
    uint32_t p;
#define ADD(t, o, n, v) do { if (!(p = pid_of(t, o, n))) { \
        printf("  no prop %s on %u\n", n, o); } else \
        drmModeAtomicAddProperty(req, o, p, (uint64_t)(v)); } while (0)
    ADD(DRM_MODE_OBJECT_CRTC, crtc_id, "ACTIVE", 1);
    ADD(DRM_MODE_OBJECT_CONNECTOR, conn_id, "CRTC_ID", crtc_id);
    ADD(DRM_MODE_OBJECT_PLANE, pri_id, "CRTC_ID", crtc_id);
    ADD(DRM_MODE_OBJECT_PLANE, pri_id, "FB_ID", fb);
    ADD(DRM_MODE_OBJECT_PLANE, pri_id, "SRC_W", (uint64_t)dw << 16);
    ADD(DRM_MODE_OBJECT_PLANE, pri_id, "SRC_H", (uint64_t)dh << 16);
    ADD(DRM_MODE_OBJECT_PLANE, pri_id, "CRTC_X", 0);
    ADD(DRM_MODE_OBJECT_PLANE, pri_id, "CRTC_Y", 0);
    ADD(DRM_MODE_OBJECT_PLANE, pri_id, "CRTC_W", DW);
    ADD(DRM_MODE_OBJECT_PLANE, pri_id, "CRTC_H", DH);
    int r = -1;
    for (int t = 0; t < 8; t++) {
        r = drmModeAtomicCommit(drm_fd, req, 0, NULL);
        if (!r || errno != EBUSY) break;
        usleep(1200);
    }
    drmModeAtomicFree(req);
    return r;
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
    f.fmt.pix.pixelformat = V4L2_PIX_FMT_NV12;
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
    if (get_phys_from_dmesg(cap_n, phys)) { printf("FAIL: no dma addr in dmesg\n"); return -1; }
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
        ca.addr = (unsigned)dumb_phys[k]; ca.w = dumb_pitch[k]; ca.h = DH; ca.index = 0;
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
    c.dst_para.format = GE2D_FORMAT_S24_BGR;
    c.dst_para.width = DW; c.dst_para.height = DH;
    if (ioctl(g2d_fd, GE2D_CONFIG_EX, &c)) return -1;
    ge2d_para_t p;
    memset(&p, 0, sizeof p);
    p.src1_rect.x = 0; p.src1_rect.y = 0; p.src1_rect.w = SW; p.src1_rect.h = SH;
    p.dst_rect.x = 0; p.dst_rect.y = 0; p.dst_rect.w = DW; p.dst_rect.h = DH;
    if (ioctl(g2d_fd, GE2D_STRETCHBLIT_NOALPHA, &p)) return -1;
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
        cd.width = DW; cd.height = DH; cd.bpp = 24;
        if (drmIoctl(drm_fd, DRM_IOCTL_MODE_CREATE_DUMB, &cd)) { printf("FAIL dumb%d: %s\n", k, strerror(errno)); return -1; }
        struct drm_mode_map_dumb md; memset(&md, 0, sizeof md); md.handle = cd.handle;
        if (drmIoctl(drm_fd, DRM_IOCTL_MODE_MAP_DUMB, &md)) { printf("FAIL mapdumb\n"); return -1; }
        void *m = mmap(NULL, cd.size, PROT_READ | PROT_WRITE, MAP_SHARED, drm_fd, md.offset);
        if (m == MAP_FAILED) { printf("FAIL mmap dumb\n"); return -1; }
        memset(m, 0, cd.size);
        dumb_map[k] = m;
        dumb_pitch[k] = cd.pitch;
        if (drmModeAddFB(drm_fd, DW, DH, 24, 24, cd.pitch, cd.handle, &dumb_fb[k])) {
            printf("FAIL addfb dumb%d: %s\n", k, strerror(errno)); return -1;
        }
        if (k == 0) {
            int r = kms_commit_simple(dumb_fb[0], DW, DH, 1);
            if (r) printf("WARN initial commit: %s\n", strerror(errno));
        } else {
            int r = kms_commit_simple(dumb_fb[1], DW, DH, 0);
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
int main(int argc, char **argv)
{
    if (argc < 2) { printf("usage: %s file.h264 [--loop] [--frames N] [--dw W --dh H]\n", argv[0]); return 1; }
    const char *path = argv[1];
    int loop = 0; long maxframes = -1; int hold = 3;
    for (int i = 2; i < argc; i++) {
        if (!strcmp(argv[i], "--loop")) loop = 1;
        else if (!strcmp(argv[i], "--frames") && i + 1 < argc) maxframes = atol(argv[++i]);
        else if (!strcmp(argv[i], "--dw") && i + 1 < argc) DW = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--dh") && i + 1 < argc) DH = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--sw") && i + 1 < argc) SW = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--sh") && i + 1 < argc) SH = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--noscale")) noscale = 1;
        else if (!strcmp(argv[i], "--hold") && i + 1 < argc) hold = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--quiet")) verbose = 0;
        else if (!strcmp(argv[i], "--dump") && i + 1 < argc) dump_frame = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--dumppath") && i + 1 < argc) strncpy(dump_path, argv[++i], sizeof dump_path - 1);
    }
    setvbuf(stdout, NULL, _IONBF, 0);
    int ffd = open(path, O_RDONLY);
    if (ffd < 0) { printf("FAIL open %s: %s\n", path, strerror(errno)); return 1; }
    struct stat st; fstat(ffd, &st);
    uint8_t *data = mmap(NULL, st.st_size, PROT_READ, MAP_PRIVATE, ffd, 0);
    if (data == MAP_FAILED) { printf("FAIL mmap file\n"); return 1; }
    size_t fsize = st.st_size;

    if (kms_init()) return 1;
    if (dumb_init()) return 1;
    if (dec_init(SW, SH)) return 1;
    if (ge2d_init()) return 1;
    atexit(ge2d_cleanup);
    signal(SIGTERM, sig_cleanup);
    signal(SIGINT, sig_cleanup);

    size_t fpos = 0;
    long frames = 0, fed = 0, out_pending = 0;
    int eos_sent = 0, stop_feed = 0, dbl = 0;
    double t0 = now_s(), t_last = t0;
    long f_last = 0;
    uint8_t *chunk = malloc(OUT_CHUNK);

    for (;;) {
        struct pollfd pfd = { dec_fd, POLLIN | POLLOUT | POLLPRI, 0 };
        int timeout = (fpos >= fsize && out_pending == 0) ? 1500 : 100;
        int pr = poll(&pfd, 1, timeout);
        if (pr < 0) { printf("poll: %s\n", strerror(errno)); break; }

        if (pfd.revents & POLLOUT) {
            struct v4l2_buffer ob;
            memset(&ob, 0, sizeof ob);
            ob.type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
            ob.memory = V4L2_MEMORY_MMAP;
            if (ioctl(dec_fd, VIDIOC_DQBUF, &ob) == 0 && out_pending > 0) out_pending--;
        }

        while (!stop_feed && out_pending < out_n) {
            if (fpos >= fsize) {
                if (loop) fpos = 0;
                else { stop_feed = 1; break; }
            }
            size_t n = fsize - fpos;
            if (n > OUT_CHUNK) n = OUT_CHUNK;
            memcpy(chunk, data + fpos, n);
            void *dst = omap[out_pending];
            if (n > olen[out_pending]) { printf("chunk too big\n"); return 1; }
            memcpy(dst, chunk, n);
            struct v4l2_buffer b;
            memset(&b, 0, sizeof b);
            b.type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
            b.memory = V4L2_MEMORY_MMAP;
            b.index = out_pending;
            b.bytesused = n;
            if (ioctl(dec_fd, VIDIOC_QBUF, &b)) {
                int e = errno;
                if (e == EINVAL || e == EAGAIN) {
                    if (++feed_retry > 3000) { printf("feed stuck (%s)\n", strerror(e)); return 1; }
                    break;
                }
                printf("QBUF out: %s\n", strerror(e));
                return 1;
            }
            feed_retry = 0;
            fpos += n; fed++; out_pending++;
        }

        if (pfd.revents & POLLIN) {
            struct v4l2_buffer b;
            memset(&b, 0, sizeof b);
            b.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
            b.memory = V4L2_MEMORY_MMAP;
            if (ioctl(dec_fd, VIDIOC_DQBUF, &b)) {
                if (errno == EPIPE) { if (verbose) printf("drain done\n"); break; }
                if (errno == EAGAIN) goto check_end;
                printf("DQBUF cap: %s\n", strerror(errno));
                break;
            }
            int si = b.index;
            if (si >= frame_n) { printf("unexpected cap idx %d\n", si); ioctl(dec_fd, VIDIOC_QBUF, &b); goto check_end; }
            if (ge2d_convert(si, dbl)) printf("ge2d_convert fail: %s\n", strerror(errno));
            if (dump_frame >= 0 && frames == dump_frame) {
                FILE *df = fopen(dump_path, "wb");
                if (df) { fwrite(dumb_map[dbl], 1, (size_t)dumb_pitch[dbl] * DH, df); fclose(df);
                          printf("dumped frame %ld -> %s (%u x %d BGR)\n", frames, dump_path, dumb_pitch[dbl], DH); }
            }
            { int cr = kms_commit(dumb_fb[dbl], DW, DH); if (cr) printf("commit fail: %s\n", strerror(errno)); }
            dbl ^= 1;
            frames++;
            ioctl(dec_fd, VIDIOC_QBUF, &b);

            double tn = now_s();
            if (tn - t_last >= 1.0) {
                if (verbose) printf("  %ld frames, %.1f fps\n", frames, (frames - f_last) / (tn - t_last));
                t_last = tn; f_last = frames;
            }
            if (maxframes > 0 && frames >= maxframes) break;
        }

check_end:
        if (!eos_sent && stop_feed && out_pending == 0) {
            struct v4l2_decoder_cmd cmd;
            memset(&cmd, 0, sizeof cmd);
            cmd.cmd = V4L2_DEC_CMD_STOP;
            if (ioctl(dec_fd, VIDIOC_DECODER_CMD, &cmd) == 0 && verbose) printf("sent DEC_CMD_STOP\n");
            eos_sent = 1;
        }
        if (eos_sent && pr == 0) { if (verbose) printf("(end)\n"); break; }
    }
    double dt = now_s() - t0;
    printf("=== done: %ld frames / %.2f s = %.1f fps ===\n", frames, dt, frames / dt);
    sleep(hold);
    return 0;
}
