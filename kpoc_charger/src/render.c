#include "render.h"
#include "klog.h"

#include <stdio.h>
#include <string.h>

#define REF_W 1080
#define REF_H 2400

#define SLOT_FULL 1
#define SLOT_OUTLINE 2
#define SLOT_OV 3
#define SLOT_DIGIT_WHITE_BASE 4
#define SLOT_PERCENT_WHITE 14
#define SLOT_WAVE_BASE 15
#define SLOT_WAVE_COUNT 10
#define SLOT_LOW_BASE 25
#define SLOT_LOW_COUNT 10
#define SLOT_FILL_LINE 36
#define SLOT_LOW_PLUG_BASE 39
#define SLOT_FAST_FULL 42
#define SLOT_FAST_BASE 43
#define SLOT_FAST_COUNT 6
#define SLOT_DIGIT_GREEN_BASE 49
#define SLOT_PERCENT_GREEN 59

#define DIGIT_W 42
#define DIGIT_H 60
#define PERCENT_W 48
#define PERCENT_H 60
#define TEXT_TOP_Y 873
#define TEXT_CENTER_X 540

#define BAR_LEFT_X 427
#define BAR_W 224
#define BAR_WAVE_H 12
#define BAR_TOP_Y 1020
#define BAR_BOTTOM_Y 1396

static void write_pixel(const struct display_ctx *d, uint8_t *row, int x,
                        uint8_t b, uint8_t g, uint8_t r) {
    if (d->bpp == 32) {
        size_t off = (size_t)x * 4u;
        if (off + 4u > (size_t)d->stride)
            return;
        uint8_t *dp = row + off;
        if (!d->is_drm && d->fb_red_off == 0) {
            dp[0] = r;
            dp[1] = g;
            dp[2] = b;
            dp[3] = 0xFF;
        } else {
            dp[0] = b;
            dp[1] = g;
            dp[2] = r;
            dp[3] = 0xFF;
        }
    } else if (d->bpp == 16) {
        size_t off = (size_t)x * 2u;
        if (off + 2u > (size_t)d->stride)
            return;
        uint16_t px;
        if (!d->is_drm && d->fb_red_off == 0) {
            px = (uint16_t)(((uint16_t)(b >> 3) << 11) |
                            ((uint16_t)(g >> 2) << 5) |
                            (uint16_t)(r >> 3));
        } else {
            px = (uint16_t)(((uint16_t)(r >> 3) << 11) |
                            ((uint16_t)(g >> 2) << 5) |
                            (uint16_t)(b >> 3));
        }
        row[off] = (uint8_t)(px & 0xFFu);
        row[off + 1] = (uint8_t)((px >> 8) & 0xFFu);
    }
}

static void blit_src(struct display_ctx *d, const uint8_t *src,
                     int sw, int sh, int src_bpp, int dx, int dy, int skip_black) {
    uint8_t *dst = display_backbuffer(d);
    if (!dst || !src || sw <= 0 || sh <= 0 || (src_bpp != 2 && src_bpp != 4))
        return;

    size_t sbpp = (size_t)src_bpp;
    for (int y = 0; y < sh; y++) {
        int ty = dy + y;
        if (ty < 0 || ty >= d->height)
            continue;
        uint8_t *drow = dst + (size_t)ty * (size_t)d->stride;
        const uint8_t *srow = src + (size_t)y * (size_t)sw * sbpp;
        for (int x = 0; x < sw; x++) {
            int tx = dx + x;
            if (tx < 0 || tx >= d->width)
                continue;
            const uint8_t *sp = srow + (size_t)x * sbpp;
            uint8_t b, g, r;
            if (src_bpp == 4) {
                b = sp[0];
                g = sp[1];
                r = sp[2];
            } else {
                uint16_t px = (uint16_t)((uint16_t)sp[0] | ((uint16_t)sp[1] << 8));
                uint8_t r5 = (uint8_t)((px >> 11) & 0x1Fu);
                uint8_t g6 = (uint8_t)((px >> 5) & 0x3Fu);
                uint8_t b5 = (uint8_t)(px & 0x1Fu);
                r = (uint8_t)((r5 << 3) | (r5 >> 2));
                g = (uint8_t)((g6 << 2) | (g6 >> 4));
                b = (uint8_t)((b5 << 3) | (b5 >> 2));
            }
            if (skip_black && b == 0 && g == 0 && r == 0)
                continue;
            write_pixel(d, drow, tx, b, g, r);
        }
    }
}

