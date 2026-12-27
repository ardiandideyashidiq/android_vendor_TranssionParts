#include "display.h"

#include <drm/drm.h>
#include <drm/drm_mode.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <log/log.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#define BL_BRIGHTNESS_PATH "/sys/class/leds/lcd-backlight/brightness"
#define BL_MAX_PATH "/sys/class/leds/lcd-backlight/max_brightness"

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

static int drm_ioctl_retry(int fd, unsigned long req, void *arg) {
    int r;
    do {
        r = ioctl(fd, req, arg);
    } while (r == -1 && (errno == EINTR || errno == EAGAIN));
    return r;
}

static int drm_create_dumb(struct display_ctx *d, int idx) {
    struct drm_mode_create_dumb creq;
    memset(&creq, 0, sizeof(creq));
    creq.width = (uint32_t)d->width;
    creq.height = (uint32_t)d->height;
    creq.bpp = 32;
    if (drm_ioctl_retry(d->fd, DRM_IOCTL_MODE_CREATE_DUMB, &creq) < 0)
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

    void *ptr = mmap(NULL, creq.size, PROT_READ | PROT_WRITE, MAP_SHARED, d->fd, (off_t)mreq.offset);
    if (ptr == MAP_FAILED)
        return -1;
    d->map[idx] = (uint8_t *)ptr;
    memset(d->map[idx], 0, creq.size);
    return 0;
}

static int drm_open_dev(struct display_ctx *d) {
    int fd = open("/dev/dri/card0", O_RDWR | O_CLOEXEC);
    if (fd < 0) {
        ALOGE("open /dev/dri/card0 failed: %s", strerror(errno));
        return -1;
    }

    (void)drm_ioctl_retry(fd, DRM_IOCTL_SET_MASTER, NULL);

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

    uint32_t *conns = calloc(res.count_connectors, sizeof(uint32_t));
    uint32_t *crtcs = calloc(res.count_crtcs, sizeof(uint32_t));
    uint32_t *encs = res.count_encoders ? calloc(res.count_encoders, sizeof(uint32_t)) : NULL;
    uint32_t *fbs = res.count_fbs ? calloc(res.count_fbs, sizeof(uint32_t)) : NULL;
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
    for (uint32_t i = 0; i < res.count_connectors && !found; i++) {
        struct drm_mode_get_connector conn;
        memset(&conn, 0, sizeof(conn));
        conn.connector_id = conns[i];
        if (drm_ioctl_retry(fd, DRM_IOCTL_MODE_GETCONNECTOR, &conn) < 0)
            continue;
        if (conn.count_modes == 0)
            continue;

        struct drm_mode_modeinfo *modes = calloc(conn.count_modes, sizeof(*modes));
        uint32_t *c_encs = conn.count_encoders ? calloc(conn.count_encoders, sizeof(uint32_t)) : NULL;
        conn.modes_ptr = (uint64_t)(uintptr_t)modes;
        conn.encoders_ptr = (uint64_t)(uintptr_t)c_encs;
        conn.count_props = 0;
        if (modes && drm_ioctl_retry(fd, DRM_IOCTL_MODE_GETCONNECTOR, &conn) == 0 && conn.connection == 1) {
            chosen_conn = conn.connector_id;
            *mode = modes[0];
            for (uint32_t m = 0; m < conn.count_modes; m++) {
                if (modes[m].type & DRM_MODE_TYPE_PREFERRED) {
                    *mode = modes[m];
                    break;
                }
            }
            if (conn.encoder_id != 0) {
                struct drm_mode_get_encoder enc;
                memset(&enc, 0, sizeof(enc));
                enc.encoder_id = conn.encoder_id;
                if (drm_ioctl_retry(fd, DRM_IOCTL_MODE_GETENCODER, &enc) == 0 && enc.crtc_id != 0)
                    chosen_crtc = enc.crtc_id;
            }
            found = 1;
        }
        free(modes);
        free(c_encs);
    }

    free(conns);
    free(crtcs);
    free(encs);
    free(fbs);

    if (!found) {
        ALOGE("no connected DRM connector found");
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
    d->saved_mode = mode;

    if (drm_create_dumb(d, 0) < 0 || drm_create_dumb(d, 1) < 0) {
        ALOGE("drm_create_dumb failed: %s", strerror(errno));
        display_close(d);
        return -1;
    }

    ALOGI("DRM ready: %dx%d stride=%d conn=%u crtc=%u",
          d->width, d->height, d->stride, d->conn_id, d->crtc_id);
    return 0;
}

static int fb_open_dev(struct display_ctx *d) {
    int fd = open("/dev/graphics/fb0", O_RDWR | O_CLOEXEC);
    if (fd < 0) {
        ALOGE("open /dev/graphics/fb0 failed: %s", strerror(errno));
        return -1;
    }
    struct fb_var_screeninfo vinfo;
    struct fb_fix_screeninfo finfo;
    if (ioctl(fd, FBIOGET_VSCREENINFO, &vinfo) < 0 || ioctl(fd, FBIOGET_FSCREENINFO, &finfo) < 0) {
        close(fd);
        return -1;
    }
    size_t sz = (size_t)finfo.line_length * vinfo.yres;
    void *ptr = mmap(NULL, sz, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (ptr == MAP_FAILED) {
        close(fd);
        return -1;
    }
    d->fd = fd;
    d->is_drm = 0;
    d->width = (int)vinfo.xres;
    d->height = (int)vinfo.yres;
    d->stride = (int)finfo.line_length;
    d->bpp = (int)vinfo.bits_per_pixel;
    d->map[0] = (uint8_t *)ptr;
    d->size[0] = sz;
    memset(ptr, 0, sz);
    ALOGI("fbdev ready: %dx%d stride=%d bpp=%d", d->width, d->height, d->stride, d->bpp);
    return 0;
}

int display_open(struct display_ctx *d) {
    memset(d, 0, sizeof(*d));
    d->fd = -1;
    d->max_brightness = read_int_file(BL_MAX_PATH, 255);
    if (d->max_brightness <= 0)
        d->max_brightness = 255;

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
    } else if (d->map[0]) {
        munmap(d->map[0], (size_t)d->size[0]);
        d->map[0] = NULL;
    }
    if (d->fd >= 0) {
        close(d->fd);
        d->fd = -1;
    }
}

uint8_t *display_backbuffer(struct display_ctx *d) {
    if (!d)
        return NULL;
    if (d->is_drm)
        return d->map[d->front ^ 1];
    return d->map[0];
}

int display_present(struct display_ctx *d) {
    if (!d || d->fd < 0)
        return -1;
    if (!d->is_drm)
        return 0;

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
        ALOGE("SETCRTC failed: %s", strerror(errno));
        return -1;
    }
    d->front = next;
    d->is_blanked = 0;
    return 0;
}

int display_set_backlight(struct display_ctx *d, int percent) {
    if (!d)
        return -1;
    if (percent < 0)
        percent = 0;
    if (percent > 100)
        percent = 100;
    int val = (d->max_brightness * percent) / 100;
    return write_int_file(BL_BRIGHTNESS_PATH, val);
}

int display_set_blank(struct display_ctx *d, int blank) {
    if (!d || d->fd < 0)
        return -1;
    if (d->is_drm) {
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
        if (r == 0)
            d->is_blanked = blank;
        return r;
    }

    int r = ioctl(d->fd, FBIOBLANK, blank ? FB_BLANK_POWERDOWN : FB_BLANK_UNBLANK);
    if (r == 0)
        d->is_blanked = blank;
    return r;
}
