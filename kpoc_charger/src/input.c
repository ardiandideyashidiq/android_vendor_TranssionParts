#include "input.h"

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
    for (int i = 0; i < 16 && in->count < INPUT_MAX_FDS; i++) {
        char path[32];
        snprintf(path, sizeof(path), "/dev/input/event%d", i);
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

enum input_event_kind input_read_fd(int fd) {
    enum input_event_kind result = INPUT_NONE;
    struct input_event ev;
    while (read(fd, &ev, sizeof(ev)) == (ssize_t)sizeof(ev)) {
        if (ev.type == EV_KEY && ev.code == KEY_POWER) {
            if (ev.value == 1)
                result = INPUT_POWER_DOWN;
            else if (ev.value == 0)
                result = INPUT_POWER_UP;
        }
    }
    return result;
}