static int detect_full_frame(size_t sz, int *out_w, int *out_h, int *out_bpp) {
    static const struct {
        int w;
        int h;
    } dims[] = {
        {1080, 2400},
        {1080, 2408},
        {1080, 2460},
        {720, 1600},
    };
    static const int bpps[] = {4, 2};

    for (size_t i = 0; i < sizeof(dims) / sizeof(dims[0]); i++) {
        for (size_t j = 0; j < sizeof(bpps) / sizeof(bpps[0]); j++) {
            size_t expect = (size_t)dims[i].w * (size_t)dims[i].h * (size_t)bpps[j];
            if (sz == expect) {
                *out_w = dims[i].w;
                *out_h = dims[i].h;
                *out_bpp = bpps[j];
                return 1;
            }
        }
    }
    return 0;
}

static int draw_full_frame(struct display_ctx *d, struct logo_ctx *l,
                           uint32_t slot, int *out_w, int *out_h) {
    size_t sz = 0;
    const uint8_t *raw = logo_get(l, slot, &sz);
    if (!raw)
        return 0;

    int fw = 0, fh = 0, fbpp = 0;
    if (!detect_full_frame(sz, &fw, &fh, &fbpp))
        return 0;

    int ox = (d->width - fw) / 2;
    int oy = (d->height - fh) / 2;
    blit_src(d, raw, fw, fh, fbpp, ox, oy, 0);
    if (out_w)
        *out_w = fw;
    if (out_h)
        *out_h = fh;
    return 1;
}

static void draw_percent_text(struct display_ctx *d, struct logo_ctx *l,
                              int capacity, int green, int ref_w, int ref_h) {
    char text[8];
    int len = snprintf(text, sizeof(text), "%d", capacity);
    if (len <= 0)
        return;

    int total_w = len * DIGIT_W + PERCENT_W;
    int ox = (d->width - ref_w) / 2 + TEXT_CENTER_X - total_w / 2;
    int oy = (d->height - ref_h) / 2 + TEXT_TOP_Y;
    uint32_t dbase = green ? SLOT_DIGIT_GREEN_BASE : SLOT_DIGIT_WHITE_BASE;
    uint32_t pslot = green ? SLOT_PERCENT_GREEN : SLOT_PERCENT_WHITE;

    for (int i = 0; i < len; i++) {
        if (text[i] < '0' || text[i] > '9')
            continue;
        size_t sz = 0;
        const uint8_t *raw = logo_get(l, dbase + (uint32_t)(text[i] - '0'), &sz);
        if (!raw)
            continue;
        if (sz == (size_t)DIGIT_W * DIGIT_H * 4u)
            blit_src(d, raw, DIGIT_W, DIGIT_H, 4, ox + i * DIGIT_W, oy, 0);
        else if (sz == (size_t)DIGIT_W * DIGIT_H * 2u)
            blit_src(d, raw, DIGIT_W, DIGIT_H, 2, ox + i * DIGIT_W, oy, 0);
    }

    size_t psz = 0;
    const uint8_t *praw = logo_get(l, pslot, &psz);
    if (!praw)
        return;
    if (psz == (size_t)PERCENT_W * PERCENT_H * 4u)
        blit_src(d, praw, PERCENT_W, PERCENT_H, 4, ox + len * DIGIT_W, oy, 0);
    else if (psz == (size_t)PERCENT_W * PERCENT_H * 2u)
        blit_src(d, praw, PERCENT_W, PERCENT_H, 2, ox + len * DIGIT_W, oy, 0);
}

static void draw_fallback_bar(struct display_ctx *d, int capacity, int low) {
    uint8_t *dst = display_backbuffer(d);
    if (!dst)
        return;
    if (capacity < 0)
        capacity = 0;
    if (capacity > 100)
        capacity = 100;

    int bw = 240;
    int bh = 420;
    int x0 = (d->width - bw) / 2;
    int y0 = (d->height - bh) / 2;
    int fill_h = (bh - 16) * capacity / 100;
    uint8_t b = 0x20, g = low ? 0x20 : 0xB6, r = low ? 0xE0 : 0x25;

    for (int y = y0; y < y0 + bh; y++) {
        if (y < 0 || y >= d->height)
            continue;
        uint8_t *row = dst + (size_t)y * (size_t)d->stride;
        for (int x = x0; x < x0 + bw; x++) {
            if (x < 0 || x >= d->width)
                continue;
            int border = (x < x0 + 6 || x >= x0 + bw - 6 || y < y0 + 6 || y >= y0 + bh - 6);
            int inside_fill = (fill_h > 0 && !border &&
                               y >= (y0 + bh - 8 - fill_h) && y < y0 + bh - 8 &&
                               x >= x0 + 8 && x < x0 + bw - 8);
            if (border)
                write_pixel(d, row, x, 0xCC, 0xCC, 0xCC);
            else if (inside_fill)
                write_pixel(d, row, x, b, g, r);
        }
    }
}

static void log_render_mode(const char *mode, uint32_t slot, int cap) {
    static const char *last_mode = NULL;
    static int last_cap = -1;
    if (last_mode != mode || last_cap != cap) {
        last_mode = mode;
        last_cap = cap;
        klog_printf("render: mode=%s slot=%u cap=%d", mode, slot, cap);
    }
}

