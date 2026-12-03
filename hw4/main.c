#include "types.h"
#include "config.h"
#include "utils.h"
#include "shm.h"
#include "reader.h"
#include "dispatcher.h"
#include "analyzer.h"
#include "aggregator.h"
#include "watchdog.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>
#include <sys/wait.h>
#include <time.h>
#include <errno.h>

/* ── Global signal flag (async-signal-safe) ────────────────────────── */
static volatile sig_atomic_t got_sigint = 0;
static volatile sig_atomic_t shutdown_watchdog = 0;

static void sigint_handler(int sig) {
    /* SIGINT handler: ONLY sets flag. No printf, no malloc. */
    (void)sig;
    got_sigint = 1;
}

int main(int argc, char *argv[]) {
    /* Parent/Coordinator process: parses config, creates shared memory, forks
       children in order, spawns watchdog thread, waits, cleans up. */

    /* ── Parse and validate configuration ──────────────────────────── */
    config_t cfg;
    if (parse_args(argc, argv, &cfg) != 0) return 1;
    if (load_config_file(&cfg) != 0) return 1;
    if (load_filter_file(&cfg) != 0) return 1;
    if (validate_config(&cfg) != 0) return 1;

    /* Print startup info */
    printf("[PID:%d] Parent started. Files: %d, Keywords: ", getpid(), cfg.num_files);
    for (int k = 0; k < cfg.num_keywords; k++) {
        if (k > 0) printf(",");
        printf("%s", cfg.keywords[k]);
    }
    printf("\n");

    /* ── Install SIGINT handler via sigaction ───────────────────────── */
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = sigint_handler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    sigaction(SIGINT, &sa, NULL);

    /* ── Create shared memory (all 4 regions) ──────────────────────── */
    shared_memory_t *shm = create_shared_memory(&cfg);
    if (!shm) {
        LOG_ERR("Failed to create shared memory");
        return 1;
    }
    printf("[PID:%d] Shared memory initialized (A:%d B:%dx4 D:%d).\n",
           getpid(), cfg.capacity_a, cfg.capacity_b, cfg.capacity_d);

    /* ── Create pipes (one pair per Reader) ────────────────────────── */
    int num_children = cfg.num_files + 1 + NUM_LEVELS + 1; /* readers + disp + 4 analyzers + aggr */
    pid_t *child_pids = safe_malloc((size_t)num_children * sizeof(pid_t));
    memset(child_pids, 0, (size_t)num_children * sizeof(pid_t));

    int *pipe_read_fds = safe_malloc((size_t)cfg.num_files * sizeof(int));
    int pipe_fds[2];
    int child_idx = 0;

    /* ── Fork Reader Processes ─────────────────────────────────────── */
    for (int i = 0; i < cfg.num_files; i++) {
        if (pipe(pipe_fds) != 0) {
            LOG_ERR("pipe() failed for reader %d", i);
            return 1;
        }
        pipe_read_fds[i] = pipe_fds[0]; /* parent keeps read end */

        printf("[PID:%d] Forking Reader %d -> %s\n", getpid(), i, cfg.log_files[i]);
        pid_t pid = fork();
        if (pid == 0) {
            /* Child: close read end, run reader */
            close(pipe_fds[0]);
            /* Close other reader pipe read-ends */
            for (int j = 0; j < i; j++) close(pipe_read_fds[j]);
            reader_process_main(&cfg, shm, i, pipe_fds[1]);
            _exit(0); /* should not reach here */
        }
        child_pids[child_idx++] = pid;
        close(pipe_fds[1]); /* parent closes write end */
    }

    /* ── Fork Dispatcher Process ───────────────────────────────────── */
    printf("[PID:%d] Forking Dispatcher\n", getpid());
    pid_t disp_pid = fork();
    if (disp_pid == 0) {
        for (int i = 0; i < cfg.num_files; i++) close(pipe_read_fds[i]);
        dispatcher_process_main(&cfg, shm);
        _exit(0);
    }
    child_pids[child_idx++] = disp_pid;

    /* ── Fork 4 Analyzer Processes ─────────────────────────────────── */
    for (int i = 0; i < NUM_LEVELS; i++) {
        printf("[PID:%d] Forking Analyzer %s (index %d)\n",
               getpid(), level_to_string((log_level_t)i), i);
        pid_t pid = fork();
        if (pid == 0) {
            for (int j = 0; j < cfg.num_files; j++) close(pipe_read_fds[j]);
            analyzer_process_main(&cfg, shm, (log_level_t)i);
            _exit(0);
        }
        child_pids[child_idx++] = pid;
    }

    /* ── Fork Aggregator Process ───────────────────────────────────── */
    printf("[PID:%d] Forking Aggregator\n", getpid());
    pid_t aggr_pid = fork();
    if (aggr_pid == 0) {
        for (int i = 0; i < cfg.num_files; i++) close(pipe_read_fds[i]);
        aggregator_process_main(&cfg, shm);
        _exit(0);
    }
    child_pids[child_idx++] = aggr_pid;

    /* ── Start Watchdog Thread ─────────────────────────────────────── */
    watchdog_arg_t wa;
    wa.num_readers = cfg.num_files;
    wa.pipe_fds = pipe_read_fds;
    wa.log_names = cfg.log_files;
    wa.shutdown_flag = &shutdown_watchdog;
    wa.child_pids = child_pids;
    wa.num_children = num_children;

    pthread_t watchdog_tid;
    pthread_create(&watchdog_tid, NULL, watchdog_thread_func, &wa);
    printf("[PID:%d] Watchdog thread started.\n", getpid());

    /* ── Wait for all children ─────────────────────────────────────── */
    int children_remaining = num_children;
    while (children_remaining > 0) {
        if (got_sigint) {
            /* SIGINT received: send SIGTERM to all children */
            for (int i = 0; i < num_children; i++) {
                if (child_pids[i] > 0)
                    kill(child_pids[i], SIGTERM);
            }

            /* Bounded 5-second waitpid loop */
            time_t deadline = time(NULL) + 5;
            while (time(NULL) < deadline) {
                int status;
                pid_t w = waitpid(-1, &status, WNOHANG);
                if (w > 0) {
                    for (int i = 0; i < num_children; i++)
                        if (child_pids[i] == w) { child_pids[i] = 0; break; }
                    children_remaining--;
                    if (children_remaining <= 0) break;
                } else if (w == 0) {
                    usleep(100000); /* 100ms */
                } else {
                    break; /* no more children */
                }
            }

            /* Force kill any remaining */
            for (int i = 0; i < num_children; i++) {
                if (child_pids[i] > 0) {
                    kill(child_pids[i], SIGKILL);
                    waitpid(child_pids[i], NULL, 0);
                    child_pids[i] = 0;
                }
            }
            break;
        }

        int status;
        pid_t w = waitpid(-1, &status, 0); /* blocking wait — no busy-poll */
        if (w > 0) {
            for (int i = 0; i < num_children; i++)
                if (child_pids[i] == w) { child_pids[i] = 0; break; }
            children_remaining--;
        } else if (w == -1 && errno == EINTR) {
            /* Signal interrupted — loop back to check got_sigint */
        } else {
            break; /* ECHILD or unexpected error */
        }
    }

    /* ── Shutdown Watchdog Thread ───────────────────────────────────── */
    shutdown_watchdog = 1;
    pthread_join(watchdog_tid, NULL);

    /* Close remaining pipe read-ends */
    for (int i = 0; i < cfg.num_files; i++) {
        if (pipe_read_fds[i] >= 0) close(pipe_read_fds[i]);
    }

    /* ── Print final system summary ────────────────────────────────── */
    if (!got_sigint) {
        region_c_t *rc = shm->region_c;
        double total_weighted = 0.0;
        long total_entries = 0;
        for (int i = 0; i < NUM_LEVELS; i++) {
            total_weighted += rc->results[i].total_weighted_score;
            total_entries += rc->results[i].total_entries;
        }
        /* Recompute high priority from output file isn't easy here,
           so we read from the binary if we need it — or just sum region D.
           For now we compute a placeholder. The actual value is in the output files. */

        printf("==================================================\n");
        printf("SYSTEM SUMMARY\n");
        printf("Keywords           : ");
        for (int k = 0; k < cfg.num_keywords; k++) {
            if (k > 0) printf(", ");
            printf("%s", cfg.keywords[k]);
        }
        printf("\n");
        printf("Log files          : %d\n", cfg.num_files);
        printf("Total entries      : %ld\n", total_entries);
        printf("Total weighted     : %.1f\n", total_weighted);
        printf("High-priority      : (see output file) (source filter: %s)\n", cfg.filter_file);
        for (int i = 0; i < NUM_LEVELS; i++) {
            printf("%-8s : %ld entries, score: %.1f\n",
                   level_to_string((log_level_t)i),
                   rc->results[i].total_entries,
                   rc->results[i].total_weighted_score);
        }
        printf("==================================================\n");
        printf("Program terminated successfully.\n");
    }

    /* ── Cleanup ───────────────────────────────────────────────────── */
    destroy_shared_memory(shm);
    free(child_pids);
    free(pipe_read_fds);

    if (got_sigint)
        _exit(1);

    return 0;
}
