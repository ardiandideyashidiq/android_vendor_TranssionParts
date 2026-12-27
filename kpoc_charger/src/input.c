#include "input.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <log/log.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#define BITS_PER_LONG (sizeof(unsigned long) * 8)
#define NBITS(x) ((((x) - 1) / BITS_PER_LONG) + 1)
#define TEST_BIT(bit, arr) (((arr)[(bit) / BITS_PER_LONG] >> ((bit) % BITS_PER_LONG)) & 1UL)

int input_open(struct input_ctx *in) {
    memset(in, 0, sizeof(*in));
    for (int i = 0; i < INPUT_MAX_FDS; i++)
        in->fds[i] = -1;

    DIR *dir = opendir("/dev/input");
    if (!dir) {
        ALOGE("opendir /dev/input failed: %s", strerror(errno));
        return -1;
    }

    struct dirent *ent;
    while ((ent = readdir(dir)) != NULL && in->count < INPUT_MAX_FDS) {
        if (strncmp(ent->d_name, "event", 5) != 0 ||
            !isdigit((unsigned char)ent->d_name[5]))
            continue;
        char path[64];
        int n = snprintf(path, sizeof(path), "/dev/input/%s", ent->d_name);
        if (n < 0 || (size_t)n >= sizeof(path))
            continue;

        int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0)
            continue;

        unsigned long keybits[NBITS(KEY_MAX + 1)];
        memset(keybits, 0, sizeof(keybits));
        if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(keybits)), keybits) >= 0 &&
            TEST_BIT(KEY_POWER, keybits)) {
            ALOGI("watching %s for KEY_POWER", path);
            in->fds[in->count++] = fd;
        } else {
            close(fd);
        }
    }

    closedir(dir);
    return in->count > 0 ? 0 : -1;
}

void input_close(struct input_ctx *in) {
    if (!in)
        return;
    for (int i = 0; i < in->count; i++) {
        if (in->fds[i] >= 0) {
            close(in->fds[i]);
            in->fds[i] = -1;
        }
    }
    in->count = 0;
}

void input_read_fd(int fd, input_event_cb cb, void *ctx) {
    struct input_event ev;
    for (;;) {
        ssize_t n = read(fd, &ev, sizeof(ev));
        if (n < 0) {
            if (errno == EINTR)
                continue;
            break;
        }
        if (n != (ssize_t)sizeof(ev))
            break;
        if (ev.type == EV_KEY && ev.code == KEY_POWER && cb) {
            if (ev.value == 1)
                cb(INPUT_POWER_DOWN, ctx);
            else if (ev.value == 0)
                cb(INPUT_POWER_UP, ctx);
        }
    }
}
