#include "logo.h"

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <zlib.h>

#define LOGO_LOG_TAG "kpoc_logo"
#include <log/log.h>

#define MAX_INFLATE_SIZE (32u * 1024u * 1024u)

static ssize_t pread_full(int fd, void *buf, size_t len, off_t off) {
    uint8_t *p = (uint8_t *)buf;
    size_t done = 0;
    while (done < len) {
        ssize_t n = pread(fd, p + done, len - done, off + (off_t)done);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            return -1;
        }
        if (n == 0)
            break;
        done += (size_t)n;
    }
    return (ssize_t)done;
}

int logo_open(struct logo_ctx *l, const char *path) {
    memset(l, 0, sizeof(*l));
    l->fd = -1;

    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        ALOGE("open %s failed: %s", path, strerror(errno));
        return -1;
    }

    uint32_t hdr[2];
    if (pread_full(fd, hdr, sizeof(hdr), 0) != (ssize_t)sizeof(hdr)) {
        ALOGE("read header failed");
        close(fd);
        return -1;
    }
    if (hdr[0] != MTK_LOGO_MAGIC) {
        ALOGE("bad logo magic: 0x%08x", hdr[0]);
        close(fd);
        return -1;
    }

    uint32_t meta[2];
    if (pread_full(fd, meta, sizeof(meta), MTK_LOGO_HEADER_SIZE) != (ssize_t)sizeof(meta)) {
        ALOGE("read table meta failed");
        close(fd);
        return -1;
    }

    uint32_t count = meta[0];
    uint32_t total_len = meta[1];
    uint64_t table_end = 8u + (uint64_t)count * 4u;
    if (count == 0 || count > MTK_LOGO_MAX_SLOTS || (uint64_t)total_len <= table_end) {
        ALOGE("invalid logo table: count=%u total_len=%u", count, total_len);
        close(fd);
        return -1;
    }

    uint32_t offsets[MTK_LOGO_MAX_SLOTS];
    size_t off_bytes = (size_t)count * sizeof(uint32_t);
    if (pread_full(fd, offsets, off_bytes, MTK_LOGO_HEADER_SIZE + 8) != (ssize_t)off_bytes) {
        ALOGE("read offsets failed");
        close(fd);
        return -1;
    }

    l->fd = fd;
    l->count = count;
    l->total_len = total_len;
    for (uint32_t i = 0; i < count; i++) {
        uint64_t start = offsets[i];
        uint64_t end = (i + 1 < count) ? (uint64_t)offsets[i + 1] : (uint64_t)total_len;
        if (start < table_end || end < start || end > (uint64_t)total_len) {
            ALOGE("corrupt slot %u: start=%llu end=%llu total=%u",
                  i, (unsigned long long)start, (unsigned long long)end, total_len);
            logo_close(l);
            return -1;
        }
        l->slots[i].offset = (uint64_t)MTK_LOGO_HEADER_SIZE + start;
        l->slots[i].zsize = (uint32_t)(end - start);
    }

    ALOGI("opened %s: %u slots, total_len=%u", path, count, total_len);
    return 0;
}

void logo_close(struct logo_ctx *l) {
    if (!l)
        return;
    for (uint32_t i = 0; i < l->count; i++) {
        free(l->slots[i].raw);
        l->slots[i].raw = NULL;
        l->slots[i].raw_size = 0;
    }
    if (l->fd >= 0) {
        close(l->fd);
        l->fd = -1;
    }
    l->count = 0;
}

const uint8_t *logo_get(struct logo_ctx *l, uint32_t index, size_t *out_size) {
    if (!l || l->fd < 0 || index >= l->count)
        return NULL;

    struct logo_slot *s = &l->slots[index];
    if (s->raw) {
        if (out_size)
            *out_size = s->raw_size;
        return s->raw;
    }

    if (s->zsize == 0)
        return NULL;

    uint8_t *zbuf = malloc(s->zsize);
    if (!zbuf)
        return NULL;

    if (pread_full(l->fd, zbuf, s->zsize, (off_t)s->offset) != (ssize_t)s->zsize) {
        ALOGE("read slot %u failed", index);
        free(zbuf);
        return NULL;
    }

    size_t cap = (s->zsize > 4096u) ? (1080u * 2400u * 4u) : 16384u;
    if (cap > MAX_INFLATE_SIZE)
        cap = MAX_INFLATE_SIZE;

    uint8_t *out = NULL;
    int zret = Z_BUF_ERROR;
    uLongf dest_len = 0;

    while (cap <= MAX_INFLATE_SIZE) {
        uint8_t *tmp = realloc(out, cap);
        if (!tmp) {
            free(out);
            free(zbuf);
            return NULL;
        }
        out = tmp;
        dest_len = (uLongf)cap;
        zret = uncompress(out, &dest_len, zbuf, s->zsize);
        if (zret == Z_OK)
            break;
        if (zret != Z_BUF_ERROR)
            break;
        if (cap == MAX_INFLATE_SIZE)
            break;
        if (cap > MAX_INFLATE_SIZE / 2u)
            cap = MAX_INFLATE_SIZE;
        else
            cap *= 2u;
    }

    free(zbuf);
    if (zret != Z_OK || dest_len == 0) {
        ALOGE("inflate slot %u failed: %d (dest_len=%lu)", index, zret, (unsigned long)dest_len);
        free(out);
        return NULL;
    }

    uint8_t *shrink = realloc(out, (size_t)dest_len);
    s->raw = shrink ? shrink : out;
    s->raw_size = (size_t)dest_len;
    if (out_size)
        *out_size = s->raw_size;
    return s->raw;
}
