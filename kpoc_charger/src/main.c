#include "display.h"
#include "input.h"
#include "logo.h"
#include "power.h"
#include "render.h"

#include <errno.h>
#include <log/log.h>
#include <signal.h>
#include <stdint.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/reboot.h>
#include <sys/timerfd.h>
#include <time.h>
#include <unistd.h>

#define LOGO_PARTITION_PATH "/dev/block/by-name/logo"
#define ANIM_INTERVAL_MS 150
#define SCREEN_TIMEOUT_MS 10000
#define POWERKEY_LONG_MS 1500
#define UNPLUG_SHUTDOWN_MS 1500
#define BACKLIGHT_PERCENT 45

#define TAG_UEVENT 1
#define TAG_ANIM_TIMER 2
#define TAG_SCREEN_TIMER 3
#define TAG_POWERKEY_TIMER 4
#define TAG_UNPLUG_TIMER 5
#define TAG_INPUT_BASE 100

static volatile sig_atomic_t g_running = 1;

static void on_signal(int sig) {
    (void)sig;
    g_running = 0;
}

static int arm_timer(int fd, int initial_ms, int interval_ms) {
    struct itimerspec its;
    memset(&its, 0, sizeof(its));
    if (initial_ms > 0) {
        its.it_value.tv_sec = initial_ms / 1000;
        its.it_value.tv_nsec = (long)(initial_ms % 1000) * 1000000L;
    }
    if (interval_ms > 0) {
        its.it_interval.tv_sec = interval_ms / 1000;
        its.it_interval.tv_nsec = (long)(interval_ms % 1000) * 1000000L;
    }
    return timerfd_settime(fd, 0, &its, NULL);
}

static void drain_timer(int fd) {
    uint64_t expirations;
    (void)read(fd, &expirations, sizeof(expirations));
}

static int epoll_add_fd(int ep, int fd, int tag) {
    struct epoll_event ev;
    memset(&ev, 0, sizeof(ev));
    ev.events = EPOLLIN;
    ev.data.u32 = (uint32_t)tag;
    return epoll_ctl(ep, EPOLL_CTL_ADD, fd, &ev);
}

static int64_t monotonic_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000LL + ts.tv_nsec / 1000000LL;
}

struct app_ctx {
    struct display_ctx disp;
    struct logo_ctx logo;
    struct input_ctx input;
    struct power_state st;

    int epfd;
    int uevent_fd;
    int anim_tfd;
    int screen_tfd;
    int pwrkey_tfd;
    int unplug_tfd;

    int screen_on;
    int power_down;
    int anim_step;
    int use_suspend;
    int64_t wake_ms;
};

static void show_screen(struct app_ctx *a) {
    if (!a->screen_on) {
        (void)power_wakelock_acquire();
        (void)display_set_blank(&a->disp, 0);
        render_frame(&a->disp, &a->logo, &a->st, a->anim_step);
        (void)display_present(&a->disp);
        (void)display_set_backlight(&a->disp, BACKLIGHT_PERCENT);
        a->screen_on = 1;
    }
    arm_timer(a->anim_tfd, ANIM_INTERVAL_MS, ANIM_INTERVAL_MS);
    arm_timer(a->screen_tfd, SCREEN_TIMEOUT_MS, 0);
}

static void hide_screen(struct app_ctx *a) {
    arm_timer(a->anim_tfd, 0, 0);
    arm_timer(a->screen_tfd, 0, 0);
    if (a->screen_on) {
        (void)display_set_backlight(&a->disp, 0);
        (void)display_set_blank(&a->disp, 1);
        a->screen_on = 0;
        (void)power_wakelock_release();
    }
    if (a->use_suspend && !a->power_down) {
        (void)power_enter_suspend();
        a->wake_ms = monotonic_ms();
        (void)power_read_state(&a->st);
        if (!a->st.online)
            arm_timer(a->unplug_tfd, UNPLUG_SHUTDOWN_MS, 0);
        else
            show_screen(a);
    }
}

static void do_reboot(int cmd, const char *reason) {
    ALOGI("kpoc_charger: %s", reason);
    sync();
    reboot(cmd);
    g_running = 0;
}

