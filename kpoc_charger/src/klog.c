#include "klog.h"

#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define KPOC_LOG_PATH "/metadata/kpoc.log"
#define KPOC_LOG_MAX_BYTES (256u * 1024u)

static int g_log_fd = -1;
static int g_is_kmsg = 0;
static size_t g_log_bytes = 0;

static void klog_maybe_truncate(void) {
    if (g_is_kmsg || g_log_fd < 0)
        return;
    if (g_log_bytes < KPOC_LOG_MAX_BYTES)
        return;
    if (ftruncate(g_log_fd, 0) == 0) {
        (void)lseek(g_log_fd, 0, SEEK_SET);
        g_log_bytes = 0;
    }
}

void klog_open(void) {
    if (g_log_fd >= 0)
        return;
    g_log_fd = open(KPOC_LOG_PATH, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0640);
    if (g_log_fd >= 0) {
        g_is_kmsg = 0;
        struct stat st;
        if (fstat(g_log_fd, &st) == 0 && st.st_size > 0)
            g_log_bytes = (size_t)st.st_size;
        else
            g_log_bytes = 0;
        klog_maybe_truncate();
        return;
    }
    g_log_fd = open("/dev/kmsg", O_WRONLY | O_CLOEXEC);
    if (g_log_fd >= 0) {
        g_is_kmsg = 1;
        g_log_bytes = 0;
    }
}

void klog_close(void) {
    if (g_log_fd >= 0) {
        close(g_log_fd);
        g_log_fd = -1;
    }
    g_is_kmsg = 0;
    g_log_bytes = 0;
}

void klog_printf(const char *fmt, ...) {
    if (g_log_fd < 0)
        klog_open();
    if (g_log_fd < 0)
        return;

    struct timespec ts;
    clock_gettime(CLOCK_BOOTTIME, &ts);

    char buf[512];
    int prefix;
    if (g_is_kmsg) {
        prefix = snprintf(buf, sizeof(buf), "<6>kpoc_charger: ");
    } else {
        prefix = snprintf(buf, sizeof(buf), "[%5ld.%03ld] ",
                          (long)ts.tv_sec, ts.tv_nsec / 1000000L);
    }
    if (prefix < 0 || (size_t)prefix >= sizeof(buf) - 2)
        return;

    va_list ap;
    va_start(ap, fmt);
    int body = vsnprintf(buf + prefix, sizeof(buf) - (size_t)prefix - 2, fmt, ap);
    va_end(ap);
    if (body < 0)
        return;

    int total = prefix + body;
    if ((size_t)total >= sizeof(buf) - 1)
        total = (int)sizeof(buf) - 2;
    buf[total++] = '\n';

    if (!g_is_kmsg)
        klog_maybe_truncate();

    ssize_t written = write(g_log_fd, buf, (size_t)total);
    if (!g_is_kmsg) {
        if (written > 0)
            g_log_bytes += (size_t)written;
        (void)fsync(g_log_fd);
    }
}
