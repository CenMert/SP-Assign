#include "analyzer.h"
#include "shm.h"
#include "utils.h"
#include "ipc_sync.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/syscall.h>
#include <pthread.h>

/* TLS wrapper: holds per-keyword scores and back-pointers for the destructor */
typedef struct {
    double *keyword_scores;
    int     num_keywords;
    int     worker_index;
    shared_memory_t *shm;
    log_level_t level;
} tls_data_t;

static void tls_destructor(void *data) {
    /* Flush per-keyword TLS scores to Region C under process-shared mutex, then free. */
    if (!data) return;
    tls_data_t *tls = (tls_data_t *)data;
    region_c_t *rc = tls->shm->region_c;
    int li = (int)tls->level;

    pthread_mutex_lock(&rc->mutex);
    double thread_total = 0.0;
    for (int k = 0; k < tls->num_keywords; k++) {
        rc->results[li].per_keyword_score[k] += tls->keyword_scores[k];
        rc->results[li].total_weighted_score += tls->keyword_scores[k];
        thread_total += tls->keyword_scores[k];
    }
    rc->results[li].per_thread_score[tls->worker_index] = thread_total;
    rc->results[li].num_workers_flushed++;
    pthread_mutex_unlock(&rc->mutex);

    free(tls->keyword_scores);
    free(tls);
}

static void *worker_thread_func(void *arg) {
    /* Consume entries from Region B, accumulate keyword scores in TLS,
       track per-source hits, barrier-sync, then exit (destructor flushes). */
    worker_thread_arg_t *wta = (worker_thread_arg_t *)arg;
    shared_memory_t *shm = wta->shm;
    config_t *cfg = wta->cfg;
    int lvl = (int)wta->level;
    int num_kw = cfg->num_keywords;

    wta->tid = (pid_t)syscall(SYS_gettid);
    LOG_THREAD(wta->tid, "Worker %d started.", wta->worker_index);

    /* Set up TLS */
    tls_data_t *tls = safe_malloc(sizeof(tls_data_t));
    tls->keyword_scores = safe_malloc((size_t)num_kw * sizeof(double));
    memset(tls->keyword_scores, 0, (size_t)num_kw * sizeof(double));
    tls->num_keywords = num_kw;
    tls->worker_index = wta->worker_index;
    tls->shm = shm;
    tls->level = wta->level;
    pthread_setspecific(wta->tls_key, tls);

    wta->num_sources = 0;
    wta->entries_processed = 0;
    wta->weighted_score = 0.0;

    log_entry_t entry;
    while (1) {
        int ret = region_b_pop(shm, lvl, &entry);
        if (ret == -1) break;
        if (entry.is_eof) {
            pthread_mutex_lock(&shm->region_b[lvl]->mutex);
            shm->region_b[lvl]->eof_posted = 1;
            pthread_cond_broadcast(&shm->region_b[lvl]->not_empty);
            pthread_mutex_unlock(&shm->region_b[lvl]->mutex);
            break;
        }
        wta->entries_processed++;
        for (int k = 0; k < num_kw; k++) {
            int raw = count_keyword_overlapping(entry.message, cfg->keywords[k]);
            if (raw > 0) {
                double score = (double)raw * (double)entry.level_weight;
                tls->keyword_scores[k] += score;
                wta->weighted_score += score;
            }
        }
        /* per-source tracking */
        int found = 0;
        for (int s = 0; s < wta->num_sources; s++) {
            if (strcmp(wta->source_names[s], entry.source) == 0) {
                wta->source_hits[s]++;
                found = 1;
                break;
            }
        }
        if (!found && wta->num_sources < MAX_SOURCES_TRACK) {
            strncpy(wta->source_names[wta->num_sources], entry.source, MAX_SOURCE_LEN - 1);
            wta->source_hits[wta->num_sources] = 1;
            wta->num_sources++;
        }
    }

    LOG_THREAD(wta->tid, "Worker %d done. Entries: %ld, Weighted score: %.1f",
               wta->worker_index, wta->entries_processed, wta->weighted_score);

    pthread_barrier_wait(wta->barrier);
    return NULL; /* TLS destructor fires on thread exit */
}

