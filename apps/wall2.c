/* wall2.c —— 2 路左右分屏（左=硬解, 右=硬解或软解）
 *
 *  左: fpv V4L2 M2M 硬解 (/dev/video0, H264 -> BGR24)
 *      source = udp://127.0.0.1:PORT (MPEG-TS, ffmpeg -c copy 转出) 或本地 .h264 文件
 *  右: ffmpeg 软解子进程 (RTSP url), 输出 raw bgr24 经管道进来
 *  合成 1920x1080 BGR24 dumb buffer -> DRM primary plane
 *
 * usage:
 *   wall2 --hw udp://127.0.0.1:5000 --hwsize 1280x720 \
 *         --sw rtsp://user:pw@ip:554/onvif1 --swsize 1920x1080 \
 *         [--secs N] [--quiet] [--nohw] [--nosw] [--stretch]
 *
 * 说明:
 *  - 硬件解码器只有一个 session (amstream 端口独占), 所以同时只能硬解 1 路;
 *  - 右边走 ffmpeg 软解 (4x A5 实测 1080p HEVC 15fps 软解 ~0.86 core 能跟上);
 *  - 分屏矩形: 屏幕 1920x1080 左右各 960 宽, 源保持比例居中 (黑边), --stretch 拉伸填满;
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <time.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/poll.h>
#include <sys/wait.h>
#include <pthread.h>
#include <sys/syscall.h>
#include <linux/videodev2.h>
#include <xf86drm.h>
#include <xf86drmMode.h>
#include <drm_fourcc.h>
#include <gst/gst.h>
#include <gst/app/gstappsink.h>

#define SCREEN_W 1920
#define SCREEN_H 1080
#define CAP_N 6
#define OUT_N 4

static int verbose = 1;
static double now_s(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return ts.tv_sec + ts.tv_nsec / 1e9; }

/* ---------------- DRM ---------------- */
static int drm_fd = -1;
static uint32_t crtc_id = 0, conn_id = 0, pri_id = 0;
static drmModeModeInfo gmode;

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
    if (drmSetMaster(drm_fd)) printf("WARN setmaster: %s\n", strerror(errno));
    drmSetClientCap(drm_fd, DRM_CLIENT_CAP_UNIVERSAL_PLANES, 1);
    drmSetClientCap(drm_fd, DRM_CLIENT_CAP_ATOMIC, 1);

    drmModeRes *res = drmModeGetResources(drm_fd);
    if (!res) { printf("FAIL resources\n"); return -1; }
    drmModeModeInfo mode;
    memset(&mode, 0, sizeof mode);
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

/* 全屏 primary plane 提交 (SRC=w x h -> CRTC=屏幕) */
static int kms_commit(uint32_t fb, int w, int h, int with_mode)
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
    int r = -1;
    for (int t = 0; t < 16; t++) {
        r = drmModeAtomicCommit(drm_fd, req, with_mode ? DRM_MODE_ATOMIC_ALLOW_MODESET : 0, NULL);
        if (!r || errno != EBUSY) break;
        usleep(1500);
    }
    drmModeAtomicFree(req);
    return r;
}

/* ---- 合成缓冲 (1920x1080 24bpp) ---- */
static int fb_w = SCREEN_W, fb_h = SCREEN_H;
static unsigned char *comp_map = NULL;
static uint32_t comp_pitch = 0, comp_fb = 0;
static size_t comp_size = 0;

static int comp_init(void)
{
    struct drm_mode_create_dumb cd;
    memset(&cd, 0, sizeof cd);
    cd.width = fb_w; cd.height = fb_h; cd.bpp = 24;
    if (drmIoctl(drm_fd, DRM_IOCTL_MODE_CREATE_DUMB, &cd)) { printf("FAIL create dumb: %s\n", strerror(errno)); return -1; }
    struct drm_mode_map_dumb md; memset(&md, 0, sizeof md); md.handle = cd.handle;
    if (drmIoctl(drm_fd, DRM_IOCTL_MODE_MAP_DUMB, &md)) { printf("FAIL map dumb\n"); return -1; }
    comp_map = mmap(NULL, cd.size, PROT_READ | PROT_WRITE, MAP_SHARED, drm_fd, md.offset);
    if (comp_map == MAP_FAILED) { printf("FAIL mmap: %s\n", strerror(errno)); return -1; }
    comp_pitch = cd.pitch;
    comp_size = cd.size;
    memset(comp_map, 0, cd.size);
    if (drmModeAddFB(drm_fd, fb_w, fb_h, 24, 24, cd.pitch, cd.handle, &comp_fb)) {
        printf("FAIL addfb: %s\n", strerror(errno)); return -1;
    }
    if (verbose) printf("composite dumb %dx%d pitch=%u fb=%u\n", fb_w, fb_h, comp_pitch, comp_fb);
    return 0;
}

