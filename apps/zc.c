/* zc.c —— S805 零拷贝播放器
 *   /dev/video0 (amv4l2w) 解 H.264 → CAPTURE NV12 缓冲导出 dma-buf
 *   → 直接 import 成 KMS FB，挂到 VD1 覆盖层，全程无 CPU 拷贝
 *
 * 用法: ./zc <file.h264> [--loop] [--frames N] [--quiet]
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
#include <linux/videodev2.h>
#include <xf86drm.h>
#include <xf86drmMode.h>
#include <drm_fourcc.h>

#define CAP_MAX 32
#define OUT_N 4
#define OUT_CHUNK (512 * 1024)

struct capbuf {
    void *map;
    size_t len;
    int dmfd;
    uint32_t fb;
    int painted;
};

static int dec_fd = -1, drm_fd = -1;
static uint32_t crtc_id, conn_id, pri_id, ov_id;
static struct capbuf cap[CAP_MAX];
static int cap_n = 32;
static int verbose = 1;
static int force_w = 0, force_h = 0;
static drmModeModeInfo gmode;
static uint64_t ov_zmax = 0;
static int no_pri = 0;
static int dump_n = 0;
static int testpat = 0;
static int prifill = -1;
static int graymode = 0;
/* PICO72: primary 用 ARGB8888 + 指定 alpha（0 = 全透明，用于验证 VD1 能否透过 OSD1 显示）*/
static int pri_argb = 0;
static int pri_alpha = 0;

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

/* ---------- KMS ---------- */
static uint64_t prop_range_max(int type, uint32_t id, const char *name)
{
    drmModeObjectProperties *ps = drmModeObjectGetProperties(drm_fd, id, type);
    uint64_t out = 0;
    if (!ps) return 0;
    for (uint32_t i = 0; i < ps->count_props; i++) {
        drmModePropertyRes *p = drmModeGetProperty(drm_fd, ps->props[i]);
        if (p && !strcmp(p->name, name) && p->flags & DRM_MODE_PROP_RANGE && p->count_values >= 2)
            out = p->values[1];
        if (p) drmModeFreeProperty(p);
    }
    drmModeFreeObjectProperties(ps);
    return out;
}

