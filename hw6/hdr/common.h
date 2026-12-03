#ifndef COMMON_H
#define COMMON_H

#define _POSIX_C_SOURCE 200809L

#include <sys/types.h>
#include <sys/socket.h>
#include <unistd.h>
#include <errno.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#define MAX_LINE            512
#define MAX_USERNAME         32
#define MAX_TYPE             16
#define MAX_INGREDIENT_NAME  17
#define MAX_INGREDIENTS      64
#define MAX_SPELLBOOK        64

typedef struct {
    char name[MAX_INGREDIENT_NAME];
    long qty;
} ingredient_t;

typedef struct {
    char name[MAX_INGREDIENT_NAME];
    long qty;
} spellbook_entry_t;

typedef struct {
    int    fd;
    char   username[MAX_USERNAME];
    char   type[MAX_TYPE];
    char   line_buf[MAX_LINE + 1];
    int    buf_len;
    time_t last_active;
    spellbook_entry_t spellbook[MAX_SPELLBOOK];
    int    spellbook_count;
} client_t;

static inline int write_all(int fd, const char *buf, size_t len) {
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = write(fd, buf + sent, len - sent);
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (n == 0) return -1;
        sent += (size_t)n;
    }
    return 0;
}

static inline int send_line(int fd, const char *msg) {
    char buf[MAX_LINE + 2];
    int len = snprintf(buf, sizeof(buf), "%s\n", msg);
    if (len < 0 || len >= (int)sizeof(buf)) {
        /* truncate gracefully */
        buf[sizeof(buf) - 2] = '\n';
        buf[sizeof(buf) - 1] = '\0';
        len = (int)sizeof(buf) - 1;
    }
    return write_all(fd, buf, (size_t)len);
}

#endif /* COMMON_H */
