#include "power.h"
#include "klog.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/netlink.h>
#include <log/log.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/system_properties.h>
#include <unistd.h>

#define WAKELOCK_NAME "kpoc_charger"
#define MAX_LOGGED_PATHS 16

static const char *g_logged_paths[MAX_LOGGED_PATHS];
static int g_logged_count = 0;

static void log_open_failure_once(const char *path, int err) {
    for (int i = 0; i < g_logged_count; i++) {
        if (strcmp(g_logged_paths[i], path) == 0)
            return;
    }
    if (g_logged_count < MAX_LOGGED_PATHS)
        g_logged_paths[g_logged_count++] = path;
    klog_printf("power: open %s failed: %s", path, strerror(err));
}

static int read_str_file_opt(const char *path, char *buf, size_t len, int log_err) {
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        int err = errno;
        if (log_err)
            log_open_failure_once(path, err);
        errno = err;
        return -1;
    }
    ssize_t n = read(fd, buf, len - 1);
    int err = errno;
    close(fd);
    if (n <= 0) {
        errno = err;
        return -1;
    }
    buf[n] = '\0';
    while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r' || buf[n - 1] == ' '))
        buf[--n] = '\0';
    return 0;
}

static int read_int_file_opt(const char *path, int fallback, int log_err) {
    char buf[32];
    if (read_str_file_opt(path, buf, sizeof(buf), log_err) < 0)
        return fallback;
    return (int)strtol(buf, NULL, 10);
}

static int write_str_file(const char *path, const char *val) {
    int fd = open(path, O_WRONLY | O_CLOEXEC);
    if (fd < 0)
        return -1;
    size_t len = strlen(val);
    ssize_t n = write(fd, val, len);
    int err = errno;
    close(fd);
    if (n != (ssize_t)len) {
        errno = err;
        return -1;
    }
    return 0;
}

int power_read_state(struct power_state *st) {
    memset(st, 0, sizeof(*st));

    st->capacity = read_int_file_opt("/sys/class/power_supply/battery/capacity", 0, 1);
    if (st->capacity < 0)
        st->capacity = 0;
    if (st->capacity > 100)
        st->capacity = 100;

    int uv = read_int_file_opt("/sys/class/power_supply/battery/voltage_now", 0, 1);
    st->voltage_mv = (uv > 100000) ? (uv / 1000) : uv;

    int ac = read_int_file_opt("/sys/class/power_supply/ac/online", -1, 0);
    int usb = read_int_file_opt("/sys/class/power_supply/usb/online", -1, 0);
    int chg = read_int_file_opt("/sys/class/power_supply/charger/online", -1, 0);
    int mtk_chg = read_int_file_opt("/sys/class/power_supply/mtk-master-charger/online", -1, 0);
    int vbus_mv = read_int_file_opt("/sys/devices/platform/charger/ADC_Charger_Voltage", -1, 0);
    if (ac < 0 && usb < 0 && chg < 0 && mtk_chg < 0 && vbus_mv < 0)
        st->online = 1;
    else
        st->online = (ac > 0 || usb > 0 || chg > 0 || mtk_chg > 0 || vbus_mv >= 3500);

    char status[32] = {0};
    read_str_file_opt("/sys/class/power_supply/battery/status", status, sizeof(status), 1);
    st->full = (st->capacity >= 100) || (strcmp(status, "Full") == 0);

    char health[32] = {0};
    read_str_file_opt("/sys/class/power_supply/battery/health", health, sizeof(health), 0);
    st->overvoltage = (strcmp(health, "Overvoltage") == 0);

    int fast = read_int_file_opt("/sys/class/power_supply/usb/quick_charge_type", 0, 0);
    int is_fast = (fast >= 2) || (fast == 1 && (vbus_mv < 0 || vbus_mv >= 7000)) || (vbus_mv >= 7000);
    if (!is_fast)
        is_fast = (read_int_file_opt("/sys/class/power_supply/usb/fast_chg_indicator", 0, 0) > 0);
    if (!is_fast)
        is_fast = (read_int_file_opt("/sys/devices/platform/charger/fast_chg_indicator", 0, 0) > 0);
    st->fast_charging = is_fast;
    st->low_battery = (!st->full && st->capacity <= 5);

    static int last_ac = -99, last_usb = -99, last_chg = -99, last_mtk = -99;
    static int last_fast = -99, last_cap = -99;
    if (ac != last_ac || usb != last_usb || chg != last_chg || mtk_chg != last_mtk ||
        fast != last_fast || st->capacity != last_cap) {
        last_ac = ac;
        last_usb = usb;
        last_chg = chg;
        last_mtk = mtk_chg;
        last_fast = fast;
        last_cap = st->capacity;
        klog_printf("psy: ac=%d usb=%d chg=%d mtk=%d vbus=%d qc=%d cap=%d st=%s hl=%s",
                    ac, usb, chg, mtk_chg, vbus_mv, fast, st->capacity, status, health);
    }
    return 0;
}

int power_open_uevent(void) {
    int fd = socket(AF_NETLINK, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, NETLINK_KOBJECT_UEVENT);
    if (fd < 0)
        return -1;

    struct sockaddr_nl addr;
    memset(&addr, 0, sizeof(addr));
    addr.nl_family = AF_NETLINK;
    addr.nl_pid = (uint32_t)getpid();
    addr.nl_groups = 1;

    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static int uevent_is_power_supply(const char *buf, size_t len) {
    size_t pos = 0;
    while (pos < len) {
        const char *field = buf + pos;
        size_t flen = strnlen(field, len - pos);
        if (strcmp(field, "SUBSYSTEM=power_supply") == 0)
            return 1;
        pos += flen + 1;
    }
    return 0;
}

int power_drain_uevent(int fd) {
    char buf[4096];
    int saw_psy = 0;
    for (;;) {
        ssize_t n = recv(fd, buf, sizeof(buf) - 1, MSG_DONTWAIT);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            break;
        }
        if (n == 0)
            break;
        buf[n] = '\0';
        if (uevent_is_power_supply(buf, (size_t)n))
            saw_psy = 1;
    }
    return saw_psy;
}

int power_wakelock_acquire(void) {
    return write_str_file("/sys/power/wake_lock", WAKELOCK_NAME);
}

int power_wakelock_release(void) {
    return write_str_file("/sys/power/wake_unlock", WAKELOCK_NAME);
}

int power_suspend_enabled(void) {
    char val[PROP_VALUE_MAX] = {0};
    if (__system_property_get("ro.charger.enable_suspend", val) > 0)
        return (strcmp(val, "true") == 0 || strcmp(val, "1") == 0);
    return 1;
}

int power_enter_suspend(void) {
    if (write_str_file("/sys/power/state", "mem") < 0) {
        int err = errno;
        klog_printf("suspend: write /sys/power/state failed: %s", strerror(err));
        ALOGD("suspend write failed: %s", strerror(err));
        errno = err;
        return -err;
    }
    return 0;
}
