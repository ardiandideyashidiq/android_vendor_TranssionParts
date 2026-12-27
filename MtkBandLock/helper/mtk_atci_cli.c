/*
 * Minimal CLI talking RecordStream (4-byte big-endian length + AT string)
 * to /dev/socket/rild-atci. Zero external dependencies (libc only).
 *
 * Usage: mtk_atci_cli <AT_CMD> [AT_CMD2 ...]
 */

#include <arpa/inet.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

#define ATCI_SOCKET_PATH "/dev/socket/rild-atci"

static int send_at(int fd, const char *cmd) {
    uint32_t len = (uint32_t)strlen(cmd);
    uint32_t be_len = htonl(len);
    if (write(fd, &be_len, sizeof(be_len)) != sizeof(be_len) ||
        write(fd, cmd, len) != (ssize_t)len) {
        fprintf(stderr, "write failed: %s\n", strerror(errno));
        return -1;
    }

    char buf[512];
    memset(buf, 0, sizeof(buf));
    ssize_t n = read(fd, buf, sizeof(buf) - 1);
    if (n <= 0) {
        fprintf(stderr, "read failed: n=%zd errno=%s\n", n, strerror(errno));
        return -1;
    }

    fwrite(buf, 1, (size_t)n, stdout);
    if (buf[n - 1] != '\n') {
        putchar('\n');
    }
    return 0;
}

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: %s <AT_CMD> [AT_CMD2 ...]\n", argv[0]);
        return 2;
    }

    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) {
        fprintf(stderr, "socket failed: %s\n", strerror(errno));
        return 1;
    }

    struct timeval tv = {.tv_sec = 5, .tv_usec = 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    strncpy(addr.sun_path, ATCI_SOCKET_PATH, sizeof(addr.sun_path) - 1);

    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        fprintf(stderr, "connect(%s) failed: %s\n", ATCI_SOCKET_PATH, strerror(errno));
        close(fd);
        return 1;
    }

    int rc = 0;
    for (int i = 1; i < argc; i++) {
        if (send_at(fd, argv[i]) != 0) {
            rc = 1;
            break;
        }
    }

    close(fd);
    return rc;
}
