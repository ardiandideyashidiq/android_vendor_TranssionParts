#define _POSIX_C_SOURCE 200809L
#include <fcntl.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define DRAM_CTRL_PATH   "/proc/perfmgr/boost_ctrl/dram_ctrl/ddr"
#define BACKLIGHT_PATH   "/sys/class/leds/lcd-backlight/brightness"
#define STAT_PATH        "/proc/stat"
#define GPU_LOAD_PATH    "/sys/module/ged/parameters/gpu_loading"
#define DISKSTATS_PATH   "/proc/diskstats"

#define POLL_ON_MS         200
#define POLL_OFF_MS        1000
#define HOLD_MS            2000
#define CPU_THRESH_PCT     12
#define GPU_THRESH_PCT     20
#define IO_SECTORS_THRESH  256ULL
#define IO_IOS_THRESH      32ULL

static volatile sig_atomic_t g_running = 1;

static void handle_signal(int sig) {
    (void)sig;
    g_running = 0;
}

static uint64_t now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)ts.tv_nsec / 1000000ULL;
}

static ssize_t read_file_small(const char *path, char *buf, size_t cap) {
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    ssize_t n = read(fd, buf, cap - 1);
    close(fd);
    if (n < 0) return -1;
    buf[n] = '\0';
    return n;
}

static int write_dram_ctrl(const char *val) {
    int fd = open(DRAM_CTRL_PATH, O_WRONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    size_t len = strlen(val);
    ssize_t n = write(fd, val, len);
    close(fd);
    return (n == (ssize_t)len) ? 0 : -1;
}

static int read_dram_ctrl(void) {
    char buf[32];
    if (read_file_small(DRAM_CTRL_PATH, buf, sizeof(buf)) <= 0) return -99;
    return (int)strtol(buf, NULL, 10);
}

static bool is_screen_on(void) {
    char buf[32];
    if (read_file_small(BACKLIGHT_PATH, buf, sizeof(buf)) <= 0) return true;
    return strtol(buf, NULL, 10) > 0;
}

static bool read_cpu_counters(uint64_t *busy, uint64_t *total) {
    char buf[512];
    if (read_file_small(STAT_PATH, buf, sizeof(buf)) <= 0) return false;

    uint64_t user = 0, nice = 0, sys = 0, idle = 0, iowait = 0;
    uint64_t irq = 0, softirq = 0, steal = 0;
    if (sscanf(buf, "cpu %lu %lu %lu %lu %lu %lu %lu %lu",
               &user, &nice, &sys, &idle, &iowait, &irq, &softirq, &steal) < 4) {
        return false;
    }

    uint64_t idle_all = idle + iowait;
    uint64_t non_idle = user + nice + sys + irq + softirq + steal;
    *busy = non_idle;
    *total = idle_all + non_idle;
    return true;
}

static int read_gpu_load(void) {
    char buf[32];
    if (read_file_small(GPU_LOAD_PATH, buf, sizeof(buf)) <= 0) return 0;
    return (int)strtol(buf, NULL, 10);
}

static void read_sd_io(uint64_t *sectors, uint64_t *ios) {
    FILE *fp = fopen(DISKSTATS_PATH, "re");
    if (!fp) {
        *sectors = 0;
        *ios = 0;
        return;
    }
    char line[256];
    uint64_t sec_sum = 0;
    uint64_t io_sum = 0;
    while (fgets(line, sizeof(line), fp)) {
        unsigned int major = 0, minor = 0;
        char name[32] = {0};
        unsigned long long rd_ios = 0, rd_merges = 0, rd_sec = 0, rd_ticks = 0;
        unsigned long long wr_ios = 0, wr_merges = 0, wr_sec = 0;
        int got = sscanf(line, " %u %u %31s %llu %llu %llu %llu %llu %llu %llu",
                         &major, &minor, name,
                         &rd_ios, &rd_merges, &rd_sec, &rd_ticks,
                         &wr_ios, &wr_merges, &wr_sec);
        if (got >= 10 && strlen(name) == 3 && name[0] == 's' && name[1] == 'd' &&
            name[2] >= 'a' && name[2] <= 'z') {
            sec_sum += (uint64_t)(rd_sec + wr_sec);
            io_sum += (uint64_t)(rd_ios + wr_ios);
        }
    }
    fclose(fp);
    *sectors = sec_sum;
    *ios = io_sum;
}

static void sleep_ms(int ms) {
    struct timespec ts;
    ts.tv_sec = ms / 1000;
    ts.tv_nsec = (long)(ms % 1000) * 1000000L;
    nanosleep(&ts, NULL);
}

int main(void) {
    signal(SIGINT, handle_signal);
    signal(SIGTERM, handle_signal);

    bool boosted = false;
    uint64_t last_busy_ms = 0;
    uint64_t prev_cpu_busy = 0, prev_cpu_total = 0;
    uint64_t prev_io_sec = 0, prev_io_ios = 0;
    bool have_prev = false;

    while (g_running) {
        if (!is_screen_on()) {
            if (boosted) {
                write_dram_ctrl("-1");
                boosted = false;
            }
            have_prev = false;
            sleep_ms(POLL_OFF_MS);
            continue;
        }

        uint64_t cpu_busy = 0, cpu_total = 0;
        bool cpu_ok = read_cpu_counters(&cpu_busy, &cpu_total);
        int gpu_load = read_gpu_load();
        uint64_t io_sec = 0, io_ios = 0;
        read_sd_io(&io_sec, &io_ios);
        uint64_t t = now_ms();

        int cpu_pct = 0;
        uint64_t io_delta = 0, iops_delta = 0;
        if (have_prev && cpu_ok && cpu_total > prev_cpu_total) {
            cpu_pct = (int)(((cpu_busy - prev_cpu_busy) * 100ULL) /
                            (cpu_total - prev_cpu_total));
        }
        if (have_prev && io_sec >= prev_io_sec) io_delta = io_sec - prev_io_sec;
        if (have_prev && io_ios >= prev_io_ios) iops_delta = io_ios - prev_io_ios;

        if (cpu_ok) {
            prev_cpu_busy = cpu_busy;
            prev_cpu_total = cpu_total;
        }
        prev_io_sec = io_sec;
        prev_io_ios = io_ios;
        have_prev = true;

        bool want_boost = (cpu_pct >= CPU_THRESH_PCT) ||
                          (gpu_load >= GPU_THRESH_PCT) ||
                          (io_delta >= IO_SECTORS_THRESH) ||
                          (iops_delta >= IO_IOS_THRESH);

        if (want_boost) {
            last_busy_ms = t;
            if (!boosted) {
                if (write_dram_ctrl("0") == 0) boosted = true;
            } else if (read_dram_ctrl() != 0) {
                write_dram_ctrl("0");
            }
        } else if (boosted) {
            if (t - last_busy_ms >= HOLD_MS) {
                if (write_dram_ctrl("-1") == 0) boosted = false;
            } else if (read_dram_ctrl() != 0) {
                write_dram_ctrl("0");
            }
        }

        sleep_ms(POLL_ON_MS);
    }

    write_dram_ctrl("-1");
    return 0;
}
