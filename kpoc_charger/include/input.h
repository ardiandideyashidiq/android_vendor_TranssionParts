#pragma once

#define INPUT_MAX_FDS 8

enum input_event_kind {
    INPUT_NONE = 0,
    INPUT_POWER_DOWN,
    INPUT_POWER_UP,
};

struct input_ctx {
    int fds[INPUT_MAX_FDS];
    int count;
};

int input_open(struct input_ctx *in);
void input_close(struct input_ctx *in);
enum input_event_kind input_read_fd(int fd);