void analyzer_process_main(const config_t *cfg, shared_memory_t *shm, log_level_t level) {
    /* Spawn W workers, wait for them, lowest-TID writes summary to Region C. */
    int W = cfg->worker_threads;
    const char *lvl_name = level_to_string(level);
    int li = (int)level;
    LOG_PROCESS("Analyzer %s started. Workers: %d", lvl_name, W);

    pthread_key_t tls_key;
    pthread_key_create(&tls_key, tls_destructor);

    pthread_barrier_t barrier;
    init_barrier(&barrier, (unsigned int)W);

    pthread_t *threads = safe_malloc((size_t)W * sizeof(pthread_t));
    worker_thread_arg_t *wargs = safe_malloc((size_t)W * sizeof(worker_thread_arg_t));

    for (int i = 0; i < W; i++) {
        memset(&wargs[i], 0, sizeof(worker_thread_arg_t));
        wargs[i].worker_index = i;
        wargs[i].level = level;
        wargs[i].shm = shm;
        wargs[i].cfg = (config_t *)cfg;
        wargs[i].barrier = &barrier;
        wargs[i].tls_key = tls_key;
        pthread_create(&threads[i], NULL, worker_thread_func, &wargs[i]);
    }

    for (int i = 0; i < W; i++)
        pthread_join(threads[i], NULL);

    /* Find lowest TID */
    pid_t min_tid = wargs[0].tid;
    for (int i = 1; i < W; i++)
        if (wargs[i].tid < min_tid) min_tid = wargs[i].tid;

    LOG_THREAD(min_tid, "** Reporting thread (lowest TID). Level: %s **", lvl_name);

    /* Write final level summary to Region C */
    region_c_t *rc = shm->region_c;
    pthread_mutex_lock(&rc->mutex);

    long total_entries = 0;
    for (int i = 0; i < W; i++) total_entries += wargs[i].entries_processed;
    rc->results[li].total_entries = total_entries;

    /* Merge per-source data: find top-3 sources */
    char asrc[MAX_SOURCES_TRACK][MAX_SOURCE_LEN];
    long ahits[MAX_SOURCES_TRACK];
    int nsrc = 0;
    for (int w = 0; w < W; w++) {
        for (int s = 0; s < wargs[w].num_sources; s++) {
            int f = 0;
            for (int a = 0; a < nsrc; a++) {
                if (strcmp(asrc[a], wargs[w].source_names[s]) == 0) {
                    ahits[a] += wargs[w].source_hits[s]; f = 1; break;
                }
            }
            if (!f && nsrc < MAX_SOURCES_TRACK) {
                strncpy(asrc[nsrc], wargs[w].source_names[s], MAX_SOURCE_LEN - 1);
                ahits[nsrc] = wargs[w].source_hits[s]; nsrc++;
            }
        }
    }
    /* Sort descending; alphabetical source name as tiebreaker for determinism */
    for (int i = 0; i < nsrc - 1; i++)
        for (int j = i + 1; j < nsrc; j++)
            if (ahits[j] > ahits[i] ||
                (ahits[j] == ahits[i] && strcmp(asrc[j], asrc[i]) < 0)) {
                long th = ahits[i]; ahits[i] = ahits[j]; ahits[j] = th;
                char ts[MAX_SOURCE_LEN];
                strncpy(ts, asrc[i], MAX_SOURCE_LEN - 1);
                strncpy(asrc[i], asrc[j], MAX_SOURCE_LEN - 1);
                strncpy(asrc[j], ts, MAX_SOURCE_LEN - 1);
            }
    for (int i = 0; i < TOP_SOURCES && i < nsrc; i++) {
        strncpy(rc->results[li].top_source[i], asrc[i], MAX_SOURCE_LEN - 1);
        rc->results[li].top_source_hits[i] = ahits[i];
    }

    rc->results[li].ready = 1;
    pthread_cond_broadcast(&rc->all_ready);
    pthread_mutex_unlock(&rc->mutex);

    sem_post(&rc->level_sem[li]);

    LOG_THREAD(min_tid, "Total entries: %ld | Total weighted score: %.1f",
               total_entries, rc->results[li].total_weighted_score);

    destroy_barrier(&barrier);
    pthread_key_delete(tls_key);
    free(threads);
    free(wargs);

    LOG_PROCESS("Analyzer %s exiting.", lvl_name);
    _exit(0);
}
