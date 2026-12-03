#define _POSIX_C_SOURCE 200809L

#include "types.h"
#include "queue.h"
#include "courier.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>
#include <pthread.h>
#include <stdatomic.h>

/* ── Global definitions ─────────────────────────────────────────────────── */
volatile sig_atomic_t g_shutdown        = 0;
pthread_mutex_t       log_mutex         = PTHREAD_MUTEX_INITIALIZER;
pqueue_t              g_queue;
_Atomic long          completed_orders  = 0;
_Atomic long          cancelled_orders  = 0;
_Atomic long          total_delivery_time = 0;

/* ── Argument parsing ────────────────────────────────────────────────────── */
static void usage(const char *prog) {
    fprintf(stderr,
            "Usage: %s -n <num_couriers> -i <orders.txt> -s <stats.txt>\n",
            prog);
}

static int parse_args(int argc, char *argv[], config_t *cfg) {
    memset(cfg, 0, sizeof(*cfg));
    int opt, got_n = 0, got_i = 0, got_s = 0;
    while ((opt = getopt(argc, argv, "n:i:s:")) != -1) {
        switch (opt) {
        case 'n':
            cfg->n_couriers = atoi(optarg);
            got_n = 1;
            break;
        case 'i':
            strncpy(cfg->input_file, optarg, sizeof(cfg->input_file) - 1);
            got_i = 1;
            break;
        case 's':
            strncpy(cfg->stats_file, optarg, sizeof(cfg->stats_file) - 1);
            got_s = 1;
            break;
        default:
            return -1;
        }
    }
    if (!got_n || !got_i || !got_s || cfg->n_couriers < 1)
        return -1;
    return 0;
}

/* ── Order loading ───────────────────────────────────────────────────────── */
static int load_orders(const char *path) {
    FILE *fp = fopen(path, "r");
    if (!fp) {
        fprintf(stderr, "Error: cannot open input file: %s\n", path);
        return -1;
    }
    char line[512];
    while (fgets(line, sizeof(line), fp)) {
        order_t o;
        char    pstr[16];
        memset(&o, 0, sizeof(o));
        if (sscanf(line, "%d %32s %15s %d", &o.id, o.name, pstr, &o.duration) != 4)
            continue;
        if (o.duration <= 0)
            continue;
        if      (strcmp(pstr, "EXPRESS")  == 0) o.priority = PRIORITY_EXPRESS;
        else if (strcmp(pstr, "STANDARD") == 0) o.priority = PRIORITY_STANDARD;
        else if (strcmp(pstr, "ECONOMY")  == 0) o.priority = PRIORITY_ECONOMY;
        else continue;
        pqueue_push(&g_queue, &o);
    }
    fclose(fp);
    return 0;
}

/* ── SIGINT watcher thread ───────────────────────────────────────────────── */
static void *sigwait_fn(void *arg) {
    (void)arg;
    sigset_t set;
    sigemptyset(&set);
    sigaddset(&set, SIGINT);
    sigaddset(&set, SIGUSR1);

    int sig = 0;
    if (sigwait(&set, &sig) != 0 || sig != SIGINT)
        return NULL;    /* cancelled (SIGUSR1) or error */

    /* Disable cancellation now that we own the shutdown sequence */
    pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, NULL);

    /* Step 1: drain queue atomically */
    pthread_mutex_lock(&g_queue.mutex);
    g_shutdown = 1;
    int      pending = g_queue.count;
    order_t *buf     = pending > 0
                       ? malloc((size_t)pending * sizeof(order_t))
                       : NULL;
    for (int i = 0; i < pending; i++)
        buf[i] = pqueue_pop_locked(&g_queue);
    g_queue.done = 1;
    pthread_cond_broadcast(&g_queue.cond);
    pthread_mutex_unlock(&g_queue.mutex);

    /* Step 2: log (no queue_mutex held — avoids lock-order inversion) */
    pthread_mutex_lock(&log_mutex);
    printf("[CARGOGTU] SIGINT_RECEIVED pending_orders=%d\n", pending);
    fflush(stdout);
    pthread_mutex_unlock(&log_mutex);

    for (int i = 0; i < pending; i++) {
        pthread_mutex_lock(&log_mutex);
        printf("[CARGOGTU] ORDER_CANCELLED id=%d recipient=%s priority=%s\n",
               buf[i].id, buf[i].name, priority_str(buf[i].priority));
        fflush(stdout);
        pthread_mutex_unlock(&log_mutex);
        atomic_fetch_add(&cancelled_orders, 1);
    }
    free(buf);
    return NULL;
}

