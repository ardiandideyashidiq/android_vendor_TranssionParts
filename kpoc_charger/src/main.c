#include "display.h"
#include "input.h"
#include "klog.h"
#include "logo.h"
#include "power.h"
#include "render.h"

#include <errno.h>
#include <log/log.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/reboot.h>
#include <sys/system_properties.h>
#include <sys/timerfd.h>
#include <time.h>
#include <unistd.h>

#define LOGO_PARTITION_PATH "/dev/block/by-name/logo"
#define ANIM_INTERVAL_MS 150
#define POWER_POLL_INTERVAL_MS 1000
#define SCREEN_TIMEOUT_MS 10000
#define POWERKEY_LONG_MS 1500
#define UNPLUG_SHUTDOWN_MS 1500
#define BOOT_GRACE_MS 15000
#define BACKLIGHT_PERCENT 45

#define UNPLUG_TIMER_OFF 0
#define UNPLUG_TIMER_GRACE 1
#define UNPLUG_TIMER_SHUTDOWN 2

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
    int ever_online;
    int unplug_timer_mode;
    uint32_t anim_step;
    int use_suspend;
    int64_t wake_ms;
    int64_t last_power_poll_ms;
};

static void set_unplug_timer(struct app_ctx *a, int mode) {
    if (a->unplug_timer_mode == mode)
        return;
    a->unplug_timer_mode = mode;
    if (mode == UNPLUG_TIMER_OFF)
        arm_timer(a->unplug_tfd, 0, 0);
    else if (mode == UNPLUG_TIMER_GRACE)
        arm_timer(a->unplug_tfd, BOOT_GRACE_MS, 0);
    else if (mode == UNPLUG_TIMER_SHUTDOWN)
        arm_timer(a->unplug_tfd, UNPLUG_SHUTDOWN_MS, 0);
}

static void show_screen(struct app_ctx *a) {
    if (!a->screen_on) {
        (void)power_read_state(&a->st);
        a->last_power_poll_ms = monotonic_ms();
        int wl = power_wakelock_acquire();
        int bl_unblank = display_set_blank(&a->disp, 0);
        render_frame(&a->disp, &a->logo, &a->st, a->anim_step);
        int pr = display_present(&a->disp);
        int bl = display_set_backlight(&a->disp, BACKLIGHT_PERCENT);
        a->screen_on = 1;
        klog_printf("show_screen: cap=%d online=%d fast=%d ov=%d wl=%d unblank=%d present=%d bl=%d",
                    a->st.capacity, a->st.online, a->st.fast_charging, a->st.overvoltage,
                    wl, bl_unblank, pr, bl);
    }
    arm_timer(a->anim_tfd, ANIM_INTERVAL_MS, ANIM_INTERVAL_MS);
    arm_timer(a->screen_tfd, SCREEN_TIMEOUT_MS, 0);
}

static void log_state_change(const char *src, const struct power_state *prev,
                             const struct power_state *cur) {
    if (prev->capacity != cur->capacity || prev->online != cur->online ||
        prev->fast_charging != cur->fast_charging || prev->full != cur->full ||
        prev->low_battery != cur->low_battery || prev->overvoltage != cur->overvoltage) {
        klog_printf("power(%s): cap=%d online=%d fast=%d ov=%d full=%d low=%d mv=%d",
                    src, cur->capacity, cur->online, cur->fast_charging,
                    cur->overvoltage, cur->full, cur->low_battery, cur->voltage_mv);
    }
}

static void hide_screen(struct app_ctx *a) {
    arm_timer(a->anim_tfd, 0, 0);
    arm_timer(a->screen_tfd, 0, 0);
    if (a->screen_on) {
        (void)display_set_backlight(&a->disp, 0);
        int blk = display_set_blank(&a->disp, 1);
        a->screen_on = 0;
        (void)power_wakelock_release();
        klog_printf("hide_screen: blank=%d", blk);
    }
}

