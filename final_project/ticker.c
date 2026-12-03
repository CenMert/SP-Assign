#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>

#define BUF_SIZE 8192

static volatile sig_atomic_t g_stop = 0;
static void handle_sigint(int sig) { (void)sig; g_stop = 1; }

int main(int argc, char *argv[]) {
    if (argc != 2) {
        fprintf(stderr, "Usage: %s <udp_port>\n", argv[0]);
        return 1;
    }
    int udp_port = atoi(argv[1]);
    if (udp_port < 1024) {
        fprintf(stderr, "Port must be >= 1024\n");
        return 1;
    }

    int sockfd = socket(AF_INET, SOCK_DGRAM, 0);
    if (sockfd < 0) { perror("socket"); return 1; }

    int opt = 1;
    setsockopt(sockfd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
    setsockopt(sockfd, SOL_SOCKET, SO_BROADCAST, &opt, sizeof(opt));

    struct sockaddr_in baddr;
    memset(&baddr, 0, sizeof(baddr));
    baddr.sin_family      = AF_INET;
    baddr.sin_port        = htons((uint16_t)udp_port);
    baddr.sin_addr.s_addr = INADDR_ANY;

    if (bind(sockfd, (struct sockaddr *)&baddr, sizeof(baddr)) < 0) {
        perror("bind");
        return 1;
    }

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = handle_sigint;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGINT, &sa, NULL);

    printf("[TICKER] LISTENING udp_port=%d\n", udp_port);
    fflush(stdout);

    char buf[BUF_SIZE];
    while (!g_stop) {
        struct sockaddr_in src;
        socklen_t slen = sizeof(src);
        int n = (int)recvfrom(sockfd, buf, sizeof(buf) - 1, 0,
                              (struct sockaddr *)&src, &slen);
        if (n < 0) {
            if (errno == EINTR) continue;
            break;
        }
        buf[n] = '\0';
        /* strip trailing newline */
        int l = n;
        while (l > 0 && (buf[l-1] == '\n' || buf[l-1] == '\r')) buf[--l] = '\0';

        printf("[TICKER] RECEIVED %s\n", buf);
        fflush(stdout);
    }

    close(sockfd);
    return 0;
}