/* ── Statistics file ─────────────────────────────────────────────────────── */
static void write_stats(const config_t *cfg,
                        courier_arg_t  *couriers,
                        int             n,
                        int             total_orders) {
    FILE *fp = fopen(cfg->stats_file, "w");
    if (!fp) {
        fprintf(stderr, "Error: cannot open stats file: %s\n", cfg->stats_file);
        return;
    }
    long comp  = atomic_load(&completed_orders);
    long canc  = atomic_load(&cancelled_orders);
    long ttime = atomic_load(&total_delivery_time);
    long avg   = (comp > 0) ? ttime / comp : 0;

    fprintf(fp, "SHIFT_SUMMARY\n");
    fprintf(fp, "Total orders : %d\n",   total_orders);
    fprintf(fp, "Completed    : %ld\n",  comp);
    fprintf(fp, "Cancelled    : %ld\n",  canc);
    fprintf(fp, "Total time   : %ldms\n", ttime);
    fprintf(fp, "Avg per order: %ldms\n", avg);
    fprintf(fp, "COURIER_STATS\n");
    for (int i = 0; i < n; i++) {
        fprintf(fp, "Courier-%d completed=%ld total_time=%ldms\n",
                couriers[i].id, couriers[i].completed, couriers[i].total_time_ms);
    }
    fclose(fp);
}

/* ── main ────────────────────────────────────────────────────────────────── */
int main(int argc, char *argv[]) {
    config_t cfg;
    if (parse_args(argc, argv, &cfg) != 0) {
        usage(argv[0]);
        return 1;
    }

    pqueue_init(&g_queue, 64);

    if (load_orders(cfg.input_file) != 0) {
        pqueue_destroy(&g_queue);
        return 1;
    }

    int total_orders = g_queue.count;

    /* If no valid orders, mark done so couriers exit immediately */
    if (total_orders == 0)
        g_queue.done = 1;

    /* Log SHIFT_START, then ORDER_QUEUED in file order (before sort) */
    printf("[CARGOGTU] SHIFT_START couriers=%d orders=%d\n",
           cfg.n_couriers, total_orders);
    fflush(stdout);

    for (int i = 0; i < total_orders; i++) {
        printf("[CARGOGTU] ORDER_QUEUED id=%d recipient=%s priority=%s duration=%d\n",
               g_queue.orders[i].id,
               g_queue.orders[i].name,
               priority_str(g_queue.orders[i].priority),
               g_queue.orders[i].duration);
        fflush(stdout);
    }

    /* Sort: after this, orders[count-1] = highest priority */
    pqueue_sort(&g_queue);

    /* Block SIGINT and SIGUSR1 in all threads (inherited by courier threads) */
    sigset_t ss;
    sigemptyset(&ss);
    sigaddset(&ss, SIGINT);
    sigaddset(&ss, SIGUSR1);
    pthread_sigmask(SIG_BLOCK, &ss, NULL);

    /* Launch SIGINT watcher thread */
    pthread_t sw_tid;
    pthread_create(&sw_tid, NULL, sigwait_fn, NULL);

    /* Launch courier thread pool */
    courier_arg_t *couriers = malloc((size_t)cfg.n_couriers * sizeof(courier_arg_t));
    pthread_t     *tids     = malloc((size_t)cfg.n_couriers * sizeof(pthread_t));

    for (int i = 0; i < cfg.n_couriers; i++) {
        couriers[i].id           = i + 1;
        couriers[i].completed    = 0;
        couriers[i].total_time_ms = 0;
        pthread_create(&tids[i], NULL, courier_fn, &couriers[i]);
    }

    /* Wait for all couriers to finish */
    for (int i = 0; i < cfg.n_couriers; i++)
        pthread_join(tids[i], NULL);

    /* Natural completion: tell sigwait thread to exit */
    pthread_kill(sw_tid, SIGUSR1);
    pthread_join(sw_tid, NULL);

    /* Final output */
    long comp  = atomic_load(&completed_orders);
    long canc  = atomic_load(&cancelled_orders);
    long ttime = atomic_load(&total_delivery_time);

    printf("[CARGOGTU] SHIFT_END completed=%ld cancelled=%ld total_time=%ldms\n",
           comp, canc, ttime);
    printf("[CARGOGTU] SHUTDOWN_COMPLETE\n");
    fflush(stdout);

    write_stats(&cfg, couriers, cfg.n_couriers, total_orders);

    /* Cleanup */
    pqueue_destroy(&g_queue);
    pthread_mutex_destroy(&log_mutex);
    free(couriers);
    free(tids);

    return 0;
}
