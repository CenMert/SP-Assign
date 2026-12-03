#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <unistd.h>
#include <errno.h>
#include <signal.h>
#include <time.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <sys/select.h>
#include <netinet/in.h>
#include <arpa/inet.h>

#define MAX_CLIENTS  64
#define MAX_STOCKS   256
#define LINE_MAX_SZ  512
#define USERNAME_LEN 32
#define TYPE_LEN     16
#define SYMBOL_LEN   9

/* ── per-portfolio holding ─────────────────────────────────────────────── */
typedef struct {
    char symbol[SYMBOL_LEN];
    int  qty;
} holding_t;

/* ── per-client state ───────────────────────────────────────────────────── */
typedef struct {
    int       fd;
    char      username[USERNAME_LEN];
    char      type[TYPE_LEN];          /* "TRADER" or "ANALYST" */
    char      ip[INET_ADDRSTRLEN];
    char      line_buf[LINE_MAX_SZ];
    int       line_len;
    int       discard;                 /* 1 = discard until next '\n' (TOOLONG) */
    int       joined;
    holding_t portfolio[MAX_STOCKS];
    int       port_size;
} client_t;

/* ── stock entry ────────────────────────────────────────────────────────── */
typedef struct {
    char   symbol[SYMBOL_LEN];
    double price;
} stock_t;

/* ── globals ────────────────────────────────────────────────────────────── */
static volatile sig_atomic_t g_shutdown = 0;
static client_t *clients[MAX_CLIENTS];
static int       num_clients = 0;
static stock_t   stocks[MAX_STOCKS];
static int       num_stocks  = 0;
static FILE     *logfp       = NULL;
static int       g_udp_fd    = -1;
static int       g_tcp_fd    = -1;
static int       g_udp_port  = 0;

/* ── signal handler ─────────────────────────────────────────────────────── */
static void handle_sigint(int sig) { (void)sig; g_shutdown = 1; }

/* ── dual logging (stdout + file) ───────────────────────────────────────── */
static void slog(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    fflush(stdout);
    if (logfp) {
        va_start(ap, fmt);
        vfprintf(logfp, fmt, ap);
        va_end(ap);
        fflush(logfp);
    }
}

/* ── write until all bytes sent ─────────────────────────────────────────── */
static int write_all(int fd, const char *buf, int len) {
    int sent = 0;
    while (sent < len) {
        int n = (int)write(fd, buf + sent, (size_t)(len - sent));
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        sent += n;
    }
    return sent;
}

static void send_client(client_t *c, const char *msg) {
    write_all(c->fd, msg, (int)strlen(msg));
}

/* ── stock / holding helpers ────────────────────────────────────────────── */
static stock_t *find_stock(const char *sym) {
    for (int i = 0; i < num_stocks; i++)
        if (strcmp(stocks[i].symbol, sym) == 0) return &stocks[i];
    return NULL;
}

static holding_t *find_holding(client_t *c, const char *sym) {
    for (int i = 0; i < c->port_size; i++)
        if (strcmp(c->portfolio[i].symbol, sym) == 0) return &c->portfolio[i];
    return NULL;
}

static holding_t *get_holding(client_t *c, const char *sym) {
    holding_t *h = find_holding(c, sym);
    if (h) return h;
    if (c->port_size >= MAX_STOCKS) return NULL;
    h = &c->portfolio[c->port_size++];
    strncpy(h->symbol, sym, SYMBOL_LEN - 1);
    h->symbol[SYMBOL_LEN - 1] = '\0';
    h->qty = 0;
    return h;
}

static int username_taken(const char *name) {
    for (int i = 0; i < num_clients; i++)
        if (clients[i]->joined && strcmp(clients[i]->username, name) == 0) return 1;
    return 0;
}

/* ── UDP broadcast ──────────────────────────────────────────────────────── */
static void broadcast_prices(const char *trigger) {
    char buf[8192];
    int pos = snprintf(buf, sizeof(buf), "PRICE_UPDATE");
    for (int i = 0; i < num_stocks; i++)
        pos += snprintf(buf + pos, (int)sizeof(buf) - pos,
                        " %s:%.2f", stocks[i].symbol, stocks[i].price);
    pos += snprintf(buf + pos, (int)sizeof(buf) - pos, "\n");

    struct sockaddr_in dst;
    memset(&dst, 0, sizeof(dst));
    dst.sin_family      = AF_INET;
    dst.sin_port        = htons((uint16_t)g_udp_port);
    dst.sin_addr.s_addr = inet_addr("255.255.255.255");
    sendto(g_udp_fd, buf, (size_t)pos, 0, (struct sockaddr *)&dst, sizeof(dst));

    slog("[SERVER] PRICE_BROADCAST trigger=%s\n", trigger);
}

