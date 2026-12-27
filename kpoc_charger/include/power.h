#pragma once

struct power_state {
    int capacity;
    int online;
    int fast_charging;
    int overvoltage;
    int full;
    int low_battery;
    int voltage_mv;
};

int power_read_state(struct power_state *st);
int power_open_uevent(void);
void power_drain_uevent(int fd);
int power_wakelock_acquire(void);
int power_wakelock_release(void);
int power_suspend_enabled(void);
int power_enter_suspend(void);
