#include "dispatcher.h"
#include "shm.h"
#include "config.h"
#include "utils.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

void dispatcher_process_main(const config_t *cfg, shared_memory_t *shm) {
    /* Dispatcher: reads from Region A, routes to Region B (by level) and
       Region D (priority sources). Forwards EOF markers when all readers
       have finished for each level. Uses pthread_cond_timedwait on Region A. */
    LOG_PROCESS("Dispatcher started.");

    int total_readers = shm->region_a->total_readers;
    int eof_received[NUM_LEVELS] = {0}; /* per-level EOF count from readers */
    int eof_forwarded[NUM_LEVELS] = {0}; /* whether we forwarded EOF to Region B */
    int all_done = 0;

    while (!all_done) {
        log_entry_t entry;
        int ret = region_a_pop(shm, &entry, cfg->timeout_sec);

        if (ret == -1) {
            /* Timeout — check if all EOFs have been received and forwarded */
            int done = 1;
            for (int i = 0; i < NUM_LEVELS; i++) {
                if (!eof_forwarded[i]) { done = 0; break; }
            }
            if (done) {
                all_done = 1;
                break;
            }
            continue; /* try again */
        }

        /* Check for EOF marker */
        if (entry.is_eof) {
            int lvl = (int)entry.level;
            eof_received[lvl]++;

            /* When all readers have sent EOF for this level, forward one EOF to Region B */
            if (eof_received[lvl] >= total_readers && !eof_forwarded[lvl]) {
                log_entry_t eof_marker;
                memset(&eof_marker, 0, sizeof(eof_marker));
                eof_marker.is_eof = 1;
                eof_marker.level = entry.level;
                region_b_push(shm, lvl, &eof_marker);
                eof_forwarded[lvl] = 1;

                /* Check if all levels are done */
                int done = 1;
                for (int i = 0; i < NUM_LEVELS; i++) {
                    if (!eof_forwarded[i]) { done = 0; break; }
                }
                if (done) all_done = 1;
            }
            continue; /* EOF markers are not routed as data */
        }

        /* Normal entry: check priority source → copy to Region D */
        int is_priority = is_priority_source(cfg, entry.source);
        if (is_priority) {
            region_d_push(shm, &entry);
        }

        /* Route to appropriate level buffer in Region B */
        int lvl = (int)entry.level;
        region_b_push(shm, lvl, &entry);

        LOG_PROCESS("Routed entry to %s buffer. High-priority: %s%s%s%s",
                    level_to_string(entry.level),
                    is_priority ? "YES" : "NO",
                    is_priority ? " (source: " : "",
                    is_priority ? entry.source : "",
                    is_priority ? ")" : "");
        /* Note: in production you'd suppress per-entry logging for performance,
           but the assignment requires this output format */
    }

    /* Mark Region D as done */
    pthread_mutex_lock(&shm->region_d->mutex);
    shm->region_d->dispatcher_done = 1;
    pthread_cond_broadcast(&shm->region_d->not_empty);
    pthread_mutex_unlock(&shm->region_d->mutex);

    LOG_PROCESS("All EOF markers forwarded to Region B. Exiting.");
    _exit(0);
}
