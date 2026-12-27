#include "display.h"
#include "klog.h"

#include <dirent.h>
#include <drm/drm.h>
#include <drm/drm_mode.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <linux/kd.h>
#include <log/log.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#define DEFAULT_BL_DIR "/sys/class/leds/lcd-backlight"

static uint32_t min_u32(uint32_t a, uint32_t b) {
    return a < b ? a : b;
}

static int read_int_file(const char *path, int fallback) {
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return fallback;
    char buf[32];
    ssize_t n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0)
        return fallback;
    buf[n] = '\0';
    return (int)strtol(buf, NULL, 10);
}

static int write_int_file(const char *path, int val) {
    int fd = open(path, O_WRONLY | O_CLOEXEC);
    if (fd < 0)
        return -1;
    char buf[32];
    int len = snprintf(buf, sizeof(buf), "%d", val);
    ssize_t n = (len > 0) ? write(fd, buf, (size_t)len) : -1;
    close(fd);
    return (n > 0) ? 0 : -1;
}

static int try_backlight_dir(struct display_ctx *d, const char *dir) {
    char br[128];
    char mx[128];
    int n1 = snprintf(br, sizeof(br), "%s/brightness", dir);
    int n2 = snprintf(mx, sizeof(mx), "%s/max_brightness", dir);
    if (n1 < 0 || (size_t)n1 >= sizeof(br) || n2 < 0 || (size_t)n2 >= sizeof(mx))
        return -1;
    if (access(br, F_OK) != 0)
        return -1;
    strncpy(d->bl_brightness_path, br, sizeof(d->bl_brightness_path) - 1);
    strncpy(d->bl_max_path, mx, sizeof(d->bl_max_path) - 1);
    return 0;
}

static void probe_backlight(struct display_ctx *d) {
    const char *candidates[] = {
        "/sys/class/leds/lcd-backlight",
        "/sys/class/leds/backlight",
    };
    for (size_t i = 0; i < sizeof(candidates) / sizeof(candidates[0]); i++) {
        if (try_backlight_dir(d, candidates[i]) == 0)
            goto found;
    }

    DIR *dir = opendir("/sys/class/backlight");
    if (dir) {
        struct dirent *ent;
        while ((ent = readdir(dir)) != NULL) {
            if (ent->d_name[0] == '.')
                continue;
            char path[112];
            int n = snprintf(path, sizeof(path), "/sys/class/backlight/%s", ent->d_name);
            if (n > 0 && (size_t)n < sizeof(path) && try_backlight_dir(d, path) == 0) {
                closedir(dir);
                goto found;
            }
        }
        closedir(dir);
    }

    (void)snprintf(d->bl_brightness_path, sizeof(d->bl_brightness_path),
                   "%s/brightness", DEFAULT_BL_DIR);
    (void)snprintf(d->bl_max_path, sizeof(d->bl_max_path),
                   "%s/max_brightness", DEFAULT_BL_DIR);

found:
    d->max_brightness = read_int_file(d->bl_max_path, 255);
    if (d->max_brightness <= 0)
        d->max_brightness = 255;
}

static int drm_ioctl_retry(int fd, unsigned long req, void *arg) {
    int r;
    do {
        r = ioctl(fd, req, arg);
    } while (r == -1 && (errno == EINTR || errno == EAGAIN));
    return r;
}

static void sleep_ms(int ms) {
    struct timespec ts;
    ts.tv_sec = ms / 1000;
    ts.tv_nsec = (long)(ms % 1000) * 1000000L;
    while (nanosleep(&ts, &ts) == -1 && errno == EINTR) {
    }
}

static int drm_set_master_retry(int fd) {
    for (int i = 0; i < 5; i++) {
        if (drm_ioctl_retry(fd, DRM_IOCTL_SET_MASTER, NULL) == 0)
            return 0;
        if (errno != EACCES && errno != EBUSY && errno != EAGAIN)
            return -1;
        sleep_ms(20);
    }
    return -1;
}

