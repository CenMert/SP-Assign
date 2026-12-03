#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <ctype.h>
#include <time.h>
#include <signal.h>
#include <stdarg.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <sys/select.h>
#include <netinet/in.h>
#include <arpa/inet.h>

#include "common.h"

/* ------------------------------------------------------------------ globals */

static ingredient_t  g_ingredients[MAX_INGREDIENTS];
static int           g_num_ingredients = 0;

static client_t     *g_clients = NULL;
static int           g_max_clients = 0;
static int           g_num_clients = 0;
static int           g_timeout_sec = 0;

static int           g_listen_fd = -1;
static FILE         *g_logfp    = NULL;

static volatile sig_atomic_t g_shutdown = 0;

/* ------------------------------------------------------------------ logging */

static void log_event(const char *fmt, ...) {
    if (!g_logfp) return;
    time_t now = time(NULL);
    struct tm *tm_info = localtime(&now);
    char ts[32];
    strftime(ts, sizeof(ts), "%Y-%m-%d %H:%M:%S", tm_info);
    fprintf(g_logfp, "[%s] ", ts);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(g_logfp, fmt, ap);
    va_end(ap);
    fputc('\n', g_logfp);
    fflush(g_logfp);
}

/* -------------------------------------------------------- signal handler */

static void handle_sigint(int sig) {
    (void)sig;
    g_shutdown = 1;
}

/* -------------------------------------------------------- ingredients */

static int load_ingredients(const char *path) {
    FILE *fp = fopen(path, "r");
    if (!fp) { perror(path); return -1; }
    char line[256];
    while (fgets(line, (int)sizeof(line), fp)) {
        char name[MAX_INGREDIENT_NAME];
        long qty;
        if (sscanf(line, "%16s %ld", name, &qty) != 2) continue;
        if (qty <= 0) continue;
        int valid = 1;
        for (int i = 0; name[i]; i++) {
            if (!isupper((unsigned char)name[i]) &&
                !isdigit((unsigned char)name[i]) &&
                name[i] != '_') { valid = 0; break; }
        }
        if (!valid) continue;
        if (g_num_ingredients >= MAX_INGREDIENTS) break;
        strncpy(g_ingredients[g_num_ingredients].name, name,
                MAX_INGREDIENT_NAME - 1);
        g_ingredients[g_num_ingredients].name[MAX_INGREDIENT_NAME - 1] = '\0';
        g_ingredients[g_num_ingredients].qty = qty;
        g_num_ingredients++;
    }
    fclose(fp);
    return g_num_ingredients;
}

static int find_ingredient(const char *name) {
    for (int i = 0; i < g_num_ingredients; i++)
        if (strcmp(g_ingredients[i].name, name) == 0) return i;
    return -1;
}

/* -------------------------------------------------------- listen socket */

static int init_listen_socket(int port) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) { perror("socket"); return -1; }
    int opt = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family      = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port        = htons((uint16_t)port);
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        perror("bind"); close(fd); return -1;
    }
    if (listen(fd, 16) < 0) { perror("listen"); close(fd); return -1; }
    return fd;
}

/* -------------------------------------------------------- client slots */

static int find_free_slot(void) {
    for (int i = 0; i < g_max_clients; i++)
        if (g_clients[i].fd == -1) return i;
    return -1;
}

static void init_client_slot(int idx, int fd) {
    client_t *c = &g_clients[idx];
    memset(c, 0, sizeof(*c));
    c->fd          = fd;
    c->last_active = time(NULL);
}

static void disconnect_client(int idx, const char *reason) {
    client_t *c = &g_clients[idx];
    if (c->fd < 0) return;
    log_event("CLIENT_DISCONNECTED username=%s reason=%s",
              c->username[0] ? c->username : "(none)", reason);
    close(c->fd);
    c->fd = -1;
    g_num_clients--;
}

static int username_taken(const char *uname) {
    for (int i = 0; i < g_max_clients; i++) {
        if (g_clients[i].fd < 0) continue;
        if (g_clients[i].username[0] == '\0') continue;
        if (strcmp(g_clients[i].username, uname) == 0) return 1;
    }
    return 0;
}

/* -------------------------------------------------------- spellbook helpers */

static int find_spellbook_entry(client_t *c, const char *name) {
    for (int i = 0; i < c->spellbook_count; i++)
        if (strcmp(c->spellbook[i].name, name) == 0) return i;
    return -1;
}

/* -------------------------------------------------------- command handlers */

