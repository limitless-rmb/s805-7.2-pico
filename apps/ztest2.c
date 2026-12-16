/* ztest.c —— 定位 VD1 绿屏：dumb GEM vs prime import GEM
 * 用法: ./ztest dumb|rt|dumbu|rtu [hold秒]
 *   dumb  = dumb buffer 造 NV12(按 V 在前写) → FB → VD1
 *   rt    = 同上但经过 prime export/import 往返
 *   dumbu / rtu = 按 U 在前(NV12) 写，用于对比
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <time.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <xf86drm.h>
#include <xf86drmMode.h>
#include <drm_fourcc.h>

static int drm_fd = -1;
static uint32_t crtc_id, conn_id, ov_id, pri_id;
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

static uint64_t prop_range_max(int type, uint32_t id, const char *name)
{
    drmModeObjectProperties *ps = drmModeObjectGetProperties(drm_fd, id, type);
    uint64_t out = 0;
    if (!ps) return 0;
    for (uint32_t i = 0; i < ps->count_props; i++) {
        drmModePropertyRes *p = drmModeGetProperty(drm_fd, ps->props[i]);
        if (p && !strcmp(p->name, name) && (p->flags & DRM_MODE_PROP_RANGE) && p->count_values >= 2)
            out = p->values[1];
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
    drmSetClientCap(drm_fd, DRM_CLIENT_CAP_UNIVERSAL_PLANES, 1);
    drmSetClientCap(drm_fd, DRM_CLIENT_CAP_ATOMIC, 1);
    if (drmSetMaster(drm_fd)) printf("WARN setmaster: %s\n", strerror(errno));

    drmModeRes *res = drmModeGetResources(drm_fd);
    if (!res) { printf("FAIL resources\n"); return -1; }
    memset(&gmode, 0, sizeof gmode);
    for (int i = 0; i < res->count_connectors; i++) {
        drmModeConnector *c = drmModeGetConnector(drm_fd, res->connectors[i]);
        if (!c) continue;
        if (c->connection == DRM_MODE_CONNECTED && c->count_modes > 0 && !conn_id) {
            conn_id = c->connector_id;
            gmode = c->modes[0];
            for (int m = 0; m < c->count_modes; m++)
                if (c->modes[m].hdisplay > gmode.hdisplay) gmode = c->modes[m];
            {
                const char *zm = getenv("ZMODE");
                if (zm) {
                    int zw = 0, zh = 0;
                    if (sscanf(zm, "%dx%d", &zw, &zh) == 2) {
                        for (int m = 0; m < c->count_modes; m++)
                            if (c->modes[m].hdisplay == zw && c->modes[m].vdisplay == zh) {
                                gmode = c->modes[m];
                                printf("ZMODE picked %dx%d\n", zw, zh);
                                break;
                            }
                    }
                }
            }
            if (c->encoder_id) {
                drmModeEncoder *e = drmModeGetEncoder(drm_fd, c->encoder_id);
                if (e) { crtc_id = e->crtc_id; drmModeFreeEncoder(e); }
            }
        }
        drmModeFreeConnector(c);
    }
    if (!conn_id) { printf("FAIL no connector\n"); return -1; }
    if (!crtc_id) crtc_id = res->crtcs[0];
    drmModeFreeResources(res);

    drmModePlaneRes *pres = drmModeGetPlaneResources(drm_fd);
    for (uint32_t i = 0; i < pres->count_planes; i++) {
        drmModePlane *p = drmModeGetPlane(drm_fd, pres->planes[i]);
        if (!p) continue;
        int nv = 0;
        for (uint32_t f = 0; f < p->count_formats; f++)
            if (p->formats[f] == DRM_FORMAT_NV12) nv = 1;
        int type = -1;
        drmModeObjectProperties *pp = drmModeObjectGetProperties(drm_fd, p->plane_id, DRM_MODE_OBJECT_PLANE);
        if (pp) {
            for (uint32_t k = 0; k < pp->count_props; k++) {
                drmModePropertyRes *pr = drmModeGetProperty(drm_fd, pp->props[k]);
                if (pr && !strcmp(pr->name, "type")) type = pp->prop_values[k];
                if (pr) drmModeFreeProperty(pr);
            }
            drmModeFreeObjectProperties(pp);
        }
        if (nv && type == DRM_PLANE_TYPE_OVERLAY && !ov_id) ov_id = p->plane_id;
        if (type == DRM_PLANE_TYPE_PRIMARY && !pri_id) pri_id = p->plane_id;
        drmModeFreePlane(p);
    }
    drmModeFreePlaneResources(pres);
    printf("mode %dx%d crtc=%u conn=%u ov=%u pri=%u\n",
           gmode.hdisplay, gmode.vdisplay, crtc_id, conn_id, ov_id, pri_id);
    return (ov_id && pri_id) ? 0 : -1;
}

/* 建一个 dumb NV12 buffer，返回 fb_id；同时给出 handle/pitch */
static int g_bars = 0;