static int drm_create_dumb(struct display_ctx *d, int idx) {
    struct drm_mode_create_dumb creq;
    memset(&creq, 0, sizeof(creq));
    creq.width = (uint32_t)d->width;
    creq.height = (uint32_t)d->height;
    creq.bpp = 32;
    if (drm_ioctl_retry(d->fd, DRM_IOCTL_MODE_CREATE_DUMB, &creq) < 0)
        return -1;
    if (creq.pitch == 0 || creq.size == 0 ||
        creq.pitch > (uint32_t)INT32_MAX || creq.size > SIZE_MAX)
        return -1;

    d->handle[idx] = creq.handle;
    d->size[idx] = creq.size;
    d->stride = (int)creq.pitch;

    struct drm_mode_fb_cmd fb;
    memset(&fb, 0, sizeof(fb));
    fb.width = (uint32_t)d->width;
    fb.height = (uint32_t)d->height;
    fb.pitch = creq.pitch;
    fb.bpp = 32;
    fb.depth = 24;
    fb.handle = creq.handle;
    if (drm_ioctl_retry(d->fd, DRM_IOCTL_MODE_ADDFB, &fb) < 0)
        return -1;
    d->fb_id[idx] = fb.fb_id;

    struct drm_mode_map_dumb mreq;
    memset(&mreq, 0, sizeof(mreq));
    mreq.handle = creq.handle;
    if (drm_ioctl_retry(d->fd, DRM_IOCTL_MODE_MAP_DUMB, &mreq) < 0)
        return -1;

    void *ptr = mmap(NULL, (size_t)creq.size, PROT_READ | PROT_WRITE, MAP_SHARED,
                     d->fd, (off_t)mreq.offset);
    if (ptr == MAP_FAILED)
        return -1;
    d->map[idx] = (uint8_t *)ptr;
    memset(d->map[idx], 0, (size_t)creq.size);
    return 0;
}

static uint32_t drm_pick_crtc(int fd, const struct drm_mode_get_connector *conn,
                              const uint32_t *c_encs, uint32_t n_c_encs,
                              const uint32_t *crtcs, uint32_t n_crtcs) {
    if (conn->encoder_id != 0) {
        struct drm_mode_get_encoder enc;
        memset(&enc, 0, sizeof(enc));
        enc.encoder_id = conn->encoder_id;
        if (drm_ioctl_retry(fd, DRM_IOCTL_MODE_GETENCODER, &enc) == 0 && enc.crtc_id != 0)
            return enc.crtc_id;
    }

    if (c_encs) {
        for (uint32_t e = 0; e < n_c_encs; e++) {
            struct drm_mode_get_encoder enc;
            memset(&enc, 0, sizeof(enc));
            enc.encoder_id = c_encs[e];
            if (drm_ioctl_retry(fd, DRM_IOCTL_MODE_GETENCODER, &enc) != 0)
                continue;
            if (enc.crtc_id != 0)
                return enc.crtc_id;
            for (uint32_t c = 0; c < n_crtcs; c++) {
                if (enc.possible_crtcs & (1u << c))
                    return crtcs[c];
            }
        }
    }

    return crtcs[0];
}