/* ── remove a client from the array ────────────────────────────────────── */
static void remove_client(int idx, const char *reason) {
    client_t *c = clients[idx];
    slog("[SERVER] CLIENT_DISCONNECTED username=%s reason=%s\n",
         c->joined ? c->username : "(unknown)", reason);
    close(c->fd);
    free(c);
    for (int i = idx; i < num_clients - 1; i++)
        clients[i] = clients[i + 1];
    num_clients--;
}

/* ── load stocks.txt ────────────────────────────────────────────────────── */
static void load_stocks(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) { fprintf(stderr, "Cannot open %s: %s\n", path, strerror(errno)); exit(1); }
    char line[256];
    while (fgets(line, (int)sizeof(line), f) && num_stocks < MAX_STOCKS) {
        char sym[SYMBOL_LEN];
        double price;
        if (sscanf(line, "%8s %lf", sym, &price) == 2 && price > 0.0) {
            strncpy(stocks[num_stocks].symbol, sym, SYMBOL_LEN - 1);
            stocks[num_stocks].symbol[SYMBOL_LEN - 1] = '\0';
            stocks[num_stocks].price = price;
            num_stocks++;
        }
    }
    fclose(f);
}

/* ── process one complete line from a client ────────────────────────────── */
/* Returns 1 if client should be removed (sent QUIT), 0 otherwise. */
static int process_line(client_t *c, char *line) {
    /* strip \r */
    int len = (int)strlen(line);
    while (len > 0 && (line[len-1] == '\r' || line[len-1] == '\n')) line[--len] = '\0';

    /* ── not yet joined ── */
    if (!c->joined) {
        char ttype[16], uname[USERNAME_LEN];
        if (sscanf(line, "JOIN %15s %31s", ttype, uname) == 2 &&
            (strcmp(ttype, "TRADER") == 0 || strcmp(ttype, "ANALYST") == 0)) {
            if (username_taken(uname)) {
                send_client(c, "ERR JOIN name_taken\n");
                return 0;
            }
            strncpy(c->username, uname,  USERNAME_LEN - 1);
            strncpy(c->type,     ttype,  TYPE_LEN - 1);
            c->joined = 1;
            char resp[64];
            snprintf(resp, sizeof(resp), "OK JOIN %s\n", uname);
            send_client(c, resp);
            slog("[SERVER] JOIN username=%s type=%s fd=%d\n", uname, ttype, c->fd);
        } else {
            send_client(c, "ERR NOT_JOINED\n");
        }
        return 0;
    }

    /* ── QUIT ── */
    if (strcmp(line, "QUIT") == 0) {
        send_client(c, "OK QUIT\n");
        return 1;
    }

    /* ── PORTFOLIO (TRADER only) ── */
    if (strcmp(line, "PORTFOLIO") == 0) {
        if (strcmp(c->type, "ANALYST") == 0) { send_client(c, "ERR UNAUTHORIZED\n"); return 0; }
        char resp[8192];
        int pos = snprintf(resp, sizeof(resp), "OK PORTFOLIO ");
        int any = 0;
        for (int i = 0; i < c->port_size; i++) {
            if (c->portfolio[i].qty > 0) {
                pos += snprintf(resp + pos, (int)sizeof(resp) - pos,
                                "%s%s:%d", any ? "," : "",
                                c->portfolio[i].symbol, c->portfolio[i].qty);
                any = 1;
            }
        }
        if (!any) snprintf(resp, sizeof(resp), "OK PORTFOLIO EMPTY\n");
        else       snprintf(resp + pos, (int)sizeof(resp) - pos, "\n");
        send_client(c, resp);
        return 0;
    }

    /* ── BUY ── */
    {
        char sym[SYMBOL_LEN]; int qty;
        if (sscanf(line, "BUY %8s %d", sym, &qty) == 2) {
            if (strcmp(c->type, "ANALYST") == 0) { send_client(c, "ERR UNAUTHORIZED\n"); return 0; }
            stock_t *s = find_stock(sym);
            if (!s) { send_client(c, "ERR UNKNOWN_SYMBOL\n"); return 0; }
            double old = s->price;
            s->price += qty * 0.01;
            holding_t *h = get_holding(c, sym);
            if (h) h->qty += qty;
            char resp[128];
            snprintf(resp, sizeof(resp), "OK BUY %s %d %.2f\n", sym, qty, s->price);
            send_client(c, resp);
            slog("[SERVER] BUY trader=%s symbol=%s qty=%d old_price=%.2f new_price=%.2f\n",
                 c->username, sym, qty, old, s->price);
            broadcast_prices("TRADE");
            return 0;
        }
    }

    /* ── SELL ── */
    {
        char sym[SYMBOL_LEN]; int qty;
        if (sscanf(line, "SELL %8s %d", sym, &qty) == 2) {
            if (strcmp(c->type, "ANALYST") == 0) { send_client(c, "ERR UNAUTHORIZED\n"); return 0; }
            stock_t *s = find_stock(sym);
            if (!s) { send_client(c, "ERR UNKNOWN_SYMBOL\n"); return 0; }
            holding_t *h = find_holding(c, sym);
            if (!h || h->qty < qty) { send_client(c, "ERR INSUFFICIENT_SHARES\n"); return 0; }
            double old = s->price;
            s->price -= qty * 0.01;
            if (s->price < 0.01) s->price = 0.01;
            h->qty -= qty;
            char resp[128];
            snprintf(resp, sizeof(resp), "OK SELL %s %d %.2f\n", sym, qty, s->price);
            send_client(c, resp);
            slog("[SERVER] SELL trader=%s symbol=%s qty=%d old_price=%.2f new_price=%.2f\n",
                 c->username, sym, qty, old, s->price);
            broadcast_prices("TRADE");
            return 0;
        }
    }

    /* ── PRICE ── */
    {
        char sym[SYMBOL_LEN];
        if (sscanf(line, "PRICE %8s", sym) == 1) {
            stock_t *s = find_stock(sym);
            if (!s) { send_client(c, "ERR UNKNOWN_SYMBOL\n"); return 0; }
            char resp[64];
            snprintf(resp, sizeof(resp), "OK PRICE %s %.2f\n", sym, s->price);
            send_client(c, resp);
            return 0;
        }
    }

    /* ── REPORT ── */
    if (strcmp(line, "REPORT") == 0) {
        char resp[16384];
        int pos = snprintf(resp, sizeof(resp), "OK REPORT ");
        for (int i = 0; i < num_stocks; i++)
            pos += snprintf(resp + pos, (int)sizeof(resp) - pos,
                            "%s%s:%.2f", i > 0 ? "," : "",
                            stocks[i].symbol, stocks[i].price);
        snprintf(resp + pos, (int)sizeof(resp) - pos, "\n");
        send_client(c, resp);
        return 0;
    }

    /* ── LIST ── */
    if (strcmp(line, "LIST") == 0) {
        char resp[4096];
        int pos = snprintf(resp, sizeof(resp), "OK LIST ");
        int first = 1;
        for (int i = 0; i < num_clients; i++) {
            if (clients[i]->joined) {
                pos += snprintf(resp + pos, (int)sizeof(resp) - pos,
                                "%s%s", first ? "" : ",", clients[i]->username);
                first = 0;
            }
        }
        snprintf(resp + pos, (int)sizeof(resp) - pos, "\n");
        send_client(c, resp);
        return 0;
    }

    /* ── unknown ── */
    {
        char resp[LINE_MAX_SZ + 16];
        snprintf(resp, sizeof(resp), "ERR UNKNOWN %s\n", line);
        send_client(c, resp);
    }
    return 0;
}