/* ---------------- 两个 pane 的几何 ---------------- */
struct pane {
    int x, y, w, h;          /* 屏幕上的矩形 (像素) */
    int sw, sh;              /* 源尺寸 */
    int xmap[SCREEN_W];      /* 最近邻 x 映射 */
};

static struct pane P_left, P_right;

static void pane_geom(struct pane *p, int slot, int sw, int sh, int stretch)
{
    int x0 = slot * (SCREEN_W / 2), wmax = SCREEN_W / 2, hmax = SCREEN_H;
    p->sw = sw; p->sh = sh;
    if (stretch) { p->w = wmax; p->h = hmax; p->x = x0; p->y = 0; }
    else {
        double fx = (double)wmax / sw, fy = (double)hmax / sh;
        double f = fx < fy ? fx : fy;
        p->w = (int)(sw * f) & ~1; p->h = (int)(sh * f) & ~1;
        if (p->w < 2) p->w = 2; if (p->h < 2) p->h = 2;
        p->x = x0 + (wmax - p->w) / 2;
        p->y = (hmax - p->h) / 2;
    }
    for (int i = 0; i < p->w && i < SCREEN_W; i++) p->xmap[i] = (int)((long)i * sw / p->w);
}

/* 最近邻缩放 blit: src (sw x sh, *_pitch 字节) -> comp_map 的 pane 矩形 */
static void blit_nn(struct pane *p, const unsigned char *src, unsigned src_pitch)
{
    for (int y = 0; y < p->h; y++) {
        int sy = (int)((long)y * p->sh / p->h);
        const unsigned char *s = src + (size_t)sy * src_pitch;
        unsigned char *d = comp_map + (size_t)(p->y + y) * comp_pitch + (size_t)p->x * 3;
        const int *xm = p->xmap;
        if (p->w == p->sw) memcpy(d, s, (size_t)p->w * 3);
        else for (int x = 0; x < p->w; x++) { int sx = xm[x]; d[x*3]=s[sx*3]; d[x*3+1]=s[sx*3+1]; d[x*3+2]=s[sx*3+2]; }
    }
}

/* ================= 左: 硬件解码 (V4L2 M2M, GStreamer demux/parse) ================= */
static int dec_fd = -1;
static unsigned char *cap_tmp = NULL;
/* (cap_tmp: 从 v4l2 mmap(uncached) 拷贝出来的 cached 副本, 供 NN 缩放用) */
static struct { void *map; size_t len; } capv[CAP_N];
static int zc_mode = 0;                  /* --zc: 硬解 CAPTURE dmabuf 零拷贝直上主图层 */
static uint32_t cap_fb[CAP_N];           /* 每个 CAPTURE 缓冲对应的 DRM fb */
static int cap_dmfd[CAP_N];
static int cap_n = CAP_N;
static void *omap[OUT_N]; static size_t olen[OUT_N];
static int out_n = OUT_N;
static int cap_bpl = 0, cap_h = 0, cap_w = 0;