static void handle_enroll(int idx) {
    client_t *c = &g_clients[idx];

    if (c->username[0] != '\0') {
        send_line(c->fd, "ERR UNKNOWN ENROLL");
        return;
    }

    char *type_tok = strtok(NULL, " ");
    char *uname    = strtok(NULL, " ");

    if (!type_tok || !uname) {
        send_line(c->fd, "ERR UNKNOWN ENROLL");
        return;
    }

    if (strcmp(type_tok, "WIZARD") != 0 && strcmp(type_tok, "PROFESSOR") != 0) {
        send_line(c->fd, "ERR UNKNOWN ENROLL");
        return;
    }

    if (strlen(uname) >= MAX_USERNAME) {
        send_line(c->fd, "ERR UNKNOWN ENROLL");
        return;
    }

    if (username_taken(uname)) {
        send_line(c->fd, "ERR ENROLL name_taken");
        return;
    }

    strncpy(c->username, uname, MAX_USERNAME - 1);
    c->username[MAX_USERNAME - 1] = '\0';
    strncpy(c->type, type_tok, MAX_TYPE - 1);
    c->type[MAX_TYPE - 1] = '\0';

    log_event("ENROLL username=%s type=%s fd=%d", c->username, c->type, c->fd);

    char resp[MAX_LINE];
    snprintf(resp, sizeof(resp), "OK ENROLL %s", c->username);
    send_line(c->fd, resp);
}

static void handle_brew(int idx) {
    client_t *c = &g_clients[idx];

    if (strcmp(c->type, "WIZARD") != 0) {
        send_line(c->fd, "ERR UNAUTHORIZED");
        return;
    }

    char *iname = strtok(NULL, " ");
    char *sqty  = strtok(NULL, " ");

    if (!iname || !sqty) {
        send_line(c->fd, "ERR UNKNOWN BREW");
        return;
    }

    char *end;
    long qty = strtol(sqty, &end, 10);
    if (end == sqty || *end != '\0' || qty <= 0) {
        send_line(c->fd, "ERR UNKNOWN BREW");
        return;
    }

    int ing_idx = find_ingredient(iname);
    if (ing_idx < 0) {
        send_line(c->fd, "ERR UNKNOWN_INGREDIENT");
        return;
    }

    long old_qty = g_ingredients[ing_idx].qty;
    g_ingredients[ing_idx].qty += qty;
    long new_qty = g_ingredients[ing_idx].qty;

    int sb = find_spellbook_entry(c, iname);
    if (sb < 0) {
        if (c->spellbook_count < MAX_SPELLBOOK) {
            strncpy(c->spellbook[c->spellbook_count].name, iname,
                    MAX_INGREDIENT_NAME - 1);
            c->spellbook[c->spellbook_count].name[MAX_INGREDIENT_NAME - 1] = '\0';
            c->spellbook[c->spellbook_count].qty = qty;
            c->spellbook_count++;
        }
    } else {
        c->spellbook[sb].qty += qty;
    }

    char resp[MAX_LINE];
    snprintf(resp, sizeof(resp), "OK BREW %s %ld %ld", iname, qty, new_qty);
    send_line(c->fd, resp);
    log_event("BREW wizard=%s ingredient=%s qty=%ld old_qty=%ld new_qty=%ld",
              c->username, iname, qty, old_qty, new_qty);
}

static void handle_consume(int idx) {
    client_t *c = &g_clients[idx];

    if (strcmp(c->type, "WIZARD") != 0) {
        send_line(c->fd, "ERR UNAUTHORIZED");
        return;
    }

    char *iname = strtok(NULL, " ");
    char *sqty  = strtok(NULL, " ");

    if (!iname || !sqty) {
        send_line(c->fd, "ERR UNKNOWN CONSUME");
        return;
    }

    char *end;
    long qty = strtol(sqty, &end, 10);
    if (end == sqty || *end != '\0' || qty <= 0) {
        send_line(c->fd, "ERR UNKNOWN CONSUME");
        return;
    }

    int ing_idx = find_ingredient(iname);
    if (ing_idx < 0) {
        send_line(c->fd, "ERR UNKNOWN_INGREDIENT");
        return;
    }

    int sb = find_spellbook_entry(c, iname);
    if (sb < 0 || c->spellbook[sb].qty < qty) {
        send_line(c->fd, "ERR INSUFFICIENT_INGREDIENTS");
        return;
    }

    if (g_ingredients[ing_idx].qty < qty) {
        send_line(c->fd, "ERR INSUFFICIENT_INGREDIENTS");
        return;
    }

    long old_qty = g_ingredients[ing_idx].qty;
    g_ingredients[ing_idx].qty -= qty;
    c->spellbook[sb].qty       -= qty;
    long new_qty = g_ingredients[ing_idx].qty;

    char resp[MAX_LINE];
    snprintf(resp, sizeof(resp), "OK CONSUME %s %ld %ld", iname, qty, new_qty);
    send_line(c->fd, resp);
    log_event("CONSUME wizard=%s ingredient=%s qty=%ld old_qty=%ld new_qty=%ld",
              c->username, iname, qty, old_qty, new_qty);
}

