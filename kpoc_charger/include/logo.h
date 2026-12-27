#pragma once

#include <stddef.h>
#include <stdint.h>

#define MTK_LOGO_MAGIC 0x58881688u
#define MTK_LOGO_HEADER_SIZE 512u
#define MTK_LOGO_MAX_SLOTS 128u

struct logo_slot {
    uint64_t offset;
    uint32_t zsize;
    uint8_t *raw;
    size_t raw_size;
};

struct logo_ctx {
    int fd;
    uint32_t count;
    uint32_t total_len;
    struct logo_slot slots[MTK_LOGO_MAX_SLOTS];
};

int logo_open(struct logo_ctx *l, const char *path);
void logo_close(struct logo_ctx *l);
const uint8_t *logo_get(struct logo_ctx *l, uint32_t index, size_t *out_size);
