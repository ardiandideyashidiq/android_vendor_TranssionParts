/*
 * Minimal rootless vendor daemon proxying an allowlisted subset of AT commands
 * (AT+EPBSE / AT+ESUO) between /dev/socket/mtk_bandlock (LocalSocket) and
 * /dev/socket/rild-atci (RecordStream 4-byte BE). Zero external dependencies (libc only).
 */

#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

#define CONTROL_SOCKET_ENV "ANDROID_SOCKET_mtk_bandlock"
#define ATCI_SOCKET_PATH "/dev/socket/rild-atci"

static int is_allowed_cmd(const char *cmd) {
    if (strcmp(cmd, "AT+EPBSE=?") == 0 ||
        strcmp(cmd, "AT+EPBSE?") == 0 ||
        strcmp(cmd, "AT+ESUO=4") == 0 ||
        strcmp(cmd, "AT+ESUO=5") == 0) {
        return 1;
    }
    if (strncmp(cmd, "AT+EPBSE=", 9) == 0) {
        const char *p = cmd + 9;
        if (*p == '\0') {
            return 0;
        }
        for (; *p != '\0'; p++) {
            if (!isdigit((unsigned char)*p) && *p != ',') {
                return 0;
            }
        }
        return 1;
    }
    return 0;
}

static int connect_atci(void) {
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) {
        return -1;
    }
    struct timeval tv = {.tv_sec = 5, .tv_usec = 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    strncpy(addr.sun_path, ATCI_SOCKET_PATH, sizeof(addr.sun_path) - 1);
    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static void handle_client(int cfd) {
    struct timeval tv = {.tv_sec = 5, .tv_usec = 0};
    setsockopt(cfd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    char req[256];
    memset(req, 0, sizeof(req));
    ssize_t rn = read(cfd, req, sizeof(req) - 1);
    if (rn <= 0) {
        return;
    }

    int afd = -1;
    char *line = req;
    while (line != NULL && *line != '\0') {
        char *nl = strchr(line, '\n');
        if (nl != NULL) {
            *nl = '\0';
        }
        size_t len = strlen(line);
        while (len > 0 && (line[len - 1] == '\r' || line[len - 1] == ' ')) {
            line[--len] = '\0';
        }
        if (len > 0) {
            if (!is_allowed_cmd(line)) {
                const char *err = "ERROR: disallowed\n";
                (void)write(cfd, err, strlen(err));
                break;
            }
            if (afd < 0) {
                afd = connect_atci();
                if (afd < 0) {
                    const char *err = "ERROR: rild-atci unavailable\n";
                    (void)write(cfd, err, strlen(err));
                    break;
                }
            }
            uint32_t be_len = htonl((uint32_t)len);
            if (write(afd, &be_len, sizeof(be_len)) != sizeof(be_len) ||
                write(afd, line, len) != (ssize_t)len) {
                const char *err = "ERROR: write failed\n";
                (void)write(cfd, err, strlen(err));
                break;
            }
            char resp[512];
            memset(resp, 0, sizeof(resp));
            ssize_t n = read(afd, resp, sizeof(resp) - 1);
            if (n > 0) {
                (void)write(cfd, resp, (size_t)n);
            } else {
                const char *err = "ERROR: empty reply\n";
                (void)write(cfd, err, strlen(err));
                break;
            }
        }
        line = (nl != NULL) ? (nl + 1) : NULL;
    }

    if (afd >= 0) {
        close(afd);
    }
}

int main(void) {
    const char *fd_str = getenv(CONTROL_SOCKET_ENV);
    if (fd_str == NULL) {
        fprintf(stderr, "%s not set\n", CONTROL_SOCKET_ENV);
        return 1;
    }
    int lfd = atoi(fd_str);
    if (lfd < 0 || listen(lfd, 4) < 0) {
        fprintf(stderr, "listen failed: %s\n", strerror(errno));
        return 1;
    }

    for (;;) {
        int cfd = accept(lfd, NULL, NULL);
        if (cfd < 0) {
            if (errno == EINTR) {
                continue;
            }
            continue;
        }
        handle_client(cfd);
        close(cfd);
    }
}
