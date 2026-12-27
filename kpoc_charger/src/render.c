#include "render.h"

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

static void blit_bgra(struct display_ctx *d, const uint8_t *src,
                      int sw, int sh, int dx, int dy, int skip_black) {
    uint8_t *dst = display_backbuffer(d);
    if (!dst || !src)
        return;

    for (int y = 0; y < sh; y++) {
        int ty = dy + y;
        if (ty < 0 || ty >= d->height)
            continue;
        uint8_t *drow = dst + (size_t)ty * (size_t)d->stride;
        const uint8_t *srow = src + (size_t)y * (size_t)sw * 4u;
        for (int x = 0; x < sw; x++) {
            int tx = dx + x;
            if (tx < 0 || tx >= d->width)
                continue;
            const uint8_t *sp = srow + (size_t)x * 4u;
            if (skip_black && sp[0] == 0 && sp[1] == 0 && sp[2] == 0)
                continue;
            uint8_t *dp = drow + (size_t)tx * 4u;
            dp[0] = sp[0];
            dp[1] = sp[1];
            dp[2] = sp[2];
            dp[3] = 0xFF;
        }
    }
}

static void draw_full_frame(struct display_ctx *d, struct logo_ctx *l, uint32_t slot) {
    size_t sz = 0;
    const uint8_t *raw = logo_get(l, slot, &sz);
    if (!raw || sz != (size_t)REF_W * REF_H * 4u)
        return;
    int ox = (d->width - REF_W) / 2;
    int oy = (d->height - REF_H) / 2;
    blit_bgra(d, raw, REF_W, REF_H, ox, oy, 0);
}

static void draw_percent_text(struct display_ctx *d, struct logo_ctx *l,
                              int capacity, int green) {
    char text[8];
    int len = snprintf(text, sizeof(text), "%d", capacity);
    if (len <= 0)
        return;

    int total_w = len * DIGIT_W + PERCENT_W;
    int ox = (d->width - REF_W) / 2 + TEXT_CENTER_X - total_w / 2;
    int oy = (d->height - REF_H) / 2 + TEXT_TOP_Y;
    uint32_t dbase = green ? SLOT_DIGIT_GREEN_BASE : SLOT_DIGIT_WHITE_BASE;
    uint32_t pslot = green ? SLOT_PERCENT_GREEN : SLOT_PERCENT_WHITE;

    for (int i = 0; i < len; i++) {
        if (text[i] < '0' || text[i] > '9')
            continue;
        size_t sz = 0;
        const uint8_t *raw = logo_get(l, dbase + (uint32_t)(text[i] - '0'), &sz);
        if (raw && sz == (size_t)DIGIT_W * DIGIT_H * 4u)
            blit_bgra(d, raw, DIGIT_W, DIGIT_H, ox + i * DIGIT_W, oy, 0);
    }

    size_t psz = 0;
    const uint8_t *praw = logo_get(l, pslot, &psz);
    if (praw && psz == (size_t)PERCENT_W * PERCENT_H * 4u)
        blit_bgra(d, praw, PERCENT_W, PERCENT_H, ox + len * DIGIT_W, oy, 0);
}

static void draw_fallback_bar(struct display_ctx *d, int capacity, int low) {
    uint8_t *dst = display_backbuffer(d);
    if (!dst)
        return;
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
            int inside_fill = (!border && y >= (y0 + bh - 8 - fill_h) && y < y0 + bh - 8 &&
                               x >= x0 + 8 && x < x0 + bw - 8);
            uint8_t *px = row + (size_t)x * 4u;
            if (border) {
                px[0] = 0xCC; px[1] = 0xCC; px[2] = 0xCC; px[3] = 0xFF;
            } else if (inside_fill) {
                px[0] = b; px[1] = g; px[2] = r; px[3] = 0xFF;
            }
        }
    }
}

void render_frame(struct display_ctx *d, struct logo_ctx *l,
                  const struct power_state *st, int anim_step) {
    uint8_t *dst = display_backbuffer(d);
    if (!dst)
        return;
    memset(dst, 0, (size_t)d->stride * (size_t)d->height);

    if (!l || l->count < 60) {
        draw_fallback_bar(d, st->capacity, st->low_battery);
        return;
    }

    if (st->overvoltage) {
        draw_full_frame(d, l, SLOT_OV);
        return;
    }

    if (st->full) {
        draw_full_frame(d, l, st->fast_charging ? SLOT_FAST_FULL : SLOT_FULL);
        return;
    }

    if (st->low_battery) {
        uint32_t slot = st->online
            ? (uint32_t)(SLOT_LOW_PLUG_BASE + (anim_step % 2))
            : (uint32_t)(SLOT_LOW_BASE + (anim_step % SLOT_LOW_COUNT));
        draw_full_frame(d, l, slot);
        return;
    }

    if (st->fast_charging) {
        uint32_t idx = (uint32_t)(SLOT_FAST_BASE + (anim_step % SLOT_FAST_COUNT));
        draw_full_frame(d, l, idx);
        draw_percent_text(d, l, st->capacity, 1);
        return;
    }

    draw_full_frame(d, l, SLOT_OUTLINE);

    int ox = (d->width - REF_W) / 2;
    int oy = (d->height - REF_H) / 2;
    int max_h = BAR_BOTTOM_Y - BAR_TOP_Y;
    int fill_h = (max_h * st->capacity) / 100;
    if (fill_h < 12)
        fill_h = 12;
    int y_top = oy + BAR_BOTTOM_Y - fill_h;

    size_t lsz = 0;
    const uint8_t *line = logo_get(l, SLOT_FILL_LINE, &lsz);
    if (line && lsz == (size_t)BAR_W * 4u) {
        for (int y = y_top; y < oy + BAR_BOTTOM_Y; y++)
            blit_bgra(d, line, BAR_W, 1, ox + BAR_LEFT_X, y, 0);
    }

    size_t wsz = 0;
    uint32_t wslot = (uint32_t)(SLOT_WAVE_BASE + (anim_step % SLOT_WAVE_COUNT));
    const uint8_t *wave = logo_get(l, wslot, &wsz);
    if (wave && wsz == (size_t)BAR_W * BAR_WAVE_H * 4u)
        blit_bgra(d, wave, BAR_W, BAR_WAVE_H, ox + BAR_LEFT_X, y_top - BAR_WAVE_H, 1);

    draw_percent_text(d, l, st->capacity, 0);
}