static int hw_hevc = 0;          /* --hwcodec hevc: 硬解 HEVC (vh265) 而不是 H264 */
static int cap_nthr = 2;         /* --nthr N: CAPTURE 拷贝线程数 (默认 2) */
static int dec_init(int w, int h)
{
    dec_fd = open("/dev/video0", O_RDWR);
    if (dec_fd < 0) { printf("FAIL open /dev/video0: %s\n", strerror(errno)); return -1; }
    struct v4l2_format f;
    memset(&f, 0, sizeof f);
    f.type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
    f.fmt.pix.width = w; f.fmt.pix.height = h;
    f.fmt.pix.pixelformat = hw_hevc ? V4L2_PIX_FMT_HEVC : V4L2_PIX_FMT_H264;
    f.fmt.pix.field = V4L2_FIELD_NONE;
    if (ioctl(dec_fd, VIDIOC_S_FMT, &f)) { printf("FAIL S_FMT out: %s\n", strerror(errno)); return -1; }
    memset(&f, 0, sizeof f);
    f.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    f.fmt.pix.width = w; f.fmt.pix.height = h;
    f.fmt.pix.pixelformat = V4L2_PIX_FMT_BGR24;
    f.fmt.pix.field = V4L2_FIELD_NONE;
    if (ioctl(dec_fd, VIDIOC_S_FMT, &f)) { printf("FAIL S_FMT cap: %s\n", strerror(errno)); return -1; }
    cap_w = f.fmt.pix.width; cap_h = f.fmt.pix.height; cap_bpl = f.fmt.pix.bytesperline;
    if (verbose) printf("CAP %dx%d bpl=%d size=%u\n", cap_w, cap_h, cap_bpl, f.fmt.pix.sizeimage);

    struct v4l2_requestbuffers rb;
    memset(&rb, 0, sizeof rb);
    rb.count = CAP_N; rb.type = V4L2_BUF_TYPE_VIDEO_CAPTURE; rb.memory = V4L2_MEMORY_MMAP;
    if (ioctl(dec_fd, VIDIOC_REQBUFS, &rb)) { printf("FAIL REQBUFS cap: %s\n", strerror(errno)); return -1; }
    cap_n = rb.count;
    for (int i = 0; i < cap_n; i++) {
        struct v4l2_buffer b;
        memset(&b, 0, sizeof b);
        b.type = V4L2_BUF_TYPE_VIDEO_CAPTURE; b.memory = V4L2_MEMORY_MMAP; b.index = i;
        if (ioctl(dec_fd, VIDIOC_QUERYBUF, &b)) { printf("FAIL QUERYBUF %d\n", i); return -1; }
        capv[i].len = b.length;
        capv[i].map = mmap(NULL, b.length, PROT_READ | PROT_WRITE, MAP_SHARED, dec_fd, b.m.offset);
        if (capv[i].map == MAP_FAILED) { printf("FAIL mmap cap %d: %s\n", i, strerror(errno)); return -1; }
        if (zc_mode) {
            /* 零拷贝: CAPTURE 缓冲 EXPBUF -> dma-buf fd -> GEM handle -> DRM fb (RGB888) */
            struct v4l2_exportbuffer eb;
            memset(&eb, 0, sizeof eb);
            eb.type = V4L2_BUF_TYPE_VIDEO_CAPTURE; eb.index = i; eb.flags = O_RDWR;
            if (ioctl(dec_fd, VIDIOC_EXPBUF, &eb)) { printf("FAIL EXPBUF %d: %s\n", i, strerror(errno)); return -1; }
            cap_dmfd[i] = eb.fd;
            uint32_t gem = 0, fb = 0;
            uint64_t mods[4] = { DRM_FORMAT_MOD_LINEAR, 0, 0, 0 };
            if (drmPrimeFDToHandle(drm_fd, cap_dmfd[i], &gem)) { printf("FAIL PrimeFDToHandle %d: %s\n", i, strerror(errno)); return -1; }
            uint32_t hd[4] = { gem, 0, 0, 0 };
            uint32_t pi[4] = { (uint32_t)cap_bpl, 0, 0, 0 };
            uint32_t of[4] = { 0, 0, 0, 0 };
            int rr = drmModeAddFB2WithModifiers(drm_fd, cap_w, cap_h, DRM_FORMAT_RGB888, hd, pi, of, mods, &fb, 0);
            if (rr) rr = drmModeAddFB2(drm_fd, cap_w, cap_h, DRM_FORMAT_RGB888, hd, pi, of, &fb, 0);
            if (rr) { printf("FAIL addfb rgb %d: %s\n", i, strerror(errno)); return -1; }
            cap_fb[i] = fb;
            if (verbose) printf("zc buf%d dmfd=%d gem=%u fb=%u pitch=%u\n", i, cap_dmfd[i], gem, fb, cap_bpl);
        }
        if (ioctl(dec_fd, VIDIOC_QBUF, &b)) { printf("FAIL QBUF cap %d: %s\n", i, strerror(errno)); return -1; }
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
    enum v4l2_buf_type t = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    if (ioctl(dec_fd, VIDIOC_STREAMON, &t)) { printf("FAIL STREAMON cap\n"); return -1; }
    t = V4L2_BUF_TYPE_VIDEO_OUTPUT;
    if (ioctl(dec_fd, VIDIOC_STREAMON, &t)) { printf("FAIL STREAMON out\n"); return -1; }
    return 0;
}

/* GStreamer: udp(MPEG-TS) 或 本地 h264 文件 -> parsebin -> appsink (h264 byte-stream) */
static GstElement *gpipe = NULL, *appsink_v = NULL;

static void hw_pad_added(GstElement *src, GstPad *pad, gpointer data)
{
    (void)src; (void)data;
    GstCaps *caps = gst_pad_get_current_caps(pad);
    if (!caps) caps = gst_pad_query_caps(pad, NULL);
    const char *name = caps ? gst_structure_get_name(gst_caps_get_structure(caps, 0)) : NULL;
    if (verbose) printf("hw pad-added: %s\n", name ? name : "?");
    if (name && !strncmp(name, "video/", 6)) {
        GstElement *cf = gst_element_factory_make("capsfilter", NULL);
        GstElement *as = gst_element_factory_make("appsink", NULL);
        GstCaps *vc = gst_caps_new_simple(hw_hevc ? "video/x-h265" : "video/x-h264",
                                          "stream-format", G_TYPE_STRING, "byte-stream",
                                          "alignment", G_TYPE_STRING, "au", NULL);
        g_object_set(cf, "caps", vc, NULL);
        gst_caps_unref(vc);
        g_object_set(as, "sync", FALSE, "max-buffers", 4, "drop", FALSE,
                     "emit-signals", FALSE, "async", FALSE, NULL);
        gst_bin_add_many(GST_BIN(gpipe), cf, as, NULL);
        gst_element_link(cf, as);
        gst_element_sync_state_with_parent(cf);
        gst_element_sync_state_with_parent(as);
        appsink_v = as;
        GstPad *sp = gst_element_get_static_pad(cf, "sink");
        GstPadLinkReturn lr = gst_pad_link(pad, sp);
        if (verbose) printf("hw video link lr=%d\n", lr);
        gst_object_unref(sp);
    }
    if (caps) gst_caps_unref(caps);
}

static int hw_pipe_start(const char *uri)
{
    GstElement *src;
    if (!strncmp(uri, "udp://", 6)) {
        const char *c = strrchr(uri, ':');
        int port = c ? atoi(c + 1) : 5000;
        src = gst_element_factory_make("udpsrc", NULL);
        GstCaps *uc = gst_caps_new_simple("video/mpegts",
            "systemstream", G_TYPE_BOOLEAN, TRUE,
            "packetsize", G_TYPE_INT, 188, NULL);
        g_object_set(src, "port", port, "caps", uc, NULL);
        gst_caps_unref(uc);
        if (verbose) printf("hw source: udpsrc port %d (mpegts)\n", port);
    } else if (!strcmp(uri, "-") || !strncmp(uri, "fd:", 3)) {
        int fd = !strncmp(uri, "fd:", 3) ? atoi(uri + 3) : 0;
        src = gst_element_factory_make("fdsrc", NULL);
        g_object_set(src, "fd", fd, "blocksize", 65536, NULL);
        if (verbose) printf("hw source: fdsrc fd %d\n", fd);
    } else {
        src = gst_element_factory_make("filesrc", NULL);
        g_object_set(src, "location", uri, NULL);
        if (verbose) printf("hw source: file %s\n", uri);
    }
    gpipe = gst_pipeline_new("wall-hw");
    GstElement *pb = gst_element_factory_make("parsebin", NULL);
    if (!src || !pb) { printf("FAIL gst elements\n"); return -1; }
    gst_bin_add_many(GST_BIN(gpipe), src, pb, NULL);
    gst_element_link(src, pb);
    g_signal_connect(pb, "pad-added", G_CALLBACK(hw_pad_added), NULL);
    if (gst_element_set_state(gpipe, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE) {
        printf("FAIL pipeline state\n"); return -1;
    }
    return 0;
}

/* ================= 右: ffmpeg 软解子进程 ================= */
static pid_t sw_pid = -1;
static int sw_fd = -1;
static unsigned char *sw_buf = NULL;      /* reader thread 的读缓冲 */
static unsigned char *sw_last = NULL;     /* 最新一帧 (保护: sw_mu) */
static size_t sw_frame = 0, sw_got = 0;
static int sw_w = 0, sw_h = 0;
static int sw_new = 0;                    /* 有未取走的新帧 */
static pthread_mutex_t sw_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_t sw_thr;

/* 独立线程: 阻塞读 ffmpeg 的 rawvideo 管道, 读满一帧就拷进 sw_last。
 * (主循环被硬解/合成占满时不会饿死软解管道) */
static void *sw_reader(void *arg)
{
    (void)arg;
    unsigned char *buf = sw_buf;
    size_t got = 0;
    for (;;) {
        ssize_t r = read(sw_fd, buf + got, sw_frame - got);
        if (r < 0) { if (errno == EINTR) continue; printf("sw read: %s\n", strerror(errno)); break; }
        if (r == 0) { printf("sw pipe EOF\n"); break; }
        got += (size_t)r;
        if (got == sw_frame) {
            pthread_mutex_lock(&sw_mu);
            memcpy(sw_last, buf, sw_frame);
            sw_new = 1;
            pthread_mutex_unlock(&sw_mu);
            got = 0;
        }
    }
    pthread_mutex_lock(&sw_mu); sw_new = -1; pthread_mutex_unlock(&sw_mu);
    return NULL;
}

static int sw_start(const char *url)
{
    char vf[128];
    snprintf(vf, sizeof vf, "scale=%d:%d", P_right.w, P_right.h);
    int pfd[2];
    if (pipe(pfd)) { printf("FAIL pipe: %s\n", strerror(errno)); return -1; }
    pid_t pid = fork();
    if (pid < 0) { printf("FAIL fork\n"); return -1; }
    if (pid == 0) {
        int dn = open("/dev/null", O_RDONLY);
        if (dn >= 0) { dup2(dn, 0); if (dn > 0) close(dn); }
        dup2(pfd[1], 1);
        close(pfd[0]); close(pfd[1]);
        char *av[24]; int a = 0;
        av[a++] = "ffmpeg"; av[a++] = "-nostdin"; av[a++] = "-hide_banner"; av[a++] = "-loglevel"; av[a++] = "error";
        if (!strncmp(url, "rtsp", 4)) { av[a++] = "-rtsp_transport"; av[a++] = "udp"; }
        av[a++] = "-i"; av[a++] = (char *)url; av[a++] = "-an";
        av[a++] = "-vf"; av[a++] = vf; av[a++] = "-pix_fmt"; av[a++] = "bgr24";
        av[a++] = "-f"; av[a++] = "rawvideo"; av[a++] = "-"; av[a] = NULL;
        execvp("ffmpeg", av);
        perror("execlp ffmpeg");
        _exit(127);
    }
    close(pfd[1]);
    sw_pid = pid; sw_fd = pfd[0];
    sw_w = P_right.w; sw_h = P_right.h;
    sw_frame = (size_t)sw_w * sw_h * 3;
    sw_buf = malloc(sw_frame);
    sw_last = malloc(sw_frame);
    sw_got = 0;
    if (verbose) printf("sw ffmpeg pid=%d, pane %dx%d (%zu bytes/frame)\n", (int)pid, sw_w, sw_h, sw_frame);
    pthread_create(&sw_thr, NULL, sw_reader, NULL);
    return 0;
}

/* ================= main ================= */
/* PICO72: V4L2 CAPTURE 的 mmap 是 uncached(dma-contig), 6.2MB 单线程读只有 ~70MB/s
 * (89ms/帧) -> 只能吃 9fps, 追不上相机 13fps, UDP 队列积压丢包 -> 解码器出错卡死.
 * 用 2 个线程并行拷一半, 看能不能把 89ms 压到 ~45ms. */
struct cpy_arg { unsigned char *dst; const unsigned char *src; size_t n; };
static void *cpy_thr(void *p)
{
    struct cpy_arg *a = (struct cpy_arg *)p;
    memcpy(a->dst, a->src, a->n);
    return NULL;
}
static void cap_copy_par(unsigned char *dst, const unsigned char *src, size_t n, int nthr)
{
    if (nthr < 2) { memcpy(dst, src, n); return; }
    pthread_t th[4];
    struct cpy_arg a[4];
    size_t chunk = n / (size_t)nthr;
    for (int i = 1; i < nthr; i++) {
        a[i].dst = dst + chunk * (size_t)i;
        a[i].src = src + chunk * (size_t)i;
        a[i].n = (i == nthr - 1) ? (n - chunk * (size_t)i) : chunk;
        pthread_create(&th[i], NULL, cpy_thr, &a[i]);
    }
    memcpy(dst, src, chunk);
    for (int i = 1; i < nthr; i++) pthread_join(th[i], NULL);
}

static volatile sig_atomic_t stop = 0;
static void on_sig(int s) { (void)s; stop = 1; }

int main(int argc, char **argv)
{
    const char *hw_uri = NULL, *sw_url = NULL;
    int hw_w = 1280, hw_h = 720, sw_src_w = 1920, sw_src_h = 1080;
    double secs = 0;
    int stretch = 0, nohw = 0, nosw = 0, swap_panes = 0;
    const char *dump_path = NULL;

    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--hw") && i + 1 < argc) hw_uri = argv[++i];
        else if (!strcmp(argv[i], "--sw") && i + 1 < argc) sw_url = argv[++i];
        else if (!strcmp(argv[i], "--hwsize") && i + 1 < argc) sscanf(argv[++i], "%dx%d", &hw_w, &hw_h);
        else if (!strcmp(argv[i], "--swsize") && i + 1 < argc) sscanf(argv[++i], "%dx%d", &sw_src_w, &sw_src_h);
        else if (!strcmp(argv[i], "--secs") && i + 1 < argc) secs = atof(argv[++i]);
        else if (!strcmp(argv[i], "--stretch")) stretch = 1;
        else if (!strcmp(argv[i], "--quiet")) verbose = 0;
        else if (!strcmp(argv[i], "--nohw")) nohw = 1;
        else if (!strcmp(argv[i], "--nosw")) nosw = 1;
        else if (!strcmp(argv[i], "--hwcodec") && i + 1 < argc) { const char *v = argv[++i]; hw_hevc = (strstr(v, "265") != NULL) || !strncmp(v, "hevc", 4); }
        else if (!strcmp(argv[i], "--nthr") && i + 1 < argc) cap_nthr = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--swap")) swap_panes = 1;
        else if (!strcmp(argv[i], "--zc")) zc_mode = 1;
        else if (!strcmp(argv[i], "--dump") && i + 1 < argc) dump_path = argv[++i];
    }
    if (!hw_uri && !sw_url) {
        printf("usage: %s --hw <udp://..|file.h264> --hwsize WxH --sw <rtsp url> --swsize WxH [--secs N] [--stretch]\n", argv[0]);
        return 1;
    }
    if (zc_mode && sw_url) { printf("zc: 零拷贝只支持单路硬解 -> 禁用 sw pane\n"); sw_url = NULL; nosw = 1; }
    setvbuf(stdout, NULL, _IONBF, 0);
    signal(SIGTERM, on_sig); signal(SIGINT, on_sig);

    pane_geom(&P_left, 0, hw_w, hw_h, stretch);
    pane_geom(&P_right, 1, sw_src_w, sw_src_h, stretch);
    if (swap_panes) { struct pane t = P_left; P_left = P_right; P_right = t; }
    printf("pane L: x=%d y=%d %dx%d (src %dx%d)\n", P_left.x, P_left.y, P_left.w, P_left.h, P_left.sw, P_left.sh);
    printf("pane R: x=%d y=%d %dx%d (src %dx%d)\n", P_right.x, P_right.y, P_right.w, P_right.h, P_right.sw, P_right.sh);

    if (kms_init()) return 1;
    if (comp_init()) return 1;
    if (kms_commit(comp_fb, fb_w, fb_h, 1)) printf("WARN initial commit: %s\n", strerror(errno));

    gst_init(NULL, NULL);
    if (!nohw && hw_uri) { if (dec_init(hw_w, hw_h)) return 1; if (hw_pipe_start(hw_uri)) return 1;
        cap_tmp = malloc((size_t)cap_bpl * cap_h); }
    if (!nosw && sw_url) { if (sw_start(sw_url)) return 1; }

    int out_free[OUT_N], out_nfree = 0;
    for (int i = 0; i < out_n; i++) out_free[out_nfree++] = i;

    GstSample *cur = NULL; GstBuffer *cur_buf = NULL; GstMapInfo cur_map; int cur_mapped = 0; size_t cur_off = 0;
    double t0 = now_s(), t_last_commit = 0, t_stat = t0, t_last_hw = t0;
    long n_hw = 0, n_sw = 0, n_commit = 0, n_commit_fail = 0, n_samp = 0, n_it = 0, n_to = 0;
    double t_poll = 0, t_pull = 0, t_blit = 0, t_comm = 0, t_capcpy = 0;
    int dirty = 0;

    while (!stop) {
        if (secs > 0 && now_s() - t0 >= secs) break;
        /* PICO72 看门狗: 解码器出错后会永久不出帧 (vh265 自恢复被 RECEIVER_ACTIVE 关掉),
         * 8 秒没新帧就退出, 由外层 supervisor 重启整条管线。*/
        if (dec_fd >= 0 && now_s() - t_last_hw > 8.0) {
            printf("STALL: no hw frame for %.1fs (hw=%ld samples=%ld) -> exit\n", now_s() - t_last_hw, n_hw, n_samp);
            break;
        }

        struct pollfd pf[2]; int nf = 0, ihw = -1;
        if (dec_fd >= 0) { ihw = nf; pf[nf].fd = dec_fd; pf[nf].events = POLLIN | POLLOUT; nf++; }
        int pto = (cur && out_nfree > 0) ? 0 : 20;
        double tp0 = now_s();
        int pr = poll(pf, nf, pto);
        t_poll += now_s() - tp0;
        if (pr < 0 && errno != EINTR) { printf("poll: %s\n", strerror(errno)); break; }
        n_it++; if (pr == 0) n_to++;

        /* ---- hw decode ---- */
        if (ihw >= 0) {
            if (pf[ihw].revents & (POLLOUT | POLLERR | POLLNVAL)) {
                if (out_nfree < out_n) {
                    struct v4l2_buffer ob;
                    memset(&ob, 0, sizeof ob);
                    ob.type = V4L2_BUF_TYPE_VIDEO_OUTPUT; ob.memory = V4L2_MEMORY_MMAP;
                    if (ioctl(dec_fd, VIDIOC_DQBUF, &ob) == 0) out_free[out_nfree++] = ob.index;
                }
            }
            if (!cur && appsink_v) { double q0 = now_s(); cur = gst_app_sink_try_pull_sample(GST_APP_SINK(appsink_v), 0); t_pull += now_s() - q0; }
            while (cur && out_nfree > 0) {
                if (!cur_mapped) {
                    cur_buf = gst_sample_get_buffer(cur);
                    if (!cur_buf || !gst_buffer_map(cur_buf, &cur_map, GST_MAP_READ)) break;
                    cur_mapped = 1;
                }
                int idx = out_free[--out_nfree];
                size_t nleft = cur_map.size - cur_off;
                size_t chunk = nleft > olen[idx] ? olen[idx] : nleft;
                memcpy(omap[idx], cur_map.data + cur_off, chunk);
                struct v4l2_buffer b;
                memset(&b, 0, sizeof b);
                b.type = V4L2_BUF_TYPE_VIDEO_OUTPUT; b.memory = V4L2_MEMORY_MMAP;
                b.index = idx; b.bytesused = chunk;
                if (ioctl(dec_fd, VIDIOC_QBUF, &b)) {
                    int e = errno; out_free[out_nfree++] = idx;
                    if (e == EINVAL || e == EAGAIN) break;
                    printf("QBUF out: %s\n", strerror(e));
                    break;
                }
                cur_off += chunk;
                if (cur_off < cur_map.size) continue;
                n_samp++;
                gst_buffer_unmap(cur_buf, &cur_map); cur_mapped = 0;
                gst_sample_unref(cur); cur = NULL; cur_off = 0;
                { double q0 = now_s(); cur = gst_app_sink_try_pull_sample(GST_APP_SINK(appsink_v), 0); t_pull += now_s() - q0; }
                if (!cur && appsink_v && gst_app_sink_is_eos(GST_APP_SINK(appsink_v))) { if (verbose) printf("hw eos\n"); break; }
            }
            if (pf[ihw].revents & POLLIN) {
                struct v4l2_buffer b;
                memset(&b, 0, sizeof b);
                b.type = V4L2_BUF_TYPE_VIDEO_CAPTURE; b.memory = V4L2_MEMORY_MMAP;
                if (ioctl(dec_fd, VIDIOC_DQBUF, &b) == 0) {
                    if (b.index < cap_n) {
                        if (zc_mode) {
                            /* 零拷贝: 直接把这个 CAPTURE 缓冲的 fb 提交到主图层 (SRC=cap_w x cap_h -> 全屏) */
                            double q0 = now_s();
                            if (kms_commit(cap_fb[b.index], cap_w, cap_h, 0)) {
                                n_commit_fail++;
                                if (verbose && n_commit_fail < 5) printf("commit fail: %s\n", strerror(errno));
                            } else {
                                n_commit++; t_last_commit = now_s();
                            }
                            t_comm += now_s() - q0;
                            n_hw++; t_last_hw = now_s();
                        } else {
                            { double q0 = now_s();
                              cap_copy_par(cap_tmp, capv[b.index].map, (size_t)cap_bpl * cap_h, cap_nthr);
                              t_capcpy += now_s() - q0;
                              double q1 = now_s(); blit_nn(&P_left, cap_tmp, cap_bpl); t_blit += now_s() - q1; }
                            n_hw++; dirty = 1; t_last_hw = now_s();
                        }
                    }
                    ioctl(dec_fd, VIDIOC_QBUF, &b);
                } else if (errno == EPIPE) { if (verbose) printf("hw drain eos\n"); }
            }
        }

        /* ---- sw pane: reader 线程已读好, 这里把最新一帧贴进右 pane ---- */
        if (sw_fd >= 0) {
            pthread_mutex_lock(&sw_mu);
            if (sw_new == 1) {
                for (int y = 0; y < P_right.h; y++) {
                    memcpy(comp_map + (size_t)(P_right.y + y) * comp_pitch + (size_t)P_right.x * 3,
                           sw_last + (size_t)y * P_right.w * 3, (size_t)P_right.w * 3);
                }
                sw_new = 0;
                n_sw++; dirty = 1;
            }
            pthread_mutex_unlock(&sw_mu);
        }

        double tn = now_s();
        if (dirty && tn - t_last_commit >= 0.033) {
            double q0 = now_s();
#ifdef __arm__
            /* PICO72: dumb buffer 是 cacheable 映射，CPU 写入的数据必须
             * 先用 ARM cacheflush 系统调用回写 D-cache，否则显示端只看到旧的 0（黑屏）。*/
            syscall(0x0f0000 + 2, (unsigned long)comp_map,
                    (unsigned long)(comp_map + comp_size), 0);
#endif
            if (kms_commit(comp_fb, fb_w, fb_h, 0)) { n_commit_fail++; if (verbose && n_commit_fail < 5) printf("commit fail: %s\n", strerror(errno)); }
            else {
                n_commit++;
                if (dump_path && n_commit == 300) {
                    FILE *df = fopen(dump_path, "wb");
                    if (df) { fwrite(comp_map, 1, (size_t)comp_pitch * fb_h, df); fclose(df);
                              printf("dumped comp buffer -> %s\n", dump_path); }
                }
            }
            t_comm += now_s() - q0;
            t_last_commit = tn; dirty = 0;
        }
        if (verbose && tn - t_stat >= 2.0) {
            printf("[stat] hw=%ld sw=%ld commit=%ld(%ld fail) samples=%ld it=%ld to=%ld | poll=%.1f pull=%.1f capcpy=%.1f blit=%.1f comm=%.1f uptime=%.0fs\n",
                   n_hw, n_sw, n_commit, n_commit_fail, n_samp, n_it, n_to, t_poll, t_pull, t_capcpy, t_blit, t_comm, tn - t0);
            t_stat = tn;
        }
    }

    printf("EXIT hw=%ld sw=%ld commit=%ld fail=%ld samples=%ld\n", n_hw, n_sw, n_commit, n_commit_fail, n_samp);
    if (sw_pid > 0) {
        kill(sw_pid, SIGTERM);
        int done = 0;
        for (int i = 0; i < 20; i++) { if (waitpid(sw_pid, NULL, WNOHANG) == sw_pid) { done = 1; break; } usleep(50000); }
        if (!done) { kill(sw_pid, SIGKILL); waitpid(sw_pid, NULL, WNOHANG); }
    }
    if (gpipe) gst_element_set_state(gpipe, GST_STATE_NULL);
    return 0;
}