/* ── read data from a client; returns: 0=ok, 1=QUIT, 2=hangup ─────────── */
static int handle_client_data(int idx) {
    client_t *c = clients[idx];
    char tmp[LINE_MAX_SZ];
    int n = (int)read(c->fd, tmp, sizeof(tmp));
    if (n <= 0) return 2;   /* hangup / error */

    for (int i = 0; i < n; i++) {
        char ch = tmp[i];

        if (c->discard) {
            if (ch == '\n') {
                send_client(c, "ERR TOOLONG\n");
                c->discard = 0;
            }
            continue;
        }

        if (ch == '\n') {
            c->line_buf[c->line_len] = '\0';
            int quit = process_line(c, c->line_buf);
            c->line_len = 0;
            if (quit) return 1;
        } else {
            if (c->line_len >= LINE_MAX_SZ - 1) {
                c->discard  = 1;
                c->line_len = 0;
            } else {
                c->line_buf[c->line_len++] = ch;
            }
        }
    }
    return 0;
}

/* ── main ───────────────────────────────────────────────────────────────── */
int main(int argc, char *argv[]) {
    int   tcp_port = -1, udp_port = -1;
    char *stocks_path = NULL, *log_path = NULL;

    for (int i = 1; i < argc; i++) {
        if      (!strcmp(argv[i], "-p") && i+1 < argc) tcp_port    = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-u") && i+1 < argc) udp_port    = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-s") && i+1 < argc) stocks_path = argv[++i];
        else if (!strcmp(argv[i], "-l") && i+1 < argc) log_path    = argv[++i];
    }

    if (tcp_port < 1024 || udp_port < 1024 || !stocks_path || !log_path) {
        fprintf(stderr,
                "Usage: %s -p <tcp_port> -u <udp_port> -s <stocks.txt> -l <logfile>\n",
                argv[0]);
        return 1;
    }

    logfp = fopen(log_path, "a");
    if (!logfp) { perror("fopen logfile"); return 1; }

    load_stocks(stocks_path);
    g_udp_port = udp_port;

    /* signals */
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = handle_sigint;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGINT, &sa, NULL);
    signal(SIGPIPE, SIG_IGN);

    /* TCP */
    g_tcp_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (g_tcp_fd < 0) { perror("socket(TCP)"); return 1; }
    int opt = 1;
    setsockopt(g_tcp_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
    struct sockaddr_in taddr;
    memset(&taddr, 0, sizeof(taddr));
    taddr.sin_family      = AF_INET;
    taddr.sin_addr.s_addr = INADDR_ANY;
    taddr.sin_port        = htons((uint16_t)tcp_port);
    if (bind(g_tcp_fd, (struct sockaddr *)&taddr, sizeof(taddr)) < 0) { perror("bind(TCP)"); return 1; }
    if (listen(g_tcp_fd, 16) < 0) { perror("listen"); return 1; }

    /* UDP */
    g_udp_fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (g_udp_fd < 0) { perror("socket(UDP)"); return 1; }
    setsockopt(g_udp_fd, SOL_SOCKET, SO_BROADCAST, &opt, sizeof(opt));
    setsockopt(g_udp_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    slog("[SERVER] SERVER_START tcp_port=%d udp_port=%d stocks=%d\n",
         tcp_port, udp_port, num_stocks);

    time_t last_bc = time(NULL);

    /* ── main select() loop ── */
    while (!g_shutdown) {
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(g_tcp_fd, &rfds);
        int maxfd = g_tcp_fd;
        for (int i = 0; i < num_clients; i++) {
            FD_SET(clients[i]->fd, &rfds);
            if (clients[i]->fd > maxfd) maxfd = clients[i]->fd;
        }

        time_t now = time(NULL);
        long   rem = 5 - (long)(now - last_bc);
        if (rem < 0) rem = 0;
        struct timeval tv = { rem, 0 };

        int ret = select(maxfd + 1, &rfds, NULL, NULL, &tv);
        if (ret < 0) { if (errno == EINTR) continue; break; }

        /* periodic broadcast */
        now = time(NULL);
        if (now - last_bc >= 5) {
            broadcast_prices("PERIODIC");
            last_bc = now;
        }

        if (ret == 0) continue;

        /* new connection */
        if (FD_ISSET(g_tcp_fd, &rfds)) {
            struct sockaddr_in caddr;
            socklen_t clen = sizeof(caddr);
            int cfd = accept(g_tcp_fd, (struct sockaddr *)&caddr, &clen);
            if (cfd >= 0) {
                if (num_clients < MAX_CLIENTS) {
                    client_t *c = calloc(1, sizeof(client_t));
                    if (!c) { close(cfd); }
                    else {
                        c->fd = cfd;
                        strncpy(c->ip, inet_ntoa(caddr.sin_addr), INET_ADDRSTRLEN - 1);
                        clients[num_clients++] = c;
                        slog("[SERVER] CLIENT_CONNECTED fd=%d ip=%s\n", cfd, c->ip);
                    }
                } else {
                    close(cfd);
                }
            }
        }

        /* client data (iterate backwards so remove_client is safe) */
        for (int i = num_clients - 1; i >= 0; i--) {
            if (!FD_ISSET(clients[i]->fd, &rfds)) continue;
            int r = handle_client_data(i);
            if      (r == 1) remove_client(i, "QUIT");
            else if (r == 2) remove_client(i, "hangup");
        }
    }

    /* ── shutdown ── */
    slog("[SERVER] SHUTDOWN signal=SIGINT\n");
    for (int i = 0; i < num_clients; i++) {
        send_client(clients[i], "SERVER SHUTDOWN\n");
        close(clients[i]->fd);
        free(clients[i]);
    }
    num_clients = 0;
    close(g_tcp_fd);
    close(g_udp_fd);
    slog("[SERVER] CLEANUP_DONE clients=0\n");
    if (logfp) { fclose(logfp); logfp = NULL; }
    return 0;
}
