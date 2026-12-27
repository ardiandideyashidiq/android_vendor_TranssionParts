#pragma once

#include <stdint.h>

struct display_ctx {
    int width;
    int height;
    int stride;
    int bpp;
    int max_brightness;
    int is_drm;
    int is_blanked;
    int crtc_active;

    char bl_brightness_path[128];
    char bl_max_path[128];

    int fd;
    int vt_fd;
    uint32_t conn_id;
    uint32_t crtc_id;
    uint32_t mode_w;
    uint32_t mode_h;
    uint32_t fb_id[2];
    uint32_t handle[2];
    uint64_t size[2];
    uint8_t *map[2];
    int front;
    void *saved_mode;

    uint32_t fb_buf_count;
    uint32_t fb_red_off;
    uint32_t fb_green_off;
    uint32_t fb_blue_off;
    uint32_t fb_red_len;
    uint32_t fb_green_len;
    uint32_t fb_blue_len;
    void *fb_vinfo;
};

int display_open(struct display_ctx *d);
void display_close(struct display_ctx *d);
uint8_t *display_backbuffer(struct display_ctx *d);
int display_present(struct display_ctx *d);
int display_set_backlight(struct display_ctx *d, int percent);
int display_set_blank(struct display_ctx *d, int blank);