static void handle_spellbook(int idx) {
    client_t *c = &g_clients[idx];

    if (strcmp(c->type, "WIZARD") != 0) {
        send_line(c->fd, "ERR UNAUTHORIZED");
        return;
    }

    char resp[4096];
    int  pos   = snprintf(resp, sizeof(resp), "OK SPELLBOOK ");
    int  first = 1;

    for (int i = 0; i < c->spellbook_count; i++) {
        if (c->spellbook[i].qty <= 0) continue;
        if (!first) {
            if (pos < (int)sizeof(resp) - 1) resp[pos++] = ',';
        }
        int written = snprintf(resp + pos, sizeof(resp) - (size_t)pos - 2,
                               "%s:%ld",
                               c->spellbook[i].name,
                               c->spellbook[i].qty);
        if (written > 0) pos += written;
        first = 0;
    }

    if (first) {
        strcpy(resp, "OK SPELLBOOK EMPTY");
        pos = (int)strlen(resp);
    }

    resp[pos++] = '\n';
    write_all(c->fd, resp, (size_t)pos);
}

static void handle_inspect(int idx) {
    client_t *c = &g_clients[idx];

    if (strcmp(c->type, "PROFESSOR") != 0) {
        send_line(c->fd, "ERR UNAUTHORIZED");
        return;
    }

    char *iname = strtok(NULL, " ");
    if (!iname) {
        send_line(c->fd, "ERR UNKNOWN INSPECT");
        return;
    }

    int ing_idx = find_ingredient(iname);
    if (ing_idx < 0) {
        send_line(c->fd, "ERR UNKNOWN_INGREDIENT");
        return;
    }

    char resp[MAX_LINE];
    snprintf(resp, sizeof(resp), "OK INSPECT %s %ld",
             iname, g_ingredients[ing_idx].qty);
    send_line(c->fd, resp);
    log_event("INSPECT professor=%s ingredient=%s qty=%ld",
              c->username, iname, g_ingredients[ing_idx].qty);
}

static void handle_scroll(int idx) {
    client_t *c = &g_clients[idx];

    if (strcmp(c->type, "PROFESSOR") != 0) {
        send_line(c->fd, "ERR UNAUTHORIZED");
        return;
    }

    char resp[4096];
    int  pos   = snprintf(resp, sizeof(resp), "OK SCROLL ");
    int  first = 1;

    for (int i = 0; i < g_num_ingredients; i++) {
        if (!first) {
            if (pos < (int)sizeof(resp) - 1) resp[pos++] = ',';
        }
        int written = snprintf(resp + pos, sizeof(resp) - (size_t)pos - 2,
                               "%s:%ld",
                               g_ingredients[i].name,
                               g_ingredients[i].qty);
        if (written > 0) pos += written;
        first = 0;
    }

    resp[pos++] = '\n';
    write_all(c->fd, resp, (size_t)pos);
    log_event("SCROLL professor=%s ingredients=%d", c->username, g_num_ingredients);
}

static void handle_roster(int idx) {
    client_t *c = &g_clients[idx];

    if (strcmp(c->type, "PROFESSOR") != 0) {
        send_line(c->fd, "ERR UNAUTHORIZED");
        return;
    }

    char resp[4096];
    int  pos   = snprintf(resp, sizeof(resp), "OK ROSTER ");
    int  first = 1;
    int  count = 0;

    for (int i = 0; i < g_max_clients; i++) {
        if (g_clients[i].fd < 0) continue;
        if (g_clients[i].username[0] == '\0') continue;
        if (!first) {
            if (pos < (int)sizeof(resp) - 1) resp[pos++] = ',';
        }
        int written = snprintf(resp + pos, sizeof(resp) - (size_t)pos - 2,
                               "%s", g_clients[i].username);
        if (written > 0) pos += written;
        first = 0;
        count++;
    }

    resp[pos++] = '\n';
    write_all(c->fd, resp, (size_t)pos);
    log_event("ROSTER professor=%s clients=%d", c->username, count);
}