static int kms_init(int w, int h)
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
            /* 永远用连接器首选模式（显示器原生分辨率），不跟视频尺寸走 */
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
    if (verbose) printf("mode %dx%d@%d crtc=%u conn=%u\n", mode.hdisplay, mode.vdisplay,
                        mode.vrefresh, crtc_id, conn_id);

    drmModePlaneRes *pres = drmModeGetPlaneResources(drm_fd);
    for (uint32_t i = 0; i < pres->count_planes; i++) {
        drmModePlane *p = drmModeGetPlane(drm_fd, pres->planes[i]);
        if (!p) continue;
        int has_nv12 = 0;
        for (uint32_t f = 0; f < p->count_formats; f++)
            if (p->formats[f] == DRM_FORMAT_NV12) has_nv12 = 1;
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
        if (has_nv12 && type == DRM_PLANE_TYPE_OVERLAY && !ov_id) {
            ov_id = p->plane_id;
            if (verbose) printf("overlay plane with NV12 = %u\n", ov_id);
        }
        if (type == DRM_PLANE_TYPE_PRIMARY && !pri_id) pri_id = p->plane_id;
        drmModeFreePlane(p);
    }
    drmModeFreePlaneResources(pres);
    if (!ov_id) { printf("FAIL no NV12 overlay plane\n"); return -1; }
    if (!pri_id) { printf("FAIL no primary plane\n"); return -1; }
    ov_zmax = prop_range_max(DRM_MODE_OBJECT_PLANE, ov_id, "zpos");
    if (verbose) printf("overlay plane with NV12 = %u, zpos max = %llu\n", ov_id, (unsigned long long)ov_zmax);

    /* primary: 24bpp RGB888 全屏黑（meson8b 不支持 32bpp OSD）
       注意：meson 的 zpos 是 immutable（primary=1 恒在上，overlay=0 恒在下），
       所以 --nopri 时不启用 primary，画面才看得见。 */
    uint32_t pfb = 0;
    if (!no_pri) {
        struct drm_mode_create_dumb cd;
        memset(&cd, 0, sizeof cd);
        cd.width = mode.hdisplay; cd.height = mode.vdisplay;
        cd.bpp = pri_argb ? 32 : 24;
        if (drmIoctl(drm_fd, DRM_IOCTL_MODE_CREATE_DUMB, &cd)) { printf("FAIL dumb: %s\n", strerror(errno)); return -1; }
        uint32_t hh[4] = { cd.handle, cd.handle, 0, 0 };
        uint32_t pp[4] = { cd.pitch, 0, 0, 0 }, oo[4] = { 0, 0, 0, 0 };
        if (drmModeAddFB2(drm_fd, mode.hdisplay, mode.vdisplay,
                          pri_argb ? DRM_FORMAT_ARGB8888 : DRM_FORMAT_RGB888,
                          hh, pp, oo, &pfb, 0)) {
            printf("FAIL addfb primary %s: %s\n", pri_argb ? "ARGB8888" : "RGB888", strerror(errno)); return -1;
        }
        struct drm_mode_map_dumb md;
        memset(&md, 0, sizeof md);
        md.handle = cd.handle;
        if (drmIoctl(drm_fd, DRM_IOCTL_MODE_MAP_DUMB, &md)) { printf("FAIL map dumb\n"); return -1; }
        void *pmap = mmap(NULL, cd.size, PROT_READ | PROT_WRITE, MAP_SHARED, drm_fd, md.offset);
        if (pmap != MAP_FAILED) {
            if (pri_argb) {
                /* ARGB8888 内存顺序 B,G,R,A */
                uint32_t r = (prifill >= 0) ? ((prifill >> 16) & 0xff) : 0;
                uint32_t g = (prifill >= 0) ? ((prifill >> 8) & 0xff) : 0;
                uint32_t b = (prifill >= 0) ? (prifill & 0xff) : 0;
                uint32_t px32 = (uint32_t)(pri_alpha & 0xff) << 24 | r << 16 | g << 8 | b;
                uint32_t *q = pmap;
                for (size_t n = 0; n < cd.size / 4; n++) q[n] = px32;
            } else if (prifill >= 0) {
                uint8_t *q = pmap;
                for (uint32_t y2 = 0; y2 < cd.height; y2++)
                    for (uint32_t x2 = 0; x2 < cd.width; x2++) {
                        uint8_t *px = q + (size_t)y2 * cd.pitch + x2 * 3;
                        px[0] = (prifill >> 16) & 0xff; px[1] = (prifill >> 8) & 0xff; px[2] = prifill & 0xff;
                    }
            } else memset(pmap, 0, cd.size);
            msync(pmap, cd.size, MS_SYNC);
        }
        if (verbose) printf("primary %s alpha=%d\n", pri_argb ? "ARGB8888" : "RGB888", pri_alpha);
    }


    uint32_t blob = 0;
    drmModeCreatePropertyBlob(drm_fd, &mode, sizeof mode, &blob);
    drmModeAtomicReq *req = drmModeAtomicAlloc();
#define ADD(t, o, n, v) do { uint32_t _p = pid_of(t, o, n); \
        if (!_p) { printf("  no prop %s on %u\n", n, o); break; } \
        drmModeAtomicAddProperty(req, o, _p, (uint64_t)(v)); } while (0)
    ADD(DRM_MODE_OBJECT_CRTC, crtc_id, "MODE_ID", blob);
    ADD(DRM_MODE_OBJECT_CRTC, crtc_id, "ACTIVE", 1);
    ADD(DRM_MODE_OBJECT_CONNECTOR, conn_id, "CRTC_ID", crtc_id);
    if (no_pri) {
        /* 关掉 primary（fbcon 黑色层在上面，必须显式 disable） */
        ADD(DRM_MODE_OBJECT_PLANE, pri_id, "CRTC_ID", 0);
        ADD(DRM_MODE_OBJECT_PLANE, pri_id, "FB_ID", 0);
    } else {
    ADD(DRM_MODE_OBJECT_PLANE, pri_id, "CRTC_ID", crtc_id);
    ADD(DRM_MODE_OBJECT_PLANE, pri_id, "FB_ID", pfb);
    ADD(DRM_MODE_OBJECT_PLANE, pri_id, "SRC_W", (uint64_t)mode.hdisplay << 16);
    ADD(DRM_MODE_OBJECT_PLANE, pri_id, "SRC_H", (uint64_t)mode.vdisplay << 16);
    ADD(DRM_MODE_OBJECT_PLANE, pri_id, "CRTC_X", 0);
    ADD(DRM_MODE_OBJECT_PLANE, pri_id, "CRTC_Y", 0);
    ADD(DRM_MODE_OBJECT_PLANE, pri_id, "CRTC_W", mode.hdisplay);
    ADD(DRM_MODE_OBJECT_PLANE, pri_id, "CRTC_H", mode.vdisplay);
    }
    int r = drmModeAtomicCommit(drm_fd, req, DRM_MODE_ATOMIC_ALLOW_MODESET, NULL);
    if (r) printf("WARN initial commit: %s\n", strerror(errno));
    drmModeAtomicFree(req);
    return 0;
}