int main(void) {
    signal(SIGTERM, on_signal);
    signal(SIGINT, on_signal);

    struct app_ctx app;
    memset(&app, 0, sizeof(app));
    app.epfd = -1;
    app.uevent_fd = -1;
    app.anim_tfd = -1;
    app.screen_tfd = -1;
    app.pwrkey_tfd = -1;
    app.unplug_tfd = -1;
    app.use_suspend = power_suspend_enabled();

    if (display_open(&app.disp) < 0) {
        ALOGE("display_open failed, exiting");
        return 1;
    }

    if (logo_open(&app.logo, LOGO_PARTITION_PATH) < 0)
        ALOGW("logo partition unavailable, using fallback bar");

    (void)input_open(&app.input);
    app.uevent_fd = power_open_uevent();
    app.anim_tfd = timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC);
    app.screen_tfd = timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC);
    app.pwrkey_tfd = timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC);
    app.unplug_tfd = timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC);
    app.epfd = epoll_create1(EPOLL_CLOEXEC);

    if (app.epfd < 0 || app.anim_tfd < 0 || app.screen_tfd < 0 ||
        app.pwrkey_tfd < 0 || app.unplug_tfd < 0) {
        ALOGE("epoll/timerfd init failed: %s", strerror(errno));
        return 1;
    }

    if (app.uevent_fd >= 0)
        epoll_add_fd(app.epfd, app.uevent_fd, TAG_UEVENT);
    epoll_add_fd(app.epfd, app.anim_tfd, TAG_ANIM_TIMER);
    epoll_add_fd(app.epfd, app.screen_tfd, TAG_SCREEN_TIMER);
    epoll_add_fd(app.epfd, app.pwrkey_tfd, TAG_POWERKEY_TIMER);
    epoll_add_fd(app.epfd, app.unplug_tfd, TAG_UNPLUG_TIMER);
    for (int i = 0; i < app.input.count; i++)
        epoll_add_fd(app.epfd, app.input.fds[i], TAG_INPUT_BASE + i);

    (void)power_read_state(&app.st);
    show_screen(&app);

    if (!app.st.online)
        arm_timer(app.unplug_tfd, UNPLUG_SHUTDOWN_MS, 0);

    struct epoll_event events[8];
    while (g_running) {
        int nfds = epoll_wait(app.epfd, events, 8, -1);
        if (nfds < 0) {
            if (errno == EINTR)
                continue;
            break;
        }

        for (int i = 0; i < nfds; i++) {
            uint32_t tag = events[i].data.u32;

            if (tag == TAG_UEVENT) {
                power_drain_uevent(app.uevent_fd);
                int prev_online = app.st.online;
                (void)power_read_state(&app.st);
                if (!app.st.online) {
                    arm_timer(app.unplug_tfd, UNPLUG_SHUTDOWN_MS, 0);
                } else {
                    arm_timer(app.unplug_tfd, 0, 0);
                    if (!prev_online)
                        show_screen(&app);
                }
            } else if (tag == TAG_ANIM_TIMER) {
                drain_timer(app.anim_tfd);
                if (app.screen_on) {
                    (void)power_read_state(&app.st);
                    app.anim_step++;
                    render_frame(&app.disp, &app.logo, &app.st, app.anim_step);
                    (void)display_present(&app.disp);
                }
            } else if (tag == TAG_SCREEN_TIMER) {
                drain_timer(app.screen_tfd);
                hide_screen(&app);
            } else if (tag == TAG_POWERKEY_TIMER) {
                drain_timer(app.pwrkey_tfd);
                if (app.power_down)
                    do_reboot(RB_AUTOBOOT, "power key long press -> reboot");
            } else if (tag == TAG_UNPLUG_TIMER) {
                drain_timer(app.unplug_tfd);
                (void)power_read_state(&app.st);
                if (!app.st.online)
                    do_reboot(RB_POWER_OFF, "charger unplugged -> power off");
            } else if (tag >= TAG_INPUT_BASE) {
                int idx = (int)(tag - TAG_INPUT_BASE);
                if (idx >= 0 && idx < app.input.count) {
                    enum input_event_kind ev = input_read_fd(app.input.fds[idx]);
                    if (ev == INPUT_POWER_DOWN) {
                        app.power_down = 1;
                        (void)power_wakelock_acquire();
                        arm_timer(app.pwrkey_tfd, POWERKEY_LONG_MS, 0);
                    } else if (ev == INPUT_POWER_UP) {
                        int was_down = app.power_down;
                        app.power_down = 0;
                        arm_timer(app.pwrkey_tfd, 0, 0);
                        if (was_down) {
                            if (monotonic_ms() - app.wake_ms < 600)
                                show_screen(&app);
                            else if (app.screen_on)
                                hide_screen(&app);
                            else
                                show_screen(&app);
                        }
                    }
                }
            }
        }
    }

    (void)display_set_backlight(&app.disp, 0);
    (void)power_wakelock_release();
    if (app.epfd >= 0) close(app.epfd);
    if (app.uevent_fd >= 0) close(app.uevent_fd);
    if (app.anim_tfd >= 0) close(app.anim_tfd);
    if (app.screen_tfd >= 0) close(app.screen_tfd);
    if (app.pwrkey_tfd >= 0) close(app.pwrkey_tfd);
    if (app.unplug_tfd >= 0) close(app.unplug_tfd);
    input_close(&app.input);
    logo_close(&app.logo);
    display_close(&app.disp);
    return 0;
}