static void do_reboot(struct app_ctx *a, int cmd, const char *reason) {
    klog_printf("reboot: %s (cmd=0x%x)", reason, cmd);
    ALOGI("kpoc_charger: %s", reason);
    (void)display_set_backlight(&a->disp, 0);
    (void)power_wakelock_release();
    sync();
    if (reboot(cmd) < 0)
        klog_printf("reboot failed: %s", strerror(errno));
    g_running = 0;
}

static void on_input_event(enum input_event_kind ev, void *ctx) {
    struct app_ctx *a = (struct app_ctx *)ctx;
    if (ev == INPUT_POWER_DOWN) {
        a->power_down = 1;
        (void)power_wakelock_acquire();
        arm_timer(a->screen_tfd, 0, 0);
        arm_timer(a->pwrkey_tfd, POWERKEY_LONG_MS, 0);
        klog_printf("key: POWER_DOWN screen_on=%d", a->screen_on);
    } else if (ev == INPUT_POWER_UP) {
        int was_down = a->power_down;
        a->power_down = 0;
        arm_timer(a->pwrkey_tfd, 0, 0);
        klog_printf("key: POWER_UP was_down=%d screen_on=%d", was_down, a->screen_on);
        if (!a->screen_on) {
            show_screen(a);
        } else if (was_down) {
            if (monotonic_ms() - a->wake_ms < 600)
                show_screen(a);
            else
                hide_screen(a);
        }
    }
}

static int open_logo_auto(struct logo_ctx *l) {
    char slot[PROP_VALUE_MAX] = {0};
    char path[128];

    if (__system_property_get("ro.boot.slot_suffix", slot) > 0) {
        snprintf(path, sizeof(path), "/dev/block/by-name/logo%s", slot);
        if (logo_open(l, path) == 0) {
            klog_printf("logo_open: ok path=%s count=%u", path, l->count);
            return 0;
        }
        klog_printf("logo_open: miss path=%s (%s)", path, strerror(errno));
    }

    if (logo_open(l, LOGO_PARTITION_PATH) == 0) {
        klog_printf("logo_open: ok path=%s count=%u", LOGO_PARTITION_PATH, l->count);
        return 0;
    }
    return -1;
}