static void handle_apparate(int idx) {
    client_t *c = &g_clients[idx];
    send_line(c->fd, "OK APPARATE");
    disconnect_client(idx, "APPARATE");
}

/* -------------------------------------------------------- dispatch */

static void dispatch_command(int idx, char *line) {
    client_t *c = &g_clients[idx];

    char *cmd = strtok(line, " ");
    if (!cmd) return;

    if (strcmp(cmd, "ENROLL") == 0) {
        handle_enroll(idx);
        return;
    }

    /* APPARATE is allowed even before enrollment (e.g. after failed ENROLL) */
    if (strcmp(cmd, "APPARATE") == 0) {
        handle_apparate(idx);
        return;
    }

    if (c->username[0] == '\0') {
        send_line(c->fd, "ERR NOT_ENROLLED");
        return;
    }

    if      (strcmp(cmd, "BREW")      == 0) handle_brew(idx);
    else if (strcmp(cmd, "CONSUME")   == 0) handle_consume(idx);
    else if (strcmp(cmd, "SPELLBOOK") == 0) handle_spellbook(idx);
    else if (strcmp(cmd, "INSPECT")   == 0) handle_inspect(idx);
    else if (strcmp(cmd, "SCROLL")    == 0) handle_scroll(idx);
    else if (strcmp(cmd, "ROSTER")    == 0) handle_roster(idx);
    else if (strcmp(cmd, "APPARATE")  == 0) handle_apparate(idx);
    else {
        char resp[MAX_LINE];
        snprintf(resp, sizeof(resp), "ERR UNKNOWN %s", cmd);
        send_line(c->fd, resp);
    }
}

/* -------------------------------------------------------- client data */

static void handle_client_data(int idx) {
    client_t *c = &g_clients[idx];
    int space = MAX_LINE - c->buf_len;

    if (space <= 0) {
        send_line(c->fd, "ERR TOOLONG");
        c->buf_len = 0;
        return;
    }

    ssize_t n = read(c->fd, c->line_buf + c->buf_len, (size_t)space);
    if (n <= 0) {
        disconnect_client(idx, "hangup");
        return;
    }
    c->buf_len    += (int)n;
    c->last_active = time(NULL);

    while (1) {
        char *nl = memchr(c->line_buf, '\n', (size_t)c->buf_len);
        if (!nl) break;

        int pos = (int)(nl - c->line_buf);

        if (pos >= MAX_LINE) {
            send_line(c->fd, "ERR TOOLONG");
        } else {
            c->line_buf[pos] = '\0';
            if (pos > 0 && c->line_buf[pos - 1] == '\r')
                c->line_buf[pos - 1] = '\0';
            if (c->fd >= 0)   /* may have been closed by a prior line in same read */
                dispatch_command(idx, c->line_buf);
        }

        int consumed = pos + 1;
        c->buf_len -= consumed;
        memmove(c->line_buf, c->line_buf + consumed, (size_t)c->buf_len);

        if (c->fd < 0) break;  /* client disconnected mid-loop */
    }

    if (c->buf_len == MAX_LINE && c->fd >= 0) {
        send_line(c->fd, "ERR TOOLONG");
        c->buf_len = 0;
    }
}

/* -------------------------------------------------------- usage */

static void usage(const char *prog) {
    fprintf(stderr,
            "Usage: %s -p <tcp_port> -s <ingredients.txt> "
            "-l <logfile> -n <max_clients> -t <timeout>\n",
            prog);
}

/* -------------------------------------------------------- main */

