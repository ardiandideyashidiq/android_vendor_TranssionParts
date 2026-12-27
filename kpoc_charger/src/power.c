#include "power.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/netlink.h>
#include <log/log.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/system_properties.h>
#include <unistd.h>

#define WAKELOCK_NAME "kpoc_charger"

static int read_str_file(const char *path, char *buf, size_t len) {
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return -1;
    ssize_t n = read(fd, buf, len - 1);
    close(fd);
    if (n <= 0)
        return -1;
    buf[n] = '\0';
    while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r' || buf[n - 1] == ' '))
        buf[--n] = '\0';
    return 0;
}

static int read_int_file(const char *path, int fallback) {
    char buf[32];
    if (read_str_file(path, buf, sizeof(buf)) < 0)
        return fallback;
    return (int)strtol(buf, NULL, 10);
}

static int write_str_file(const char *path, const char *val) {
    int fd = open(path, O_WRONLY | O_CLOEXEC);
    if (fd < 0)
        return -1;
    size_t len = strlen(val);
    ssize_t n = write(fd, val, len);
    close(fd);
    return (n == (ssize_t)len) ? 0 : -1;
}

int power_read_state(struct power_state *st) {
    memset(st, 0, sizeof(*st));

    st->capacity = read_int_file("/sys/class/power_supply/battery/capacity", 0);
    if (st->capacity < 0)
        st->capacity = 0;
    if (st->capacity > 100)
        st->capacity = 100;

    int uv = read_int_file("/sys/class/power_supply/battery/voltage_now", 0);
    st->voltage_mv = uv / 1000;

    int ac = read_int_file("/sys/class/power_supply/ac/online", 0);
    int usb = read_int_file("/sys/class/power_supply/usb/online", 0);
    int chg = read_int_file("/sys/class/power_supply/charger/online", 0);
    st->online = (ac > 0 || usb > 0 || chg > 0);

    char status[32] = {0};
    read_str_file("/sys/class/power_supply/battery/status", status, sizeof(status));
    st->full = (st->capacity >= 100) || (strcmp(status, "Full") == 0);

    char health[32] = {0};
    read_str_file("/sys/class/power_supply/battery/health", health, sizeof(health));
    st->overvoltage = (strcmp(health, "Overvoltage") == 0);

    int fast = read_int_file("/sys/devices/platform/charger/fast_chg_indicator", 0);
    if (fast <= 0) {
        char ctype[32] = {0};
        if (read_str_file("/sys/class/power_supply/battery/charge_type", ctype, sizeof(ctype)) == 0) {
            if (strcasecmp(ctype, "Fast") == 0 || strcasecmp(ctype, "Super") == 0)
                fast = 1;
        }
    }
    st->fast_charging = (fast > 0);
    st->low_battery = (!st->full && st->capacity <= 5);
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

void power_drain_uevent(int fd) {
    char buf[4096];
    while (recv(fd, buf, sizeof(buf), MSG_DONTWAIT) > 0) {
    }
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
        ALOGD("suspend write failed: %s", strerror(errno));
        return -1;
    }
    return 0;
}