static uint32_t mk_nv12(int w, int h, int Y, int U, int V, int vu_first,
                        uint32_t *out_h, uint32_t *out_pitch)
{
    struct drm_mode_create_dumb cd;
    memset(&cd, 0, sizeof cd);
    cd.width = w; cd.height = h * 3 / 2; cd.bpp = 8;
    if (drmIoctl(drm_fd, DRM_IOCTL_MODE_CREATE_DUMB, &cd)) {
        printf("FAIL create dumb: %s\n", strerror(errno)); return 0;
    }
    struct drm_mode_map_dumb md;
    memset(&md, 0, sizeof md);
    md.handle = cd.handle;
    if (drmIoctl(drm_fd, DRM_IOCTL_MODE_MAP_DUMB, &md)) {
        printf("FAIL map dumb: %s\n", strerror(errno)); return 0;
    }
    unsigned char *m = mmap(NULL, cd.size, PROT_READ | PROT_WRITE, MAP_SHARED, drm_fd, md.offset);
    if (m == MAP_FAILED) { printf("FAIL mmap: %s\n", strerror(errno)); return 0; }

    size_t ysz = (size_t)cd.pitch * h;
    if (g_bars) {
        /* 四条竖带：白/红/绿/蓝 */
        for (int y = 0; y < h; y++) {
            unsigned char *row = m + (size_t)y * cd.pitch;
            for (int x = 0; x < w; x++) {
                int bar = x * 4 / w;
                int yv = (bar == 0) ? 235 : (bar == 1) ? 81 : (bar == 2) ? 145 : 41;
                row[x] = (unsigned char)yv;
            }
        }
        /* UV 平面：每 2 列一对，按条取色 */
        unsigned char *uvp = m + ysz;
        for (int y = 0; y < h / 2; y++) {
            unsigned char *row = uvp + (size_t)y * cd.pitch;
            for (int x = 0; x < w; x += 2) {
                int bar = x * 4 / w;
                int u = (bar == 0) ? 128 : (bar == 1) ? 90 : (bar == 2) ? 54 : 240;
                int v = (bar == 0) ? 128 : (bar == 1) ? 240 : (bar == 2) ? 34 : 110;
                row[x]     = (unsigned char)(vu_first ? v : u);
                row[x + 1] = (unsigned char)(vu_first ? u : v);
            }
        }
    } else {
        memset(m, Y, ysz);
        unsigned char *uv = m + ysz;
        size_t n2 = (size_t)cd.pitch * (h / 2);
        for (size_t i = 0; i + 1 < n2; i += 2) {
            uv[i]     = vu_first ? V : U;
            uv[i + 1] = vu_first ? U : V;
        }
    }
    msync(m, cd.size, MS_SYNC);
    usleep(300000);   /* 等 write-combine 写缓冲落盘 */
#ifdef __arm__
    /* PICO72: dumb buffer 可能是 cacheable 映射，CPU 写的数据还在 cache 里，
     * 而 VD1 是硬件直接读内存 —— 不回写就只读到旧的 0（= 纯绿）。
     * 用 ARM 私有 cacheflush 系统调用强制刷 D-cache。*/
    {
        long r = syscall(0x0f0000 + 2, (unsigned long)m,
                         (unsigned long)(m + cd.size), 0);
        printf("cacheflush -> %ld\n", r);
    }
#endif

    uint32_t hd[4] = { cd.handle, cd.handle, 0, 0 };
    uint32_t pt[4] = { cd.pitch, cd.pitch, 0, 0 };
    uint32_t of[4] = { 0, (uint32_t)ysz, 0, 0 };
    uint32_t fb = 0;
    if (drmModeAddFB2(drm_fd, w, h, DRM_FORMAT_NV12, hd, pt, of, &fb, 0)) {
        printf("FAIL addfb NV12: %s\n", strerror(errno)); return 0;
    }
    printf("dumb: handle=%u pitch=%u size=%u fb=%u\n", cd.handle, cd.pitch, cd.size, fb);
    printf("READBACK: Y[0]=%d Y[mid]=%d UV[0]=%d UV[1]=%d UV[mid]=%d\n",
           m[0], m[ysz / 2], m[ysz], m[ysz + 1], m[ysz + ysz / 4]);
    *out_h = cd.handle; *out_pitch = cd.pitch;
    return fb;
}

