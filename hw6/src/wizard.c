#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <sys/select.h>
#include <netinet/in.h>
#include <arpa/inet.h>

#include "common.h"

static volatile sig_atomic_t g_sigint = 0;
static int g_sockfd = -1;
static char g_username[MAX_USERNAME];

static void handle_sigint(int sig) {
    (void)sig;
    g_sigint = 1;
}

/* Read a line from fd into buf (up to len-1 chars, no newline stored).
   Uses a static buffer to accumulate partial reads across calls.
   Returns length on success, 0 on connection close, -1 on error. */
static int read_server_line(int fd, char *buf, int len,
                            char *acc, int *acc_len) {
    while (1) {
        char *nl = memchr(acc, '\n', (size_t)*acc_len);
        if (nl) {
            int pos = (int)(nl - acc);
            if (pos >= len) pos = len - 1;
            memcpy(buf, acc, (size_t)pos);
            buf[pos] = '\0';
            if (pos > 0 && buf[pos - 1] == '\r') buf[pos - 1] = '\0';
            int consumed = (int)(nl - acc) + 1;
            *acc_len -= consumed;
            memmove(acc, acc + consumed, (size_t)*acc_len);
            return (int)strlen(buf);
        }

        int space = MAX_LINE - *acc_len;
        if (space <= 0) {
            *acc_len = 0;
            continue;
        }
        ssize_t n = read(fd, acc + *acc_len, (size_t)space);
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (n == 0) return 0;
        *acc_len += (int)n;
    }
}

int main(int argc, char *argv[]) {
    if (argc != 4) {
        fprintf(stderr, "Usage: ./wizard <server_ip> <tcp_port> <username>\n");
        return 1;
    }

    const char *server_ip = argv[1];
    int port = atoi(argv[2]);
    strncpy(g_username, argv[3], MAX_USERNAME - 1);
    g_username[MAX_USERNAME - 1] = '\0';

    if (port < 1) {
        fprintf(stderr, "Invalid port\n");
        return 1;
    }

    g_sockfd = socket(AF_INET, SOCK_STREAM, 0);
    if (g_sockfd < 0) { perror("socket"); return 1; }

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port   = htons((uint16_t)port);
    if (inet_pton(AF_INET, server_ip, &addr.sin_addr) != 1) {
        fprintf(stderr, "Invalid IP address: %s\n", server_ip);
        return 1;
    }
    if (connect(g_sockfd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        perror("connect"); return 1;
    }

    printf("[WIZARD %s] CONNECTED server=%s:%d\n", g_username, server_ip, port);
    fflush(stdout);

    /* auto-enroll */
    char enroll[MAX_LINE];
    snprintf(enroll, sizeof(enroll), "ENROLL WIZARD %s", g_username);
    send_line(g_sockfd, enroll);
    printf("[WIZARD %s] SENT %s\n", g_username, enroll);
    fflush(stdout);

    /* SIGINT handler */
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = handle_sigint;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    sigaction(SIGINT, &sa, NULL);

    /* buffers */
    char sock_acc[MAX_LINE + 1];
    int  sock_len = 0;
    memset(sock_acc, 0, sizeof(sock_acc));

    char stdin_acc[MAX_LINE + 1];
    int  stdin_len = 0;
    memset(stdin_acc, 0, sizeof(stdin_acc));

    int done = 0;

    while (!g_sigint && !done) {
        printf("> ");
        fflush(stdout);

        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(STDIN_FILENO, &rfds);
        FD_SET(g_sockfd, &rfds);

        int ready = select(g_sockfd + 1, &rfds, NULL, NULL, NULL);
        if (ready < 0) {
            if (errno == EINTR) continue;
            break;
        }

        /* server data */
        if (FD_ISSET(g_sockfd, &rfds)) {
            char line[MAX_LINE + 1];
            int r = read_server_line(g_sockfd, line, (int)sizeof(line),
                                     sock_acc, &sock_len);
            if (r <= 0) {
                printf("\n[WIZARD %s] DISCONNECTED reason=shutdown\n", g_username);
                fflush(stdout);
                close(g_sockfd);
                g_sockfd = -1;
                return 0;
            }
            printf("[WIZARD %s] RECEIVED %s\n", g_username, line);
            fflush(stdout);

            if (strcmp(line, "OK APPARATE") == 0) {
                printf("[WIZARD %s] DISCONNECTED reason=APPARATE\n", g_username);
                fflush(stdout);
                close(g_sockfd);
                g_sockfd = -1;
                return 0;
            }
            if (strcmp(line, "TIMEOUT DISCONNECT") == 0) {
                printf("[WIZARD %s] DISCONNECTED reason=timeout\n", g_username);
                fflush(stdout);
                close(g_sockfd);
                g_sockfd = -1;
                return 0;
            }
            if (strcmp(line, "SERVER SHUTDOWN") == 0) {
                printf("[WIZARD %s] DISCONNECTED reason=shutdown\n", g_username);
                fflush(stdout);
                close(g_sockfd);
                g_sockfd = -1;
                return 0;
            }
            if (strcmp(line, "ERR HOGWARTS_FULL") == 0) {
                printf("[WIZARD %s] DISCONNECTED reason=shutdown\n", g_username);
                fflush(stdout);
                close(g_sockfd);
                g_sockfd = -1;
                return 0;
            }
        }

        /* stdin input */
        if (FD_ISSET(STDIN_FILENO, &rfds)) {
            int space = MAX_LINE - stdin_len;
            if (space <= 0) { stdin_len = 0; space = MAX_LINE; }

            ssize_t n = read(STDIN_FILENO, stdin_acc + stdin_len, (size_t)space);
            if (n <= 0) {
                done = 1;
                break;
            }
            stdin_len += (int)n;

            /* process complete lines from stdin */
            while (1) {
                char *nl = memchr(stdin_acc, '\n', (size_t)stdin_len);
                if (!nl) break;
                int pos = (int)(nl - stdin_acc);
                stdin_acc[pos] = '\0';
                if (pos > 0 && stdin_acc[pos - 1] == '\r')
                    stdin_acc[pos - 1] = '\0';

                char *cmd = stdin_acc;
                /* skip empty lines */
                if (cmd[0] != '\0') {
                    send_line(g_sockfd, cmd);
                    printf("[WIZARD %s] SENT %s\n", g_username, cmd);
                    fflush(stdout);
                }

                int consumed = pos + 1;
                stdin_len -= consumed;
                memmove(stdin_acc, stdin_acc + consumed, (size_t)stdin_len);
            }
        }
    }

    /* SIGINT or EOF — send APPARATE */
    if (g_sockfd >= 0) {
        /* print newline after ^C so prompt doesn't run into output */
        if (g_sigint) printf("\n");
        send_line(g_sockfd, "APPARATE");
        printf("[WIZARD %s] SENT APPARATE\n", g_username);
        fflush(stdout);

        /* wait briefly for server's OK APPARATE */
        char line[MAX_LINE + 1];
        int r = read_server_line(g_sockfd, line, (int)sizeof(line),
                                 sock_acc, &sock_len);
        if (r > 0) {
            printf("[WIZARD %s] RECEIVED %s\n", g_username, line);
            fflush(stdout);
        }

        printf("[WIZARD %s] DISCONNECTED reason=APPARATE\n", g_username);
        fflush(stdout);
        close(g_sockfd);
        g_sockfd = -1;
    }

    return 0;
}