/* 把一个 dmabuf 挂到覆盖层 */
static int kms_show(int idx, int w, int h)
{
    if (!cap[idx].fb) {
        uint64_t mod[4] = { DRM_FORMAT_MOD_LINEAR, 0, 0, 0 };
        uint32_t gem = 0;
        if (drmPrimeFDToHandle(drm_fd, cap[idx].dmfd, &gem)) {
            printf("FAIL prime->handle buf%d: %s\n", idx, strerror(errno));
            return -1;
        }
        uint32_t hd[4] = { gem, gem, 0, 0 };
        uint32_t pi[4] = { w, w, 0, 0 };
        uint32_t of[4] = { 0, w * h, 0, 0 };
        uint32_t fb = 0;
        int r = drmModeAddFB2WithModifiers(drm_fd, w, h, DRM_FORMAT_NV12, hd, pi, of, mod, &fb, 0);
        if (r) r = drmModeAddFB2(drm_fd, w, h, DRM_FORMAT_NV12, hd, pi, of, &fb, 0);
        if (r) { printf("FAIL addfb nv12 buf%d: %s\n", idx, strerror(errno)); return -1; }
        cap[idx].fb = fb;
    }
    drmModeAtomicReq *req = drmModeAtomicAlloc();
    uint32_t p;
    /* 按显示器原生分辨率等比缩放并居中（设 NOSCALE=1 则 1:1 不缩放） */
    int dw = gmode.hdisplay, dh = gmode.vdisplay;
    int tw, th, tx, ty;
    if (getenv("NOSCALE")) {
        tw = w; th = h; tx = (dw - w) / 2; ty = (dh - h) / 2;
        if (tx < 0) tx = 0; if (ty < 0) ty = 0;
    } else {
        int sc = (dw * 100 / w < dh * 100 / h) ? (dw * 100 / w) : (dh * 100 / h);
        tw = (int)((long)w * sc / 100); th = (int)((long)h * sc / 100);
        tx = (dw - tw) / 2; ty = (dh - th) / 2;
    }

    if ((p = pid_of(DRM_MODE_OBJECT_PLANE, ov_id, "CRTC_ID"))) drmModeAtomicAddProperty(req, ov_id, p, crtc_id);
    if ((p = pid_of(DRM_MODE_OBJECT_PLANE, ov_id, "FB_ID"))) drmModeAtomicAddProperty(req, ov_id, p, cap[idx].fb);
    if ((p = pid_of(DRM_MODE_OBJECT_PLANE, ov_id, "SRC_X"))) drmModeAtomicAddProperty(req, ov_id, p, 0);
    if ((p = pid_of(DRM_MODE_OBJECT_PLANE, ov_id, "SRC_Y"))) drmModeAtomicAddProperty(req, ov_id, p, 0);
    if ((p = pid_of(DRM_MODE_OBJECT_PLANE, ov_id, "SRC_W"))) drmModeAtomicAddProperty(req, ov_id, p, (uint64_t)w << 16);
    if ((p = pid_of(DRM_MODE_OBJECT_PLANE, ov_id, "SRC_H"))) drmModeAtomicAddProperty(req, ov_id, p, (uint64_t)h << 16);
    if ((p = pid_of(DRM_MODE_OBJECT_PLANE, ov_id, "CRTC_X"))) drmModeAtomicAddProperty(req, ov_id, p, tx);
    if ((p = pid_of(DRM_MODE_OBJECT_PLANE, ov_id, "CRTC_Y"))) drmModeAtomicAddProperty(req, ov_id, p, ty);
    if ((p = pid_of(DRM_MODE_OBJECT_PLANE, ov_id, "CRTC_W"))) drmModeAtomicAddProperty(req, ov_id, p, tw);
    if ((p = pid_of(DRM_MODE_OBJECT_PLANE, ov_id, "CRTC_H"))) drmModeAtomicAddProperty(req, ov_id, p, th);
    if (ov_zmax && (p = pid_of(DRM_MODE_OBJECT_PLANE, ov_id, "zpos")))
        drmModeAtomicAddProperty(req, ov_id, p, ov_zmax);   /* 视频层压到最上面 */
    int r = -1;
    for (int t = 0; t < 8; t++) {           /* EBUSY 重试：等上一帧提交完成 */
        r = drmModeAtomicCommit(drm_fd, req, 0, NULL);
        if (!r || errno != EBUSY) break;
        usleep(1200);
    }
    drmModeAtomicFree(req);
    if (r && verbose) printf("commit fail: %s\n", strerror(errno));
    return r;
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
    f.fmt.pix.sizeimage = OUT_CHUNK;
    ioctl(dec_fd, VIDIOC_S_FMT, &f);

    memset(&f, 0, sizeof f);
    f.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    f.fmt.pix.width = w; f.fmt.pix.height = h;
    f.fmt.pix.pixelformat = V4L2_PIX_FMT_NV12;
    f.fmt.pix.field = V4L2_FIELD_NONE;
    if (ioctl(dec_fd, VIDIOC_S_FMT, &f)) { printf("FAIL S_FMT cap: %s\n", strerror(errno)); return -1; }
    int cw = f.fmt.pix.width, ch = f.fmt.pix.height, bpl = f.fmt.pix.bytesperline;
    if (verbose) printf("CAP %dx%d bpl=%d size=%u\n", cw, ch, bpl, f.fmt.pix.sizeimage);

    struct v4l2_requestbuffers rb;
    memset(&rb, 0, sizeof rb);
    rb.count = cap_n; rb.type = V4L2_BUF_TYPE_VIDEO_CAPTURE; rb.memory = V4L2_MEMORY_MMAP;
    if (ioctl(dec_fd, VIDIOC_REQBUFS, &rb)) { printf("FAIL REQBUFS cap: %s\n", strerror(errno)); return -1; }
    if (verbose) printf("capture buffers = %u\n", rb.count);
    for (unsigned i = 0; i < rb.count; i++) {
        struct v4l2_buffer b;
        memset(&b, 0, sizeof b);
        b.type = V4L2_BUF_TYPE_VIDEO_CAPTURE; b.memory = V4L2_MEMORY_MMAP; b.index = i;
        if (ioctl(dec_fd, VIDIOC_QUERYBUF, &b)) { printf("FAIL QUERYBUF %u\n", i); return -1; }
        cap[i].len = b.length;
        cap[i].map = mmap(NULL, b.length, PROT_READ | PROT_WRITE, MAP_SHARED, dec_fd, b.m.offset);
        if (cap[i].map == MAP_FAILED) { printf("FAIL mmap cap %u\n", i); return -1; }
        struct v4l2_exportbuffer eb;
        memset(&eb, 0, sizeof eb);
        eb.type = V4L2_BUF_TYPE_VIDEO_CAPTURE; eb.index = i; eb.flags = O_RDWR;
        if (ioctl(dec_fd, VIDIOC_EXPBUF, &eb)) { printf("FAIL EXPBUF %u: %s\n", i, strerror(errno)); return -1; }
        cap[i].dmfd = eb.fd;
        if (ioctl(dec_fd, VIDIOC_QBUF, &b)) { printf("FAIL QBUF cap %u\n", i); return -1; }
    }

    memset(&rb, 0, sizeof rb);
    rb.count = OUT_N; rb.type = V4L2_BUF_TYPE_VIDEO_OUTPUT; rb.memory = V4L2_MEMORY_MMAP;
    if (ioctl(dec_fd, VIDIOC_REQBUFS, &rb)) { printf("FAIL REQBUFS out: %s\n", strerror(errno)); return -1; }
    out_n = rb.count;
    if (verbose) printf("output buffers = %d\n", out_n);
    for (unsigned i = 0; i < rb.count; i++) {
        struct v4l2_buffer b;
        memset(&b, 0, sizeof b);
        b.type = V4L2_BUF_TYPE_VIDEO_OUTPUT; b.memory = V4L2_MEMORY_MMAP; b.index = i;
        if (ioctl(dec_fd, VIDIOC_QUERYBUF, &b)) { printf("FAIL QUERYBUF out %u\n", i); return -1; }
        olen[i] = b.length;
        if (i == 0 && verbose) printf("output buffer len=%u\n", b.length);
        omap[i] = mmap(NULL, b.length, PROT_READ | PROT_WRITE, MAP_SHARED, dec_fd, b.m.offset);
        if (omap[i] == MAP_FAILED) { printf("FAIL mmap out %u\n", i); return -1; }
    }

    enum v4l2_buf_type t = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    if (ioctl(dec_fd, VIDIOC_STREAMON, &t)) { printf("FAIL STREAMON cap\n"); return -1; }
    t = V4L2_BUF_TYPE_VIDEO_OUTPUT;
    if (ioctl(dec_fd, VIDIOC_STREAMON, &t)) { printf("FAIL STREAMON out\n"); return -1; }
    return cw << 16 | (ch & 0xffff);
}

