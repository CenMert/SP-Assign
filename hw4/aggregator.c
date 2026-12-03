#include "aggregator.h"
#include "shm.h"
#include "utils.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <time.h>
#include <errno.h>
#include <pthread.h>

/* Drain thread arg: concurrently empties Region D so the dispatcher never
   blocks on region_d_push while the main aggregator thread waits for Region C. */
typedef struct {
    shared_memory_t *shm;
    const config_t  *cfg;
    double           score; /* accumulated high-priority weighted score */
} drain_arg_t;

static void *drain_thread_func(void *arg) {
    drain_arg_t *da = (drain_arg_t *)arg;
    log_entry_t entry;
    while (region_d_pop(da->shm, &entry) == 0) {
        for (int k = 0; k < da->cfg->num_keywords; k++) {
            int raw = count_keyword_overlapping(entry.message, da->cfg->keywords[k]);
            if (raw > 0)
                da->score += (double)raw * (double)entry.level_weight;
        }
    }
    return NULL;
}

void aggregator_process_main(const config_t *cfg, shared_memory_t *shm) {
    /* Wait for all 4 level results in Region C, process Region D priority entries,
       sort by total_weighted_score descending, write text + binary output files. */
    LOG_PROCESS("Aggregator started. Waiting for 4 levels...");

    /* Start drain thread NOW so Region D never fills and deadlocks the dispatcher */
    drain_arg_t da = { shm, cfg, 0.0 };
    pthread_t drain_tid;
    pthread_create(&drain_tid, NULL, drain_thread_func, &da);

    region_c_t *rc = shm->region_c;

    /* Wait for each level's semaphore with timed wait */
    for (int i = 0; i < NUM_LEVELS; i++) {
        while (1) {
            struct timespec ts;
            clock_gettime(CLOCK_REALTIME, &ts);
            ts.tv_sec += cfg->timeout_sec;
            int ret = sem_timedwait(&rc->level_sem[i], &ts);
            if (ret == 0) break;
            if (errno == ETIMEDOUT) {
                /* Check if already ready */
                pthread_mutex_lock(&rc->mutex);
                int ready = rc->results[i].ready;
                pthread_mutex_unlock(&rc->mutex);
                if (ready) break;
                /* Otherwise keep waiting */
            }
        }
        LOG_PROCESS("%s result received.", level_to_string((log_level_t)i));
    }

    /* Also do the condvar-based wait as required */
    pthread_mutex_lock(&rc->mutex);
    while (1) {
        int all = 1;
        for (int i = 0; i < NUM_LEVELS; i++)
            if (!rc->results[i].ready) { all = 0; break; }
        if (all) break;
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_sec += cfg->timeout_sec;
        pthread_cond_timedwait(&rc->all_ready, &rc->mutex, &ts);
    }
    pthread_mutex_unlock(&rc->mutex);

    /* Wait for drain thread to finish consuming all of Region D */
    pthread_join(drain_tid, NULL);
    double high_priority_score = da.score;

    LOG_PROCESS("All results received. Writing output files...");

    /* Compute total weighted score across all levels */
    double total_weighted = 0.0;
    for (int i = 0; i < NUM_LEVELS; i++)
        total_weighted += rc->results[i].total_weighted_score;

    /* Sort levels by total_weighted_score descending (create index array) */
    int order[NUM_LEVELS] = {0, 1, 2, 3};
    for (int i = 0; i < NUM_LEVELS - 1; i++)
        for (int j = i + 1; j < NUM_LEVELS; j++)
            if (rc->results[order[j]].total_weighted_score >
                rc->results[order[i]].total_weighted_score) {
                int tmp = order[i]; order[i] = order[j]; order[j] = tmp;
            }

    /* ── Write human-readable output file ──────────────────────────── */
    FILE *fp = fopen(cfg->output_file, "w");
    if (!fp) {
        LOG_ERR("Cannot open output file: %s", cfg->output_file);
        _exit(1);
    }

    /* Keyword list */
    fprintf(fp, "KEYWORD_LIST: ");
    for (int k = 0; k < cfg->num_keywords; k++) {
        if (k > 0) fprintf(fp, ",");
        fprintf(fp, "%s", cfg->keywords[k]);
    }
    fprintf(fp, "\n\n");

    fprintf(fp, "FILES: %d\n", cfg->num_files);
    fprintf(fp, "TOTAL_WEIGHTED_SCORE: %.1f\n", total_weighted);
    fprintf(fp, "HIGH_PRIORITY_SCORE: %.1f\n", high_priority_score);

    /* Level table header */
    fprintf(fp, "# Levels sorted by total_weighted_score DESC\n");
    fprintf(fp, "%-8s  %7s  %14s", "LEVEL", "ENTRIES", "WEIGHTED_SCORE");
    for (int k = 0; k < cfg->num_keywords; k++)
        fprintf(fp, "  %7s", cfg->keywords[k]);
    fprintf(fp, "\n");

    /* Level rows */
    for (int idx = 0; idx < NUM_LEVELS; idx++) {
        int li = order[idx];
        level_result_t *r = &rc->results[li];
        fprintf(fp, "%-8s  %7ld  %14.1f", r->level_name, r->total_entries,
                r->total_weighted_score);
        for (int k = 0; k < cfg->num_keywords; k++)
            fprintf(fp, "  %7.1f", r->per_keyword_score[k]);
        fprintf(fp, "\n");
    }

    /* Top-3 sources per level */
    fprintf(fp, "# Top-3 sources per level\n");
    for (int idx = 0; idx < NUM_LEVELS; idx++) {
        int li = order[idx];
        level_result_t *r = &rc->results[li];
        fprintf(fp, "%-8s", r->level_name);
        for (int s = 0; s < TOP_SOURCES; s++) {
            if (r->top_source[s][0] != '\0')
                fprintf(fp, "  %s:%ld", r->top_source[s], r->top_source_hits[s]);
        }
        fprintf(fp, "\n");
    }

    /* Per-thread contributions — sort scores descending for determinism.
       Work distribution across thread indices varies by OS scheduling, so
       we report ranked contributions (highest first) rather than by index. */
    fprintf(fp, "\n# Per-thread contributions (weighted score)\n");
    for (int idx = 0; idx < NUM_LEVELS; idx++) {
        int li = order[idx];
        level_result_t *r = &rc->results[li];
        int W = cfg->worker_threads;
        double scores[MAX_WORKERS];
        for (int w = 0; w < W; w++) scores[w] = r->per_thread_score[w];
        for (int a = 1; a < W; a++) {
            double tmp = scores[a];
            int b = a - 1;
            while (b >= 0 && scores[b] < tmp) { scores[b + 1] = scores[b]; b--; }
            scores[b + 1] = tmp;
        }
        fprintf(fp, "%-8s", r->level_name);
        for (int w = 0; w < W; w++)
            fprintf(fp, "  thread_%d:%.1f", w, scores[w]);
        fprintf(fp, "\n");
    }

    fclose(fp);

    /* ── Write binary checkpoint file (atomic via rename) ──────────── */
    char tmp_path[MAX_PATH_LEN + 8];
    snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", cfg->binary_file);

    FILE *bfp = fopen(tmp_path, "wb");
    if (!bfp) {
        LOG_ERR("Cannot open binary temp file: %s", tmp_path);
        _exit(1);
    }

    binary_header_t hdr;
    hdr.magic = BINARY_MAGIC;
    hdr.version = BINARY_VERSION;
    hdr.num_levels = NUM_LEVELS;
    hdr.num_keywords = (uint32_t)cfg->num_keywords;
    hdr.total_weighted = total_weighted;
    hdr.high_priority_weighted = high_priority_score;

    size_t written = fwrite(&hdr, sizeof(binary_header_t), 1, bfp);
    if (written != 1) {
        LOG_ERR("Partial write on binary header");
        fclose(bfp);
        _exit(1);
    }

    for (int i = 0; i < NUM_LEVELS; i++) {
        written = fwrite(&rc->results[i], sizeof(level_result_t), 1, bfp);
        if (written != 1) {
            LOG_ERR("Partial write on level_result_t[%d]", i);
            fclose(bfp);
            _exit(1);
        }
    }
    fclose(bfp);

    /* Atomic rename */
    if (rename(tmp_path, cfg->binary_file) != 0) {
        LOG_ERR("rename(%s, %s) failed", tmp_path, cfg->binary_file);
        _exit(1);
    }

    LOG_PROCESS("Output files written: %s, %s", cfg->output_file, cfg->binary_file);
    LOG_PROCESS("Aggregator exiting.");
    _exit(0);
}