static int drm_open_path(struct display_ctx *d, const char *path) {
    int fd = open(path, O_RDWR | O_CLOEXEC);
    if (fd < 0)
        return -1;

    (void)drm_set_master_retry(fd);

    struct drm_mode_card_res res;
    memset(&res, 0, sizeof(res));
    if (drm_ioctl_retry(fd, DRM_IOCTL_MODE_GETRESOURCES, &res) < 0) {
        close(fd);
        return -1;
    }
    if (res.count_connectors == 0 || res.count_crtcs == 0) {
        close(fd);
        return -1;
    }

    uint32_t alloc_conns = res.count_connectors;
    uint32_t alloc_crtcs = res.count_crtcs;
    uint32_t alloc_encs = res.count_encoders;
    uint32_t alloc_fbs = res.count_fbs;

    uint32_t *conns = calloc(alloc_conns, sizeof(uint32_t));
    uint32_t *crtcs = calloc(alloc_crtcs, sizeof(uint32_t));
    uint32_t *encs = alloc_encs ? calloc(alloc_encs, sizeof(uint32_t)) : NULL;
    uint32_t *fbs = alloc_fbs ? calloc(alloc_fbs, sizeof(uint32_t)) : NULL;
    if (!encs)
        alloc_encs = 0;
    if (!fbs)
        alloc_fbs = 0;
    res.count_encoders = alloc_encs;
    res.count_fbs = alloc_fbs;
    res.connector_id_ptr = (uint64_t)(uintptr_t)conns;
    res.crtc_id_ptr = (uint64_t)(uintptr_t)crtcs;
    res.encoder_id_ptr = (uint64_t)(uintptr_t)encs;
    res.fb_id_ptr = (uint64_t)(uintptr_t)fbs;

    if (!conns || !crtcs || drm_ioctl_retry(fd, DRM_IOCTL_MODE_GETRESOURCES, &res) < 0) {
        free(conns);
        free(crtcs);
        free(encs);
        free(fbs);
        close(fd);
        return -1;
    }

    uint32_t n_conns = min_u32(alloc_conns, res.count_connectors);
    uint32_t n_crtcs = min_u32(alloc_crtcs, res.count_crtcs);
    if (n_conns == 0 || n_crtcs == 0) {
        free(conns);
        free(crtcs);
        free(encs);
        free(fbs);
        close(fd);
        return -1;
    }

    uint32_t chosen_conn = 0;
    uint32_t chosen_crtc = crtcs[0];
    struct drm_mode_modeinfo *mode = calloc(1, sizeof(*mode));
    if (!mode) {
        free(conns);
        free(crtcs);
        free(encs);
        free(fbs);
        close(fd);
        return -1;
    }

    int found = 0;
    for (uint32_t i = 0; i < n_conns && !found; i++) {
        struct drm_mode_get_connector conn;
        memset(&conn, 0, sizeof(conn));
        conn.connector_id = conns[i];
        if (drm_ioctl_retry(fd, DRM_IOCTL_MODE_GETCONNECTOR, &conn) < 0)
            continue;
        if (conn.count_modes == 0)
            continue;

        uint32_t alloc_modes = conn.count_modes;
        uint32_t alloc_c_encs = conn.count_encoders;
        struct drm_mode_modeinfo *modes = calloc(alloc_modes, sizeof(*modes));
        uint32_t *c_encs = alloc_c_encs ? calloc(alloc_c_encs, sizeof(uint32_t)) : NULL;
        if (!c_encs)
            alloc_c_encs = 0;
        conn.count_encoders = alloc_c_encs;
        conn.modes_ptr = (uint64_t)(uintptr_t)modes;
        conn.encoders_ptr = (uint64_t)(uintptr_t)c_encs;
        conn.count_props = 0;

        if (modes && drm_ioctl_retry(fd, DRM_IOCTL_MODE_GETCONNECTOR, &conn) == 0 &&
            conn.connection == 1) {
            uint32_t n_modes = min_u32(alloc_modes, conn.count_modes);
            uint32_t n_c_encs = min_u32(alloc_c_encs, conn.count_encoders);
            if (n_modes > 0) {
                struct drm_mode_modeinfo picked = modes[0];
                for (uint32_t m = 0; m < n_modes; m++) {
                    if (modes[m].type & DRM_MODE_TYPE_PREFERRED) {
                        picked = modes[m];
                        break;
                    }
                }
                if (picked.hdisplay > 0 && picked.vdisplay > 0) {
                    chosen_conn = conn.connector_id;
                    *mode = picked;
                    chosen_crtc = drm_pick_crtc(fd, &conn, c_encs, n_c_encs, crtcs, n_crtcs);
                    found = 1;
                }
            }
        }
        free(modes);
        free(c_encs);
    }

    free(conns);
    free(crtcs);
    free(encs);
    free(fbs);

    if (!found) {
        ALOGE("no connected DRM connector found on %s", path);
        free(mode);
        close(fd);
        return -1;
    }

    d->fd = fd;
    d->is_drm = 1;
    d->conn_id = chosen_conn;
    d->crtc_id = chosen_crtc;
    d->width = (int)mode->hdisplay;
    d->height = (int)mode->vdisplay;
    d->mode_w = mode->hdisplay;
    d->mode_h = mode->vdisplay;
    d->bpp = 32;
    d->fb_red_off = 16;
    d->fb_green_off = 8;
    d->fb_blue_off = 0;
    d->fb_red_len = 8;
    d->fb_green_len = 8;
    d->fb_blue_len = 8;
    d->saved_mode = mode;

    if (drm_create_dumb(d, 0) < 0 || drm_create_dumb(d, 1) < 0) {
        ALOGE("drm_create_dumb failed on %s: %s", path, strerror(errno));
        display_close(d);
        return -1;
    }

    ALOGI("DRM ready (%s): %dx%d stride=%d conn=%u crtc=%u",
          path, d->width, d->height, d->stride, d->conn_id, d->crtc_id);
    return 0;
}