int main(void) {
    int ret = 1;
    signal(SIGTERM, on_signal);
    signal(SIGINT, on_signal);

    klog_open();
    char bootreason[PROP_VALUE_MAX] = {0};
    char slot[PROP_VALUE_MAX] = {0};
    __system_property_get("ro.boot.bootreason", bootreason);
    __system_property_get("ro.boot.slot_suffix", slot);
    klog_printf("=== start pid=%d bootreason=%s slot=%s ===",
                (int)getpid(), bootreason, slot);

    struct app_ctx app;
    memset(&app, 0, sizeof(app));
    app.epfd = -1;
    app.uevent_fd = -1;
    app.anim_tfd = -1;
    app.screen_tfd = -1;
    app.pwrkey_tfd = -1;
    app.unplug_tfd = -1;
    app.disp.fd = -1;
    app.disp.vt_fd = -1;
    app.logo.fd = -1;
    app.use_suspend = power_suspend_enabled();
    klog_printf("config: use_suspend=%d", app.use_suspend);

    if (display_open(&app.disp) < 0) {
        klog_printf("fatal: display_open failed");
        ALOGE("display_open failed, exiting");
        goto cleanup;
    }
    klog_printf("display_open: ok is_drm=%d %dx%d stride=%d bpp=%d max_bl=%d",
                app.disp.is_drm, app.disp.width, app.disp.height,
                app.disp.stride, app.disp.bpp, app.disp.max_brightness);

    if (open_logo_auto(&app.logo) < 0) {
        klog_printf("logo_open: failed, using fallback");
        ALOGW("logo partition unavailable, using fallback bar");
    }

    (void)input_open(&app.input);
    klog_printf("input_open: count=%d", app.input.count);
    app.uevent_fd = power_open_uevent();
    klog_printf("uevent_open: fd=%d", app.uevent_fd);
    app.anim_tfd = timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC);
    app.screen_tfd = timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC);
    app.pwrkey_tfd = timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC);
    app.unplug_tfd = timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC);
    app.epfd = epoll_create1(EPOLL_CLOEXEC);

    if (app.epfd < 0 || app.anim_tfd < 0 || app.screen_tfd < 0 ||
        app.pwrkey_tfd < 0 || app.unplug_tfd < 0) {
        ALOGE("epoll/timerfd init failed: %s", strerror(errno));
        goto cleanup;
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
    app.last_power_poll_ms = monotonic_ms();
    klog_printf("init_power: cap=%d online=%d fast=%d ov=%d full=%d low=%d mv=%d",
                app.st.capacity, app.st.online, app.st.fast_charging,
                app.st.overvoltage, app.st.full, app.st.low_battery, app.st.voltage_mv);
    show_screen(&app);

    if (app.st.online) {
        app.ever_online = 1;
    } else {
        klog_printf("init_power: offline, arming boot grace %dms", BOOT_GRACE_MS);
        set_unplug_timer(&app, UNPLUG_TIMER_GRACE);
    }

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
                if (!power_drain_uevent(app.uevent_fd))
                    continue;
                int prev_online = app.st.online;
                struct power_state prev = app.st;
                (void)power_read_state(&app.st);
                app.last_power_poll_ms = monotonic_ms();
                log_state_change("uevent", &prev, &app.st);
                if (!app.st.online) {
                    set_unplug_timer(&app, app.ever_online ? UNPLUG_TIMER_SHUTDOWN : UNPLUG_TIMER_GRACE);
                } else {
                    app.ever_online = 1;
                    set_unplug_timer(&app, UNPLUG_TIMER_OFF);
                    if (!prev_online)
                        show_screen(&app);
                }
            } else if (tag == TAG_ANIM_TIMER) {
                drain_timer(app.anim_tfd);
                if (app.screen_on) {
                    int64_t now = monotonic_ms();
                    if (now - app.last_power_poll_ms >= POWER_POLL_INTERVAL_MS) {
                        int prev_online = app.st.online;
                        struct power_state prev = app.st;
                        (void)power_read_state(&app.st);
                        app.last_power_poll_ms = now;
                        log_state_change("poll", &prev, &app.st);
                        if (app.st.online) {
                            if (!app.ever_online)
                                app.ever_online = 1;
                            set_unplug_timer(&app, UNPLUG_TIMER_OFF);
                        } else if (prev_online || app.unplug_timer_mode == UNPLUG_TIMER_OFF) {
                            set_unplug_timer(&app, app.ever_online ? UNPLUG_TIMER_SHUTDOWN : UNPLUG_TIMER_GRACE);
                        }
                    }
                    app.anim_step++;
                    render_frame(&app.disp, &app.logo, &app.st, app.anim_step);
                    (void)display_present(&app.disp);
                }
            } else if (tag == TAG_SCREEN_TIMER) {
                drain_timer(app.screen_tfd);
                klog_printf("timer: screen_timeout screen_on=%d power_down=%d",
                            app.screen_on, app.power_down);
                hide_screen(&app);
            } else if (tag == TAG_POWERKEY_TIMER) {
                drain_timer(app.pwrkey_tfd);
                klog_printf("timer: pwrkey_long power_down=%d", app.power_down);
                if (app.power_down)
                    do_reboot(&app, RB_AUTOBOOT, "power key long press -> reboot");
            } else if (tag == TAG_UNPLUG_TIMER) {
                drain_timer(app.unplug_tfd);
                app.unplug_timer_mode = UNPLUG_TIMER_OFF;
                (void)power_read_state(&app.st);
                if (!app.st.online)
                    do_reboot(&app, RB_POWER_OFF, "charger unplugged -> power off");
                else
                    app.ever_online = 1;
            } else if (tag >= TAG_INPUT_BASE) {
                int idx = (int)(tag - TAG_INPUT_BASE);
                if (idx >= 0 && idx < app.input.count)
                    input_read_fd(app.input.fds[idx], on_input_event, &app);
            }
        }
    }

    ret = 0;

cleanup:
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
    klog_printf("exit: rc=%d", ret);
    klog_close();
    return ret;
}
