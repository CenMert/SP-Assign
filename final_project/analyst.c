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
#include <netdb.h>

#define LINE_MAX_SZ 512

static volatile sig_atomic_t g_quit = 0;
static void handle_sigint(int sig) { (void)sig; g_quit = 1; }

static int write_all(int fd, const char *buf, int len) {
    int sent = 0;
    while (sent < len) {
        int n = (int)write(fd, buf + sent, (size_t)(len - sent));
        if (n < 0) { if (errno == EINTR) continue; return -1; }
        sent += n;
    }
    return sent;
}

/* Read server responses line-by-line until "OK QUIT" or connection closes. */
static void drain_until_quit(int sockfd, const char *username) {
    char buf[LINE_MAX_SZ]; int blen = 0;
    int done = 0;
    while (!done) {
        fd_set rfds; FD_ZERO(&rfds); FD_SET(sockfd, &rfds);
        struct timeval tv = { 2, 0 };
        if (select(sockfd + 1, &rfds, NULL, NULL, &tv) <= 0) break;
        char tmp[LINE_MAX_SZ];
        int n = (int)read(sockfd, tmp, sizeof(tmp));
        if (n <= 0) break;
        for (int i = 0; i < n && !done; i++) {
            char ch = tmp[i];
            if (ch == '\n') {
                buf[blen] = '\0';
                int l = (int)strlen(buf);
                while (l > 0 && buf[l-1] == '\r') buf[--l] = '\0';
                printf("[ANALYST %s] RECEIVED %s\n", username, buf);
                fflush(stdout);
                if (strcmp(buf, "OK QUIT") == 0) done = 1;
                blen = 0;
            } else if (blen < LINE_MAX_SZ - 1) {
                buf[blen++] = ch;
            }
        }
    }
}

int main(int argc, char *argv[]) {
    if (argc != 4) {
        fprintf(stderr, "Usage: %s <server_ip> <tcp_port> <username>\n", argv[0]);
        return 1;
    }
    const char *server_ip = argv[1];
    int         tcp_port  = atoi(argv[2]);
    const char *username  = argv[3];

    if (tcp_port < 1024) { fprintf(stderr, "Port must be >= 1024\n"); return 1; }

    int sockfd = socket(AF_INET, SOCK_STREAM, 0);
    if (sockfd < 0) { perror("socket"); return 1; }

    struct sockaddr_in saddr;
    memset(&saddr, 0, sizeof(saddr));
    saddr.sin_family = AF_INET;
    saddr.sin_port   = htons((uint16_t)tcp_port);
    struct addrinfo hints, *res;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(server_ip, NULL, &hints, &res) != 0) {
        fprintf(stderr, "Invalid server IP: %s\n", server_ip); return 1;
    }
    saddr.sin_addr = ((struct sockaddr_in *)res->ai_addr)->sin_addr;
    freeaddrinfo(res);
    if (connect(sockfd, (struct sockaddr *)&saddr, sizeof(saddr)) < 0) {
        perror("connect"); return 1;
    }

    printf("[ANALYST %s] CONNECTED server=%s:%d\n", username, server_ip, tcp_port);
    fflush(stdout);

    char join_msg[LINE_MAX_SZ];
    snprintf(join_msg, sizeof(join_msg), "JOIN ANALYST %s\n", username);
    write_all(sockfd, join_msg, (int)strlen(join_msg));
    printf("[ANALYST %s] SENT JOIN\n", username);
    fflush(stdout);

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = handle_sigint;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGINT, &sa, NULL);
    signal(SIGPIPE, SIG_IGN);

    char srv_buf[LINE_MAX_SZ]; int srv_len = 0;
    char in_buf[LINE_MAX_SZ];  int in_len  = 0;

    while (!g_quit) {
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(STDIN_FILENO, &rfds);
        FD_SET(sockfd, &rfds);

        int ret = select(sockfd + 1, &rfds, NULL, NULL, NULL);
        if (ret < 0) { if (errno == EINTR) continue; break; }

        /* data from server */
        if (FD_ISSET(sockfd, &rfds)) {
            char tmp[LINE_MAX_SZ];
            int n = (int)read(sockfd, tmp, sizeof(tmp));
            if (n <= 0) {
                printf("[ANALYST %s] DISCONNECTED reason=shutdown\n", username);
                fflush(stdout);
                close(sockfd);
                return 0;
            }
            for (int i = 0; i < n; i++) {
                char ch = tmp[i];
                if (ch == '\n') {
                    srv_buf[srv_len] = '\0';
                    int l = (int)strlen(srv_buf);
                    while (l > 0 && srv_buf[l-1] == '\r') srv_buf[--l] = '\0';
                    printf("[ANALYST %s] RECEIVED %s\n", username, srv_buf);
                    fflush(stdout);
                    if (strcmp(srv_buf, "SERVER SHUTDOWN") == 0) {
                        printf("[ANALYST %s] DISCONNECTED reason=shutdown\n", username);
                        fflush(stdout);
                        close(sockfd);
                        return 0;
                    }
                    srv_len = 0;
                } else if (srv_len < LINE_MAX_SZ - 1) {
                    srv_buf[srv_len++] = ch;
                }
            }
        }

        /* data from stdin */
        if (FD_ISSET(STDIN_FILENO, &rfds)) {
            char tmp[LINE_MAX_SZ];
            int n = (int)read(STDIN_FILENO, tmp, sizeof(tmp));
            if (n <= 0) {
                /* Ctrl+D: send QUIT, drain all responses until OK QUIT */
                char quit_msg[] = "QUIT\n";
                write_all(sockfd, quit_msg, (int)strlen(quit_msg));
                printf("[ANALYST %s] SENT QUIT\n", username);
                fflush(stdout);
                drain_until_quit(sockfd, username);
                printf("[ANALYST %s] DISCONNECTED reason=QUIT\n", username);
                fflush(stdout);
                close(sockfd);
                return 0;
            }
            for (int i = 0; i < n; i++) {
                char ch = tmp[i];
                if (ch == '\n') {
                    in_buf[in_len] = '\0';
                    int l = (int)strlen(in_buf);
                    while (l > 0 && in_buf[l-1] == '\r') in_buf[--l] = '\0';
                    if (l == 0) { in_len = 0; continue; }
                    char line[LINE_MAX_SZ + 2];
                    snprintf(line, sizeof(line), "%s\n", in_buf);
                    write_all(sockfd, line, (int)strlen(line));
                    printf("[ANALYST %s] SENT %s\n", username, in_buf);
                    fflush(stdout);
                    in_len = 0;
                } else if (in_len < LINE_MAX_SZ - 1) {
                    in_buf[in_len++] = ch;
                }
            }
        }
    }

    /* SIGINT path */
    if (g_quit) {
        char quit_msg[] = "QUIT\n";
        write_all(sockfd, quit_msg, (int)strlen(quit_msg));
        printf("[ANALYST %s] SENT QUIT\n", username);
        drain_until_quit(sockfd, username);
        printf("[ANALYST %s] DISCONNECTED reason=QUIT\n", username);
        fflush(stdout);
    }

    close(sockfd);
    return 0;
}