static int drm_open_dev(struct display_ctx *d) {
    char path[32];
    for (int i = 0; i < 4; i++) {
        snprintf(path, sizeof(path), "/dev/dri/card%d", i);
        if (drm_open_path(d, path) == 0)
            return 0;
    }
    return -1;
}

static void fb_enter_graphics_mode(struct display_ctx *d) {
    int vt_fd = open("/dev/tty0", O_RDWR | O_CLOEXEC);
    if (vt_fd < 0)
        return;
    if (ioctl(vt_fd, KDSETMODE, KD_GRAPHICS) == 0) {
        d->vt_fd = vt_fd;
    } else {
        close(vt_fd);
    }
}

static int fb_open_dev(struct display_ctx *d) {
    int fd = open("/dev/graphics/fb0", O_RDWR | O_CLOEXEC);
    if (fd < 0) {
        ALOGE("open /dev/graphics/fb0 failed: %s", strerror(errno));
        return -1;
    }
    struct fb_var_screeninfo vinfo;
    struct fb_fix_screeninfo finfo;
    memset(&vinfo, 0, sizeof(vinfo));
    memset(&finfo, 0, sizeof(finfo));
    if (ioctl(fd, FBIOGET_VSCREENINFO, &vinfo) < 0 || ioctl(fd, FBIOGET_FSCREENINFO, &finfo) < 0) {
        klog_printf("fb: ioctl failed: %s", strerror(errno));
        close(fd);
        return -1;
    }
    if (vinfo.xres == 0 || vinfo.yres == 0 || finfo.line_length == 0 ||
        (vinfo.bits_per_pixel != 16 && vinfo.bits_per_pixel != 32)) {
        klog_printf("fb: unsupported mode %ux%u stride=%u bpp=%u",
                    vinfo.xres, vinfo.yres, finfo.line_length, vinfo.bits_per_pixel);
        close(fd);
        return -1;
    }
    uint32_t bytes_pp = vinfo.bits_per_pixel / 8u;
    if ((uint64_t)vinfo.xres * bytes_pp > finfo.line_length) {
        klog_printf("fb: line_length %u smaller than xres*bpp", finfo.line_length);
        close(fd);
        return -1;
    }
    if ((uint64_t)finfo.line_length > SIZE_MAX / vinfo.yres) {
        close(fd);
        return -1;
    }
    size_t frame_sz = (size_t)finfo.line_length * (size_t)vinfo.yres;
    if (finfo.smem_len > 0 && frame_sz > (size_t)finfo.smem_len) {
        klog_printf("fb: frame_sz %zu exceeds smem_len %u", frame_sz, finfo.smem_len);
        close(fd);
        return -1;
    }

    uint32_t buf_count = 1;
    size_t map_sz = frame_sz;
    if ((uint64_t)vinfo.yres_virtual >= (uint64_t)vinfo.yres * 2u &&
        frame_sz <= SIZE_MAX / 2u &&
        (finfo.smem_len == 0 || frame_sz * 2u <= (size_t)finfo.smem_len)) {
        buf_count = 2;
        map_sz = frame_sz * 2u;
    }

    void *ptr = mmap(NULL, map_sz, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (ptr == MAP_FAILED) {
        klog_printf("fb: mmap failed: %s", strerror(errno));
        close(fd);
        return -1;
    }

    struct fb_var_screeninfo *saved = malloc(sizeof(*saved));
    if (!saved) {
        munmap(ptr, map_sz);
        close(fd);
        return -1;
    }
    *saved = vinfo;

    d->fd = fd;
    d->is_drm = 0;
    d->width = (int)vinfo.xres;
    d->height = (int)vinfo.yres;
    d->stride = (int)finfo.line_length;
    d->bpp = (int)vinfo.bits_per_pixel;
    d->fb_buf_count = buf_count;
    d->fb_red_off = vinfo.red.offset;
    d->fb_green_off = vinfo.green.offset;
    d->fb_blue_off = vinfo.blue.offset;
    d->fb_red_len = vinfo.red.length;
    d->fb_green_len = vinfo.green.length;
    d->fb_blue_len = vinfo.blue.length;
    d->fb_vinfo = saved;
    d->front = 0;
    d->map[0] = (uint8_t *)ptr;
    d->size[0] = map_sz;
    memset(ptr, 0, map_sz);

    fb_enter_graphics_mode(d);
    ALOGI("fbdev ready: %dx%d stride=%d bpp=%d bufs=%u rgb=%u/%u/%u",
          d->width, d->height, d->stride, d->bpp, d->fb_buf_count,
          d->fb_red_off, d->fb_green_off, d->fb_blue_off);
    return 0;
}

int display_open(struct display_ctx *d) {
    memset(d, 0, sizeof(*d));
    d->fd = -1;
    d->vt_fd = -1;
    probe_backlight(d);

    if (drm_open_dev(d) == 0)
        return 0;
    return fb_open_dev(d);
}

void display_close(struct display_ctx *d) {
    if (!d)
        return;
    if (d->is_drm) {
        for (int i = 0; i < 2; i++) {
            if (d->map[i]) {
                munmap(d->map[i], (size_t)d->size[i]);
                d->map[i] = NULL;
            }
            if (d->fb_id[i]) {
                drm_ioctl_retry(d->fd, DRM_IOCTL_MODE_RMFB, &d->fb_id[i]);
                d->fb_id[i] = 0;
            }
            if (d->handle[i]) {
                struct drm_mode_destroy_dumb dreq = {.handle = d->handle[i]};
                drm_ioctl_retry(d->fd, DRM_IOCTL_MODE_DESTROY_DUMB, &dreq);
                d->handle[i] = 0;
            }
        }
        free(d->saved_mode);
        d->saved_mode = NULL;
    } else {
        if (d->map[0]) {
            munmap(d->map[0], (size_t)d->size[0]);
            d->map[0] = NULL;
        }
        free(d->fb_vinfo);
        d->fb_vinfo = NULL;
        if (d->vt_fd >= 0) {
            (void)ioctl(d->vt_fd, KDSETMODE, KD_TEXT);
            close(d->vt_fd);
            d->vt_fd = -1;
        }
    }
    if (d->fd >= 0) {
        close(d->fd);
        d->fd = -1;
    }
    d->is_drm = 0;
}

uint8_t *display_backbuffer(struct display_ctx *d) {
    if (!d)
        return NULL;
    if (d->is_drm)
        return d->map[d->front ^ 1];
    if (!d->map[0])
        return NULL;
    if (d->fb_buf_count >= 2) {
        int next = d->front ^ 1;
        return d->map[0] + (size_t)next * (size_t)d->stride * (size_t)d->height;
    }
    return d->map[0];
}

int display_present(struct display_ctx *d) {
    if (!d || d->fd < 0)
        return -1;
    if (!d->is_drm) {
        if (d->fb_buf_count >= 2 && d->fb_vinfo) {
            int next = d->front ^ 1;
            struct fb_var_screeninfo *vinfo = (struct fb_var_screeninfo *)d->fb_vinfo;
            vinfo->xoffset = 0;
            vinfo->yoffset = (uint32_t)next * (uint32_t)d->height;
            vinfo->activate = FB_ACTIVATE_NOW;
            if (ioctl(d->fd, FBIOPAN_DISPLAY, vinfo) < 0 &&
                ioctl(d->fd, FBIOPUT_VSCREENINFO, vinfo) < 0) {
                klog_printf("fb: pan failed: %s", strerror(errno));
                return -1;
            }
            d->front = next;
        }
        d->is_blanked = 0;
        return 0;
    }

    int next = d->front ^ 1;
    struct drm_mode_crtc crtc;
    memset(&crtc, 0, sizeof(crtc));
    crtc.crtc_id = d->crtc_id;
    crtc.fb_id = d->fb_id[next];
    crtc.set_connectors_ptr = (uint64_t)(uintptr_t)&d->conn_id;
    crtc.count_connectors = 1;
    crtc.mode = *(struct drm_mode_modeinfo *)d->saved_mode;
    crtc.mode_valid = 1;

    if (drm_ioctl_retry(d->fd, DRM_IOCTL_MODE_SETCRTC, &crtc) < 0) {
        klog_printf("drm: SETCRTC failed: %s", strerror(errno));
        ALOGE("SETCRTC failed: %s", strerror(errno));
        return -1;
    }
    d->front = next;
    d->is_blanked = 0;
    d->crtc_active = 1;
    return 0;
}

int display_set_backlight(struct display_ctx *d, int percent) {
    if (!d || d->bl_brightness_path[0] == '\0')
        return -1;
    if (percent < 0)
        percent = 0;
    if (percent > 100)
        percent = 100;
    int val = (d->max_brightness * percent) / 100;
    return write_int_file(d->bl_brightness_path, val);
}

int display_set_blank(struct display_ctx *d, int blank) {
    if (!d || d->fd < 0)
        return -1;
    if (d->is_drm) {
        if (!blank && !d->crtc_active)
            return 0;
        struct drm_mode_crtc crtc;
        memset(&crtc, 0, sizeof(crtc));
        crtc.crtc_id = d->crtc_id;
        if (blank) {
            crtc.mode_valid = 0;
            crtc.fb_id = 0;
            crtc.count_connectors = 0;
        } else {
            crtc.fb_id = d->fb_id[d->front];
            crtc.set_connectors_ptr = (uint64_t)(uintptr_t)&d->conn_id;
            crtc.count_connectors = 1;
            crtc.mode = *(struct drm_mode_modeinfo *)d->saved_mode;
            crtc.mode_valid = 1;
        }
        int r = drm_ioctl_retry(d->fd, DRM_IOCTL_MODE_SETCRTC, &crtc);
        if (r == 0) {
            d->is_blanked = blank;
            d->crtc_active = !blank;
        }
        return r;
    }

    int r = ioctl(d->fd, FBIOBLANK, blank ? FB_BLANK_POWERDOWN : FB_BLANK_UNBLANK);
    if (r == 0)
        d->is_blanked = blank;
    return r;
}