int main(int argc, char *argv[]) {
    int   port        = -1;
    int   max_clients = -1;
    int   timeout_sec = -1;
    char *ing_path    = NULL;
    char *log_path    = NULL;

    int opt;
    while ((opt = getopt(argc, argv, "p:s:l:n:t:")) != -1) {
        switch (opt) {
        case 'p': port        = atoi(optarg); break;
        case 's': ing_path    = optarg;       break;
        case 'l': log_path    = optarg;       break;
        case 'n': max_clients = atoi(optarg); break;
        case 't': timeout_sec = atoi(optarg); break;
        default:  usage(argv[0]); return 1;
        }
    }

    if (port < 1024 || !ing_path || !log_path || max_clients < 1 || timeout_sec < 1) {
        usage(argv[0]);
        return 1;
    }

    if (load_ingredients(ing_path) < 0) return 1;

    g_logfp = fopen(log_path, "a");
    if (!g_logfp) { perror(log_path); return 1; }

    g_max_clients = max_clients;
    g_timeout_sec = timeout_sec;
    g_clients     = calloc((size_t)max_clients, sizeof(client_t));
    if (!g_clients) { perror("calloc"); return 1; }
    for (int i = 0; i < max_clients; i++) g_clients[i].fd = -1;

    g_listen_fd = init_listen_socket(port);
    if (g_listen_fd < 0) return 1;

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = handle_sigint;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    sigaction(SIGINT, &sa, NULL);

    log_event("SERVER_STARTED port=%d max_clients=%d timeout=%d ingredients=%d",
              port, max_clients, timeout_sec, g_num_ingredients);
    printf("Hogwarts is ready. Port: %d | Max Clients: %d | Timeout: %ds\n",
           port, max_clients, timeout_sec);
    fflush(stdout);

    /* ---- main loop ---- */
    while (!g_shutdown) {

        /* STEP 1 — process idle timeouts */
        time_t now        = time(NULL);
        int    next_sec   = timeout_sec;
        int    has_client = 0;

        for (int i = 0; i < max_clients; i++) {
            if (g_clients[i].fd < 0) continue;
            has_client = 1;
            int elapsed = (int)(now - g_clients[i].last_active);
            if (elapsed >= timeout_sec) {
                send_line(g_clients[i].fd, "TIMEOUT DISCONNECT");
                log_event("TIMEOUT username=%s fd=%d elapsed=%ds",
                          g_clients[i].username[0] ? g_clients[i].username : "(none)",
                          g_clients[i].fd, elapsed);
                disconnect_client(i, "timeout");
            } else {
                int remaining = timeout_sec - elapsed;
                if (remaining < next_sec) next_sec = remaining;
            }
        }

        /* STEP 2 — build fd_set */
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(g_listen_fd, &rfds);
        int maxfd = g_listen_fd;

        for (int i = 0; i < max_clients; i++) {
            if (g_clients[i].fd < 0) continue;
            FD_SET(g_clients[i].fd, &rfds);
            if (g_clients[i].fd > maxfd) maxfd = g_clients[i].fd;
        }

        /* STEP 3 — timeout */
        struct timeval tv;
        tv.tv_sec  = has_client ? (long)next_sec : 60L;
        tv.tv_usec = 0;

        /* STEP 4 — select */
        int ready = select(maxfd + 1, &rfds, NULL, NULL, &tv);
        if (ready < 0) {
            if (errno == EINTR) continue;
            perror("select");
            break;
        }
        if (ready == 0) continue;

        /* STEP 5 — new connection */
        if (FD_ISSET(g_listen_fd, &rfds)) {
            struct sockaddr_in caddr;
            socklen_t caddrlen = sizeof(caddr);
            int newfd = accept(g_listen_fd,
                               (struct sockaddr *)&caddr, &caddrlen);
            if (newfd < 0) {
                if (errno != EINTR && errno != EWOULDBLOCK)
                    perror("accept");
            } else {
                char ip[INET_ADDRSTRLEN];
                inet_ntop(AF_INET, &caddr.sin_addr, ip, sizeof(ip));

                if (g_num_clients >= max_clients) {
                    log_event("REJECTED fd=%d ip=%s reason=HOGWARTS_FULL", newfd, ip);
                    send_line(newfd, "ERR HOGWARTS_FULL");
                    close(newfd);
                } else {
                    int slot = find_free_slot();
                    init_client_slot(slot, newfd);
                    g_num_clients++;
                    log_event("CLIENT_CONNECTED fd=%d ip=%s", newfd, ip);
                }
            }
        }

        /* STEP 6 — service existing clients */
        for (int i = 0; i < max_clients; i++) {
            if (g_clients[i].fd < 0) continue;
            if (FD_ISSET(g_clients[i].fd, &rfds))
                handle_client_data(i);
        }
    }

    /* ---- shutdown sequence ---- */
    for (int i = 0; i < max_clients; i++) {
        if (g_clients[i].fd < 0) continue;
        send_line(g_clients[i].fd, "SERVER SHUTDOWN");
        close(g_clients[i].fd);
        g_clients[i].fd = -1;
    }
    close(g_listen_fd);
    g_listen_fd = -1;

    log_event("SHUTDOWN signal=SIGINT");
    log_event("CLEANUP_DONE clients=0");
    fclose(g_logfp);
    free(g_clients);

    return 0;
}
