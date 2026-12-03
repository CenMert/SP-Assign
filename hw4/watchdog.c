#include "watchdog.h"
#include "utils.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/select.h>
#include <sys/wait.h>
#include <time.h>
#include <signal.h>

void *watchdog_thread_func(void *arg) {
    /* Watchdog thread: uses select() on pipe read-ends from Reader processes.
       Every 3 seconds prints a progress snapshot to stderr.
       Terminates when shutdown_flag is set by the parent. */
    watchdog_arg_t *wa = (watchdog_arg_t *)arg;
    int num_readers = wa->num_readers;
    int *pipe_fds = wa->pipe_fds;

    /* Per-reader progress tracking */
    int *reader_lines = safe_malloc((size_t)num_readers * sizeof(int));
    memset(reader_lines, 0, (size_t)num_readers * sizeof(int));

    time_t start_time = time(NULL);

    LOG_WATCHDOG("Watchdog thread started. Monitoring %d readers.", num_readers);

    while (!(*wa->shutdown_flag)) {
        fd_set read_fds;
        FD_ZERO(&read_fds);
        int max_fd = -1;

        for (int i = 0; i < num_readers; i++) {
            if (pipe_fds[i] >= 0) {
                FD_SET(pipe_fds[i], &read_fds);
                if (pipe_fds[i] > max_fd) max_fd = pipe_fds[i];
            }
        }

        struct timeval tv;
        tv.tv_sec = 3;
        tv.tv_usec = 0;

        int sel_ret;
        if (max_fd >= 0)
            sel_ret = select(max_fd + 1, &read_fds, NULL, NULL, &tv);
        else {
            /* No open pipes left — just sleep 3s */
            sleep(3);
            sel_ret = 0;
        }

        if (*wa->shutdown_flag) break;

        /* Read any available heartbeat data */
        if (sel_ret > 0) {
            for (int i = 0; i < num_readers; i++) {
                if (pipe_fds[i] >= 0 && FD_ISSET(pipe_fds[i], &read_fds)) {
                    char buf[1024];
                    ssize_t n = read(pipe_fds[i], buf, sizeof(buf) - 1);
                    if (n > 0) {
                        buf[n] = '\0';
                        /* Parse heartbeat: "[R<i>] <n> lines processed\n" */
                        char *line = strtok(buf, "\n");
                        while (line) {
                            int ri = 0, lines = 0;
                            if (sscanf(line, "[R%d] %d lines processed", &ri, &lines) == 2) {
                                if (ri >= 0 && ri < num_readers)
                                    reader_lines[ri] = lines;
                            }
                            line = strtok(NULL, "\n");
                        }
                    } else if (n == 0) {
                        /* Pipe closed — reader exited */
                        close(pipe_fds[i]);
                        pipe_fds[i] = -1;
                    }
                }
            }
        }

        /* Count alive children — use kill(pid,0) to probe without reaping */
        int alive = 0;
        for (int i = 0; i < wa->num_children; i++) {
            if (wa->child_pids[i] > 0) {
                if (kill(wa->child_pids[i], 0) == 0) alive++;
            }
        }

        /* Print progress snapshot to stderr */
        time_t elapsed = time(NULL) - start_time;
        fprintf(stderr, "[WATCHDOG] Progress at T+%lds:", elapsed);
        for (int i = 0; i < num_readers; i++)
            fprintf(stderr, " Reader%d=%d", i, reader_lines[i]);
        fprintf(stderr, " children_alive=%d\n", alive);
    }

    free(reader_lines);
    return NULL;
}