int main(int argc, char **argv)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc < 2) { printf("usage: %s file.h264 [--loop] [--frames N]\n", argv[0]); return 1; }
    const char *path = argv[1];
    int loop = 0;
    long maxframes = -1;
    for (int i = 2; i < argc; i++) {
        if (!strcmp(argv[i], "--loop")) loop = 1;
        else if (!strcmp(argv[i], "--frames") && i + 1 < argc) maxframes = atol(argv[++i]);
        else if (!strcmp(argv[i], "--cap") && i + 1 < argc) cap_n = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--size") && i + 1 < argc) {
            char *s = argv[++i];
            if (sscanf(s, "%dx%d", &force_w, &force_h) != 2) { printf("bad --size\n"); return 1; }
        }
        else if (!strcmp(argv[i], "--nopri")) no_pri = 1;
        else if (!strcmp(argv[i], "--priargb")) pri_argb = 1;
        else if (!strcmp(argv[i], "--prialpha") && i + 1 < argc) pri_alpha = atoi(argv[++i]);

        else if (!strcmp(argv[i], "--dump") && i + 1 < argc) dump_n = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--testpat")) testpat = 1;
        else if (!strcmp(argv[i], "--gray")) graymode = 1;
        else if (!strcmp(argv[i], "--prifill") && i + 1 < argc) prifill = (int)strtol(argv[++i], NULL, 16);
        else if (!strcmp(argv[i], "--quiet")) verbose = 0;
    }

    int ffd = open(path, O_RDONLY);
    if (ffd < 0) { printf("FAIL open %s: %s\n", path, strerror(errno)); return 1; }
    struct stat st;
    fstat(ffd, &st);
    uint8_t *data = mmap(NULL, st.st_size, PROT_READ, MAP_PRIVATE, ffd, 0);
    if (data == MAP_FAILED) { printf("FAIL mmap file\n"); return 1; }
    size_t fsize = st.st_size;

    int wh = dec_init(force_w ? force_w : 1920, force_h ? force_h : 1080);
    if (wh < 0) return 1;
    int cw = wh >> 16, ch = wh & 0xffff;
    if (verbose) printf("file=%s size=%zu\n", path, fsize);

    if (kms_init(cw, ch)) return 1;

    size_t fpos = 0;
    long frames = 0, fed = 0, out_pending = 0;
    int eos_sent = 0, stop_feed = 0;
    double t0 = now_s(), t_last = t0;
    long f_last = 0;
    uint8_t *chunk = malloc(OUT_CHUNK);

    for (;;) {
        /* 1) 回收已消费的 OUTPUT buffer（POLLOUT 表示输出队列有可回收的） */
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

        /* 2) 有空格就继续喂 */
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
                printf("QBUF out idx=%ld n=%zu len=%zu: %s\n", out_pending, n, olen[out_pending], strerror(e));
                return 1;
            }
            feed_retry = 0;
            fpos += n; fed++; out_pending++;
        }

        /* 3) 取解码帧并上屏 */
        if (pfd.revents & POLLIN) {
            struct v4l2_buffer b;
            memset(&b, 0, sizeof b);
            b.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
            b.memory = V4L2_MEMORY_MMAP;
            if (ioctl(dec_fd, VIDIOC_DQBUF, &b)) {
                if (errno == EPIPE) { if (verbose) printf("drain done (EPIPE)\n"); break; }
                if (errno == EAGAIN) goto check_end;
                printf("DQBUF cap: %s\n", strerror(errno));
                break;
            }
            if (testpat) {
                /* 往这个缓冲里写 4 象限测试图（R/G/B/W），验证图层本身能不能出画 */
                size_t need = (size_t)cw * ch * 3 / 2;
                void *mp = mmap(NULL, need, PROT_READ | PROT_WRITE, MAP_SHARED, cap[b.index].dmfd, 0);
                if (mp != MAP_FAILED) {
                    uint8_t *p = mp;
                    if (!cap[b.index].painted) {
                        for (int y2 = 0; y2 < ch; y2++)
                            for (int x2 = 0; x2 < cw; x2++) {
                                int q = (y2 < ch / 2 ? 0 : 2) + (x2 < cw / 2 ? 0 : 1);
                                /* Y,U,V: R=(81,90,240) G=(145,54,34) B=(41,240,110) W=(235,128,128) */
                                static const uint8_t yq_c[4] = { 81, 145, 41, 235 };
                                static const uint8_t uq_c[4] = { 90, 54, 240, 128 };
                                static const uint8_t vq_c[4] = { 240, 34, 110, 128 };
                                static const uint8_t yq_g[4] = { 30, 90, 150, 235 };
                                static const uint8_t uq_g[4] = { 128, 128, 128, 128 };
                                static const uint8_t vq_g[4] = { 128, 128, 128, 128 };
                                const uint8_t *yq = graymode ? yq_g : yq_c;
                                const uint8_t *uq = graymode ? uq_g : uq_c;
                                const uint8_t *vq = graymode ? vq_g : vq_c;
                                p[y2 * cw + x2] = yq[q];
                                if ((y2 & 1) == 0 && (x2 & 1) == 0) {
                                    p[cw * ch + (y2 / 2) * cw + x2] = uq[q];
                                    p[cw * ch + (y2 / 2) * cw + x2 + 1] = vq[q];
                                }
                            }
                        cap[b.index].painted = 1;
                    }
                    munmap(mp, need);
                }
            }
            kms_show(b.index, cw, ch);
            if (dump_n > 0 && frames < dump_n) {
                char pn[64];
                snprintf(pn, sizeof pn, "/root/frame_%ld.nv12", frames);
                size_t need = (size_t)cw * ch * 3 / 2;
                void *mp = mmap(NULL, need, PROT_READ, MAP_SHARED, cap[b.index].dmfd, 0);
                if (mp != MAP_FAILED) {
                    int fo = open(pn, O_WRONLY | O_CREAT | O_TRUNC, 0644);
                    if (fo >= 0) { ssize_t wr = write(fo, mp, need); (void)wr; close(fo); }
                    munmap(mp, need);
                }
            }
            frames++;
            ioctl(dec_fd, VIDIOC_QBUF, &b);

            double tn = now_s();
            if (tn - t_last >= 1.0) {
                if (verbose) printf("  %ld frames, %.1f fps (out_pending=%ld)\n",
                                    frames, (frames - f_last) / (tn - t_last), out_pending);
                t_last = tn; f_last = frames;
            }
            if (maxframes > 0 && frames >= maxframes) break;
        }

check_end:
        /* 4) 喂完且 output 全归还 → 发 STOP */
        if (!eos_sent && stop_feed && out_pending == 0) {
            struct v4l2_decoder_cmd cmd;
            memset(&cmd, 0, sizeof cmd);
            cmd.cmd = V4L2_DEC_CMD_STOP;
            if (ioctl(dec_fd, VIDIOC_DECODER_CMD, &cmd) == 0 && verbose) printf("sent DEC_CMD_STOP\n");
            eos_sent = 1;
        }
        if (eos_sent && pr == 0) {
            if (verbose) printf("(no more frames)\n");
            break;
        }
    }

    double dt = now_s() - t0;
    printf("=== 完成: %ld 帧 / %.2f 秒 = %.1f fps, 喂 %ld 块 ===\n",
           frames, dt, frames / dt, fed);
    if (verbose) printf("（画面保持 60 秒后退出）\n");
    sleep(60);
    return 0;
}
