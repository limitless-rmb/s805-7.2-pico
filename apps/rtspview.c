/* rtspview.c —— 从 stdin 读 BGR24 原始帧（ffmpeg 软解 RTSP 后管道过来），贴到 DRM primary plane 全屏缩放显示
 * 用法: ffmpeg -i rtsp://... -an -pix_fmt bgr24 -f rawvideo - | ./rtspview <W> <H>
 * 逻辑: dumb buffer 24bpp (W x H)，原子提交 SRC=W×H → CRTC=屏幕分辨率 (缩放由 DRM plane 完成，省 CPU)
 * 作者: PicoClaw / 2026-12-15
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
#include <sys/mman.h>
#include <xf86drm.h>
#include <xf86drmMode.h>

static int drm_fd = -1;
static uint32_t crtc_id = 0, conn_id = 0, pri_id = 0;
static drmModeModeInfo gmode;
static int verbose = 1;
static int SW = 640, SH = 360;

static double now_s(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return ts.tv_sec + ts.tv_nsec / 1e9; }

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

/* 读满 n 字节（stdin 可能被切成小块）；返回 0=成功 1=EOF */
static int read_full(char *buf, size_t n)
{
    size_t got = 0;
    while (got < n) {
        ssize_t r = read(0, buf + got, n - got);
        if (r < 0) { if (errno == EINTR) continue; return 1; }
        if (r == 0) return 1;
        got += (size_t)r;
    }
    return 0;
}

int main(int argc, char **argv)
{
    if (argc >= 3) { SW = atoi(argv[1]); SH = atoi(argv[2]); }
    if (argc >= 4) verbose = atoi(argv[3]);
    if (kms_init()) return 1;

    struct drm_mode_create_dumb cd;
    memset(&cd, 0, sizeof cd);
    cd.width = SW; cd.height = SH; cd.bpp = 24;
    if (drmIoctl(drm_fd, DRM_IOCTL_MODE_CREATE_DUMB, &cd)) { printf("FAIL create dumb: %s\n", strerror(errno)); return 1; }
    struct drm_mode_map_dumb md; memset(&md, 0, sizeof md); md.handle = cd.handle;
    if (drmIoctl(drm_fd, DRM_IOCTL_MODE_MAP_DUMB, &md)) { printf("FAIL map dumb\n"); return 1; }
    unsigned char *map = mmap(NULL, cd.size, PROT_READ | PROT_WRITE, MAP_SHARED, drm_fd, md.offset);
    if (map == MAP_FAILED) { printf("FAIL mmap: %s\n", strerror(errno)); return 1; }
    memset(map, 0, cd.size);
    uint32_t fb = 0;
    if (drmModeAddFB(drm_fd, SW, SH, 24, 24, cd.pitch, cd.handle, &fb)) {
        printf("FAIL addfb: %s\n", strerror(errno)); return 1;
    }
    if (kms_commit(fb, SW, SH, 1)) printf("WARN initial commit: %s\n", strerror(errno));

    size_t fsz = (size_t)SW * 3;
    unsigned char *line = malloc(fsz);
    long n = 0; double t0 = now_s(), tprint = t0;

    for (;;) {
        int eof = 0;
        for (int y = 0; y < SH; y++) {
            if (read_full((char *)line, fsz)) { eof = 1; break; }
            memcpy(map + (size_t)y * cd.pitch, line, fsz);
        }
        if (eof) break;
        if (kms_commit(fb, SW, SH, 0)) printf("commit fail: %s\n", strerror(errno));
        n++;
        double t = now_s();
        if (t - tprint >= 2.0) {
            printf("frame %ld  %.1f fps\n", n, n / (t - t0));
            fflush(stdout);
            tprint = t;
        }
    }
    double t = now_s();
    printf("EOF frames=%ld avg=%.1f fps\n", n, n / (t - t0 ? t - t0 : 1));
    return 0;
}