void render_frame(struct display_ctx *d, struct logo_ctx *l,
                  const struct power_state *st, uint32_t anim_step) {
    uint8_t *dst = display_backbuffer(d);
    if (!dst || d->stride <= 0 || d->height <= 0)
        return;
    memset(dst, 0, (size_t)d->stride * (size_t)d->height);

    if (!l || l->count < 60) {
        log_render_mode("fallback_nologo", 0, st->capacity);
        draw_fallback_bar(d, st->capacity, st->low_battery);
        return;
    }

    int fw = REF_W;
    int fh = REF_H;

    if (st->overvoltage) {
        if (!draw_full_frame(d, l, SLOT_OV, &fw, &fh)) {
            log_render_mode("fallback_ov", SLOT_OV, st->capacity);
            draw_fallback_bar(d, st->capacity, st->low_battery);
        } else {
            log_render_mode("ov", SLOT_OV, st->capacity);
        }
        return;
    }

    if (st->full) {
        uint32_t slot = st->fast_charging ? SLOT_FAST_FULL : SLOT_FULL;
        if (!draw_full_frame(d, l, slot, &fw, &fh)) {
            log_render_mode("fallback_full", slot, st->capacity);
            draw_fallback_bar(d, st->capacity, st->low_battery);
        } else {
            log_render_mode(st->fast_charging ? "fast_full" : "full", slot, st->capacity);
        }
        return;
    }

    if (st->low_battery) {
        uint32_t slot = st->online
            ? (uint32_t)(SLOT_LOW_PLUG_BASE + (anim_step % 2u))
            : (uint32_t)(SLOT_LOW_BASE + (anim_step % SLOT_LOW_COUNT));
        if (!draw_full_frame(d, l, slot, &fw, &fh)) {
            log_render_mode("fallback_low", slot, st->capacity);
            draw_fallback_bar(d, st->capacity, 1);
        } else {
            log_render_mode(st->online ? "low_plug" : "low", slot, st->capacity);
        }
        return;
    }

    if (st->fast_charging) {
        uint32_t idx = (uint32_t)(SLOT_FAST_BASE + (anim_step % SLOT_FAST_COUNT));
        if (!draw_full_frame(d, l, idx, &fw, &fh)) {
            log_render_mode("fallback_fast", idx, st->capacity);
            draw_fallback_bar(d, st->capacity, st->low_battery);
            return;
        }
        log_render_mode("fast", idx, st->capacity);
        draw_percent_text(d, l, st->capacity, 1, fw, fh);
        return;
    }

    if (!draw_full_frame(d, l, SLOT_OUTLINE, &fw, &fh)) {
        log_render_mode("fallback_normal", SLOT_OUTLINE, st->capacity);
        draw_fallback_bar(d, st->capacity, st->low_battery);
        return;
    }
    log_render_mode("normal", SLOT_OUTLINE, st->capacity);

    int ox = (d->width - fw) / 2;
    int oy = (d->height - fh) / 2;
    int max_h = BAR_BOTTOM_Y - BAR_TOP_Y;
    int fill_h = 0;
    if (st->capacity > 0) {
        fill_h = (max_h * st->capacity) / 100;
        if (fill_h < 12)
            fill_h = 12;
    }

    if (fill_h > 0) {
        int y_top = oy + BAR_BOTTOM_Y - fill_h;

        size_t lsz = 0;
        const uint8_t *line = logo_get(l, SLOT_FILL_LINE, &lsz);
        if (line && lsz == (size_t)BAR_W * 4u) {
            for (int y = y_top; y < oy + BAR_BOTTOM_Y; y++)
                blit_src(d, line, BAR_W, 1, 4, ox + BAR_LEFT_X, y, 0);
        } else if (line && lsz == (size_t)BAR_W * 2u) {
            for (int y = y_top; y < oy + BAR_BOTTOM_Y; y++)
                blit_src(d, line, BAR_W, 1, 2, ox + BAR_LEFT_X, y, 0);
        }

        size_t wsz = 0;
        uint32_t wslot = (uint32_t)(SLOT_WAVE_BASE + (anim_step % SLOT_WAVE_COUNT));
        const uint8_t *wave = logo_get(l, wslot, &wsz);
        if (wave && wsz == (size_t)BAR_W * BAR_WAVE_H * 4u)
            blit_src(d, wave, BAR_W, BAR_WAVE_H, 4, ox + BAR_LEFT_X, y_top - BAR_WAVE_H, 1);
        else if (wave && wsz == (size_t)BAR_W * BAR_WAVE_H * 2u)
            blit_src(d, wave, BAR_W, BAR_WAVE_H, 2, ox + BAR_LEFT_X, y_top - BAR_WAVE_H, 1);
    }

    draw_percent_text(d, l, st->capacity, 0, fw, fh);
}