/* dumb handle → prime fd → prime handle → 新 fb（模拟 dma-buf 导入）*/
static uint32_t roundtrip_fb(uint32_t w, uint32_t h, uint32_t handle, uint32_t pitch, uint32_t ysz)
{
    int dfd = -1;
    if (drmPrimeHandleToFD(drm_fd, handle, DRM_CLOEXEC, &dfd)) {
        printf("FAIL handle->fd: %s\n", strerror(errno)); return 0;
    }
    uint32_t h2 = 0;
    if (drmPrimeFDToHandle(drm_fd, dfd, &h2)) {
        printf("FAIL fd->handle: %s\n", strerror(errno)); return 0;
    }
    printf("roundtrip: fd=%d new_handle=%u\n", dfd, h2);
    uint32_t hd[4] = { h2, h2, 0, 0 };
    uint32_t pt[4] = { pitch, pitch, 0, 0 };
    uint32_t of[4] = { 0, ysz, 0, 0 };
    uint32_t fb = 0;
    if (drmModeAddFB2(drm_fd, w, h, DRM_FORMAT_NV12, hd, pt, of, &fb, 0)) {
        printf("FAIL addfb(rt) NV12: %s\n", strerror(errno)); return 0;
    }
    printf("roundtrip fb=%u\n", fb);
    return fb;
}

/* PICO72: YUYV packed 测试图（单 canvas，验证 meson8b VD1 是否只支持 packed） */

static uint32_t mk_yuyv(int w, int h, int Y, int U, int V,
                        uint32_t *out_h, uint32_t *out_pitch)
{
    struct drm_mode_create_dumb cd;
    memset(&cd, 0, sizeof cd);
    cd.width = w; cd.height = h; cd.bpp = 16;
    if (drmIoctl(drm_fd, DRM_IOCTL_MODE_CREATE_DUMB, &cd)) {
        printf("FAIL create dumb(yuyv): %s\n", strerror(errno)); return 0;
    }
    struct drm_mode_map_dumb md;
    memset(&md, 0, sizeof md);
    md.handle = cd.handle;
    if (drmIoctl(drm_fd, DRM_IOCTL_MODE_MAP_DUMB, &md)) {
        printf("FAIL map dumb(yuyv): %s\n", strerror(errno)); return 0;
    }
    unsigned char *m = mmap(NULL, cd.size, PROT_READ | PROT_WRITE, MAP_SHARED, drm_fd, md.offset);
    if (m == MAP_FAILED) { printf("FAIL mmap(yuyv): %s\n", strerror(errno)); return 0; }

    for (int y = 0; y < h; y++) {
        unsigned char *row = m + (size_t)y * cd.pitch;
        for (int x = 0; x + 1 < w; x += 2) {
            int yv = Y, uv = U, vv = V;
            int bar = x * 4 / w;      /* 0..3 四条竖带 */
            if (g_bars) {
                switch (bar) {
                case 0: yv = 235; uv = 128; vv = 128; break;  /* 白 */
                case 1: yv = 81;  uv = 90;  vv = 240; break;  /* 红 */
                case 2: yv = 145; uv = 54;  vv = 34;  break;  /* 绿 */
                default: yv = 41; uv = 240; vv = 110; break;  /* 蓝 */
                }
            }
            row[x * 2 + 0] = (unsigned char)yv;
            row[x * 2 + 1] = (unsigned char)uv;
            row[x * 2 + 2] = (unsigned char)yv;
            row[x * 2 + 3] = (unsigned char)vv;
        }
    }
    msync(m, cd.size, MS_SYNC);
    usleep(300000);   /* 等 write-combine 写缓冲落盘 */
#ifdef __arm__
    {
        long r = syscall(0x0f0000 + 2, (unsigned long)m,
                         (unsigned long)(m + cd.size), 0);
        printf("cacheflush -> %ld\n", r);
    }
#endif
    uint32_t hd[4] = { cd.handle, 0, 0, 0 };
    uint32_t pt[4] = { cd.pitch, 0, 0, 0 };
    uint32_t of[4] = { 0, 0, 0, 0 };
    uint32_t fb = 0;
    if (drmModeAddFB2(drm_fd, w, h, DRM_FORMAT_YUYV, hd, pt, of, &fb, 0)) {
        printf("FAIL addfb YUYV: %s\n", strerror(errno)); return 0;
    }
    printf("yuyv: handle=%u pitch=%u size=%u fb=%u\n", cd.handle, cd.pitch, cd.size, fb);
    *out_h = cd.handle; *out_pitch = cd.pitch;
    return fb;
}

static uint32_t mk_primary_black(void)
{
    struct drm_mode_create_dumb cd;
    memset(&cd, 0, sizeof cd);
    cd.width = gmode.hdisplay; cd.height = gmode.vdisplay; cd.bpp = 24;
    if (drmIoctl(drm_fd, DRM_IOCTL_MODE_CREATE_DUMB, &cd)) {
        printf("FAIL create dumb(pri): %s\n", strerror(errno)); return 0;
    }
    struct drm_mode_map_dumb md;
    memset(&md, 0, sizeof md); md.handle = cd.handle;
    if (!drmIoctl(drm_fd, DRM_IOCTL_MODE_MAP_DUMB, &md)) {
        void *p = mmap(NULL, cd.size, PROT_READ | PROT_WRITE, MAP_SHARED, drm_fd, md.offset);
        if (p != MAP_FAILED) { memset(p, 0x40, cd.size); msync(p, cd.size, MS_SYNC);
#ifdef __arm__
            syscall(0x0f0000 + 2, (unsigned long)p, (unsigned long)p + cd.size, 0);
#endif
            usleep(200000); }
    }
    uint32_t hd[4] = { cd.handle, 0, 0, 0 };
    uint32_t pt[4] = { cd.pitch, 0, 0, 0 };
    uint32_t of[4] = { 0, 0, 0, 0 };
    uint32_t fb = 0;
    if (drmModeAddFB2(drm_fd, gmode.hdisplay, gmode.vdisplay, DRM_FORMAT_RGB888, hd, pt, of, &fb, 0))
        printf("FAIL addfb pri: %s\n", strerror(errno));
    else
        printf("primary black fb=%u (pitch=%u)\n", fb, cd.pitch);
    return fb;
}

static int setup_base(int disable_pri)
{
    uint32_t blob = 0;
    if (drmModeCreatePropertyBlob(drm_fd, &gmode, sizeof gmode, &blob)) {
        printf("FAIL blob: %s\n", strerror(errno)); return -1;
    }
    /* 1) 强制先关 crtc：让下一次 enable 真的走 atomic_enable
     *    （否则 crtc 一直 active，VPP_MISC 永远不会被重新设置 → 全 0 → 绿屏）*/
    drmModeAtomicReq *r0 = drmModeAtomicAlloc();
#define ADDR(t, o, n, v) do { uint32_t _p = pid_of(t, o, n); \
        if (_p) drmModeAtomicAddProperty(r0, o, _p, (uint64_t)(v)); } while (0)
    ADDR(DRM_MODE_OBJECT_CRTC, crtc_id, "ACTIVE", 0);
    ADDR(DRM_MODE_OBJECT_PLANE, pri_id, "CRTC_ID", 0);
    ADDR(DRM_MODE_OBJECT_PLANE, pri_id, "FB_ID", 0);
    ADDR(DRM_MODE_OBJECT_PLANE, ov_id, "CRTC_ID", 0);
    ADDR(DRM_MODE_OBJECT_PLANE, ov_id, "FB_ID", 0);
    drmModeAtomicCommit(drm_fd, r0, DRM_MODE_ATOMIC_ALLOW_MODESET, NULL);
    drmModeAtomicFree(r0);
    usleep(80000);

    /* 2) 再开 */
    drmModeAtomicReq *req = drmModeAtomicAlloc();
#define ADD(t, o, n, v) do { uint32_t _p = pid_of(t, o, n); \
        if (_p) drmModeAtomicAddProperty(req, o, _p, (uint64_t)(v)); } while (0)
    ADD(DRM_MODE_OBJECT_CRTC, crtc_id, "MODE_ID", blob);
    ADD(DRM_MODE_OBJECT_CRTC, crtc_id, "ACTIVE", 1);
    ADD(DRM_MODE_OBJECT_CONNECTOR, conn_id, "CRTC_ID", crtc_id);
    if (disable_pri) {
        ADD(DRM_MODE_OBJECT_PLANE, pri_id, "CRTC_ID", 0);
        ADD(DRM_MODE_OBJECT_PLANE, pri_id, "FB_ID", 0);
    } else {
        static uint32_t pfb = 0;
        if (!pfb) pfb = mk_primary_black();
        if (pfb) {
            ADD(DRM_MODE_OBJECT_PLANE, pri_id, "CRTC_ID", crtc_id);
            ADD(DRM_MODE_OBJECT_PLANE, pri_id, "FB_ID", pfb);
            ADD(DRM_MODE_OBJECT_PLANE, pri_id, "SRC_W", (uint64_t)gmode.hdisplay << 16);
            ADD(DRM_MODE_OBJECT_PLANE, pri_id, "SRC_H", (uint64_t)gmode.vdisplay << 16);
            ADD(DRM_MODE_OBJECT_PLANE, pri_id, "CRTC_X", 0);
            ADD(DRM_MODE_OBJECT_PLANE, pri_id, "CRTC_Y", 0);
            ADD(DRM_MODE_OBJECT_PLANE, pri_id, "CRTC_W", gmode.hdisplay);
            ADD(DRM_MODE_OBJECT_PLANE, pri_id, "CRTC_H", gmode.vdisplay);
        }
    }
    int r = drmModeAtomicCommit(drm_fd, req, DRM_MODE_ATOMIC_ALLOW_MODESET, NULL);
    if (r) printf("WARN base commit: %s\n", strerror(errno));
    drmModeAtomicFree(req);
    usleep(80000);
    return 0;
}

static int show_vd1(uint32_t fb, int w, int h)
{
    drmModeAtomicReq *req = drmModeAtomicAlloc();
    uint32_t p;
    int dw = gmode.hdisplay, dh = gmode.vdisplay;
    int sc = (dw * 100 / w < dh * 100 / h) ? (dw * 100 / w) : (dh * 100 / h);
    int tw = (int)((long)w * sc / 100), th = (int)((long)h * sc / 100);
    int tx = (dw - tw) / 2, ty = (dh - th) / 2;
    if ((p = pid_of(DRM_MODE_OBJECT_PLANE, ov_id, "CRTC_ID"))) drmModeAtomicAddProperty(req, ov_id, p, crtc_id);
    if ((p = pid_of(DRM_MODE_OBJECT_PLANE, ov_id, "FB_ID"))) drmModeAtomicAddProperty(req, ov_id, p, fb);
    if ((p = pid_of(DRM_MODE_OBJECT_PLANE, ov_id, "SRC_X"))) drmModeAtomicAddProperty(req, ov_id, p, 0);
    if ((p = pid_of(DRM_MODE_OBJECT_PLANE, ov_id, "SRC_Y"))) drmModeAtomicAddProperty(req, ov_id, p, 0);
    if ((p = pid_of(DRM_MODE_OBJECT_PLANE, ov_id, "SRC_W"))) drmModeAtomicAddProperty(req, ov_id, p, (uint64_t)w << 16);
    if ((p = pid_of(DRM_MODE_OBJECT_PLANE, ov_id, "SRC_H"))) drmModeAtomicAddProperty(req, ov_id, p, (uint64_t)h << 16);
    if ((p = pid_of(DRM_MODE_OBJECT_PLANE, ov_id, "CRTC_X"))) drmModeAtomicAddProperty(req, ov_id, p, tx);
    if ((p = pid_of(DRM_MODE_OBJECT_PLANE, ov_id, "CRTC_Y"))) drmModeAtomicAddProperty(req, ov_id, p, ty);
    if ((p = pid_of(DRM_MODE_OBJECT_PLANE, ov_id, "CRTC_W"))) drmModeAtomicAddProperty(req, ov_id, p, tw);
    if ((p = pid_of(DRM_MODE_OBJECT_PLANE, ov_id, "CRTC_H"))) drmModeAtomicAddProperty(req, ov_id, p, th);
    uint64_t zm = prop_range_max(DRM_MODE_OBJECT_PLANE, ov_id, "zpos");
    if (zm && (p = pid_of(DRM_MODE_OBJECT_PLANE, ov_id, "zpos")))
        drmModeAtomicAddProperty(req, ov_id, p, zm);
    int r = drmModeAtomicCommit(drm_fd, req, 0, NULL);
    if (r) printf("FAIL vd1 commit: %s\n", strerror(errno));
    drmModeAtomicFree(req);
    return r;
}

int main(int argc, char **argv)
{
    const char *mode = argc > 1 ? argv[1] : "dumb";
    int hold = argc > 2 ? atoi(argv[2]) : 15;
    if (kms_init()) return 1;

    /* 测试图：白 / 红 / 蓝 三色纵向带，便于肉眼和摄像头判定 */
    int W = 1280, H = 720;
    if (getenv("ZW")) W = atoi(getenv("ZW"));
    if (getenv("ZH")) H = atoi(getenv("ZH"));
    int Y = 235, U = 128, V = 128;      /* 白 */
    if (argc > 3) Y = atoi(argv[3]);
    if (argc > 4) U = atoi(argv[4]);
    if (argc > 5) V = atoi(argv[5]);
    if (strstr(mode, "red"))  { Y = 81;  U = 90;  V = 240; }
    else if (strstr(mode, "blue")) { Y = 41; U = 240; V = 110; }

    int vu = strchr(mode, 'u') ? 0 : 1;   /* 默认 V 在前 */
    uint32_t hh = 0, pitch = 0;
    uint32_t fb;
    if (strstr(mode, "yuyv")) {
        g_bars = strstr(mode, "bar") != NULL;
        fb = mk_yuyv(W, H, Y, U, V, &hh, &pitch);   /* packed 单平面 */
    } else {
        g_bars = strstr(mode, "bar") != NULL;
        fb = mk_nv12(W, H, Y, U, V, vu, &hh, &pitch);
    }
    if (!fb) return 1;

    if (!strncmp(mode, "rt", 2)) {
        uint32_t fb2 = roundtrip_fb(W, H, hh, pitch, pitch * H);
        if (!fb2) return 1;
        fb = fb2;
    }

    setup_base(1);   /* PICO72: 启用黑色 primary 作为 VPP 底层，VD1 叠在上面 */
    if (show_vd1(fb, W, H)) return 1;
    printf("SHOWING %s  Y=%d U=%d V=%d vu_first=%d  hold=%ds\n", mode, Y, U, V, vu, hold);
    fflush(stdout);

    time_t t0 = time(NULL);
    show_vd1(fb, W, H);          /* 只提交一次，方便在线改寄存器试验 */
    while (time(NULL) - t0 < hold)
        sleep(1);
    printf("DONE\n");
    return 0;
}
