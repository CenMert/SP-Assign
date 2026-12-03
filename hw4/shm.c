#include "shm.h"
#include "ipc_sync.h"
#include "utils.h"
#include <sys/mman.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <time.h>

/* ── Internal: compute memory layout sizes ─────────────────────────── */

static size_t align_up(size_t val, size_t align) {
    return (val + align - 1) & ~(align - 1);
}

shared_memory_t *create_shared_memory(const config_t *cfg) {
    /* Compute total size needed for all four shared memory regions.
       Layout: [Region A header + entries] [Region B×4 headers + entries]
               [Region C] [Region D header + entries] */

    size_t region_a_size = sizeof(region_a_t) + (size_t)cfg->capacity_a * sizeof(log_entry_t);
    region_a_size = align_up(region_a_size, 64);

    size_t single_b_size = sizeof(level_buffer_t) + (size_t)cfg->capacity_b * sizeof(log_entry_t);
    single_b_size = align_up(single_b_size, 64);
    size_t region_b_total = single_b_size * NUM_LEVELS;

    size_t region_c_size = sizeof(region_c_t);
    region_c_size = align_up(region_c_size, 64);

    size_t region_d_size = sizeof(region_d_t) + (size_t)cfg->capacity_d * sizeof(log_entry_t);
    region_d_size = align_up(region_d_size, 64);

    size_t total = region_a_size + region_b_total + region_c_size + region_d_size;

    /* Allocate via mmap(MAP_SHARED | MAP_ANONYMOUS) — inherited by children */
    void *ptr = mmap(NULL, total, PROT_READ | PROT_WRITE,
                     MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    if (ptr == MAP_FAILED) {
        LOG_ERR("mmap(%zu) failed: %s", total, strerror(errno));
        return NULL;
    }
    memset(ptr, 0, total);

    /* Build the shared_memory_t descriptor (heap-allocated, not in shared mem) */
    shared_memory_t *shm = safe_malloc(sizeof(shared_memory_t));
    memset(shm, 0, sizeof(shared_memory_t));
    shm->raw_ptr = ptr;
    shm->total_size = total;

    char *cursor = (char *)ptr;

    /* ── Region A ────────────────────────────────────────────────────── */
    shm->region_a = (region_a_t *)cursor;
    shm->region_a_entries = (log_entry_t *)(cursor + sizeof(region_a_t));
    shm->region_a->capacity = cfg->capacity_a;
    shm->region_a->head = 0;
    shm->region_a->tail = 0;
    shm->region_a->count = 0;
    shm->region_a->total_readers = cfg->num_files;
    memset(shm->region_a->eof_count_per_level, 0, sizeof(shm->region_a->eof_count_per_level));
    init_process_shared_mutex(&shm->region_a->mutex);
    init_process_shared_cond(&shm->region_a->not_full);
    init_process_shared_cond(&shm->region_a->not_empty);
    cursor += region_a_size;

    /* ── Region B (×4 level buffers) ─────────────────────────────────── */
    for (int i = 0; i < NUM_LEVELS; i++) {
        shm->region_b[i] = (level_buffer_t *)cursor;
        shm->region_b_entries[i] = (log_entry_t *)(cursor + sizeof(level_buffer_t));
        shm->region_b[i]->capacity = cfg->capacity_b;
        shm->region_b[i]->head = 0;
        shm->region_b[i]->tail = 0;
        shm->region_b[i]->count = 0;
        shm->region_b[i]->eof_posted = 0;
        init_process_shared_mutex(&shm->region_b[i]->mutex);
        init_process_shared_cond(&shm->region_b[i]->not_full);
        init_process_shared_cond(&shm->region_b[i]->not_empty);
        cursor += single_b_size;
    }

    /* ── Region C ────────────────────────────────────────────────────── */
    shm->region_c = (region_c_t *)cursor;
    init_process_shared_mutex(&shm->region_c->mutex);
    init_process_shared_cond(&shm->region_c->all_ready);
    for (int i = 0; i < NUM_LEVELS; i++) {
        init_process_shared_sem(&shm->region_c->level_sem[i], 0);
        memset(&shm->region_c->results[i], 0, sizeof(level_result_t));
        strncpy(shm->region_c->results[i].level_name,
                level_to_string((log_level_t)i), 7);
    }
    cursor += region_c_size;

    /* ── Region D ────────────────────────────────────────────────────── */
    shm->region_d = (region_d_t *)cursor;
    shm->region_d_entries = (log_entry_t *)(cursor + sizeof(region_d_t));
    shm->region_d->capacity = cfg->capacity_d;
    shm->region_d->head = 0;
    shm->region_d->tail = 0;
    shm->region_d->count = 0;
    shm->region_d->dispatcher_done = 0;
    init_process_shared_mutex(&shm->region_d->mutex);
    init_process_shared_cond(&shm->region_d->not_full);
    init_process_shared_cond(&shm->region_d->not_empty);

    return shm;
}

void destroy_shared_memory(shared_memory_t *shm) {
    /* Destroy all synchronization primitives, then munmap. */
    if (!shm) return;

    /* Region A */
    destroy_mutex(&shm->region_a->mutex);
    destroy_cond(&shm->region_a->not_full);
    destroy_cond(&shm->region_a->not_empty);

    /* Region B */
    for (int i = 0; i < NUM_LEVELS; i++) {
        destroy_mutex(&shm->region_b[i]->mutex);
        destroy_cond(&shm->region_b[i]->not_full);
        destroy_cond(&shm->region_b[i]->not_empty);
    }

    /* Region C */
    destroy_mutex(&shm->region_c->mutex);
    destroy_cond(&shm->region_c->all_ready);
    for (int i = 0; i < NUM_LEVELS; i++) {
        destroy_sem(&shm->region_c->level_sem[i]);
    }

    /* Region D */
    destroy_mutex(&shm->region_d->mutex);
    destroy_cond(&shm->region_d->not_full);
    destroy_cond(&shm->region_d->not_empty);

    /* Unmap the raw shared memory region */
    if (shm->raw_ptr && shm->total_size > 0) {
        munmap(shm->raw_ptr, shm->total_size);
    }

    free(shm);
}

/* ── Region A: Dispatcher Input Queue operations ───────────────────── */

void region_a_push(shared_memory_t *shm, const log_entry_t *entry) {
    /* Push entry to Region A circular buffer. Blocks if full. */
    region_a_t *ra = shm->region_a;
    pthread_mutex_lock(&ra->mutex);

    while (ra->count >= ra->capacity) {
        pthread_cond_wait(&ra->not_full, &ra->mutex);
    }

    shm->region_a_entries[ra->tail] = *entry;
    ra->tail = (ra->tail + 1) % ra->capacity;
    ra->count++;

    pthread_cond_signal(&ra->not_empty);
    pthread_mutex_unlock(&ra->mutex);
}

int region_a_pop(shared_memory_t *shm, log_entry_t *entry, int timeout_sec) {
    /* Pop entry from Region A. Uses timedwait with timeout_sec.
       Returns 0 on success, -1 on timeout. */
    region_a_t *ra = shm->region_a;
    pthread_mutex_lock(&ra->mutex);

    while (ra->count == 0) {
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_sec += timeout_sec;

        int ret = pthread_cond_timedwait(&ra->not_empty, &ra->mutex, &ts);
        if (ret == ETIMEDOUT) {
            pthread_mutex_unlock(&ra->mutex);
            return -1;
        }
    }

    *entry = shm->region_a_entries[ra->head];
    ra->head = (ra->head + 1) % ra->capacity;
    ra->count--;

    pthread_cond_signal(&ra->not_full);
    pthread_mutex_unlock(&ra->mutex);
    return 0;
}

/* ── Region B: Per-Level Analysis Buffer operations ────────────────── */

void region_b_push(shared_memory_t *shm, int level, const log_entry_t *entry) {
    /* Push entry to the appropriate level buffer in Region B. Blocks if full. */
    level_buffer_t *lb = shm->region_b[level];
    pthread_mutex_lock(&lb->mutex);

    while (lb->count >= lb->capacity) {
        pthread_cond_wait(&lb->not_full, &lb->mutex);
    }

    shm->region_b_entries[level][lb->tail] = *entry;
    lb->tail = (lb->tail + 1) % lb->capacity;
    lb->count++;

    pthread_cond_signal(&lb->not_empty);
    pthread_mutex_unlock(&lb->mutex);
}

int region_b_pop(shared_memory_t *shm, int level, log_entry_t *entry) {
    /* Pop entry from a level buffer in Region B. Blocks until available.
       Returns 0 on success. Returns -1 if EOF has been posted and buffer is empty. */
    level_buffer_t *lb = shm->region_b[level];
    pthread_mutex_lock(&lb->mutex);

    while (lb->count == 0) {
        if (lb->eof_posted && lb->count == 0) {
            pthread_mutex_unlock(&lb->mutex);
            return -1; /* no more entries coming */
        }
        pthread_cond_wait(&lb->not_empty, &lb->mutex);
    }

    *entry = shm->region_b_entries[level][lb->head];
    lb->head = (lb->head + 1) % lb->capacity;
    lb->count--;

    pthread_cond_signal(&lb->not_full);
    pthread_mutex_unlock(&lb->mutex);
    return 0;
}

/* ── Region D: High-Priority Buffer operations ─────────────────────── */

void region_d_push(shared_memory_t *shm, const log_entry_t *entry) {
    /* Push entry to Region D. Blocks if full. */
    region_d_t *rd = shm->region_d;
    pthread_mutex_lock(&rd->mutex);

    while (rd->count >= rd->capacity) {
        pthread_cond_wait(&rd->not_full, &rd->mutex);
    }

    shm->region_d_entries[rd->tail] = *entry;
    rd->tail = (rd->tail + 1) % rd->capacity;
    rd->count++;

    pthread_cond_signal(&rd->not_empty);
    pthread_mutex_unlock(&rd->mutex);
}

int region_d_pop(shared_memory_t *shm, log_entry_t *entry) {
    /* Pop entry from Region D. Returns 0 on success, -1 if done and empty. */
    region_d_t *rd = shm->region_d;
    pthread_mutex_lock(&rd->mutex);

    while (rd->count == 0) {
        if (rd->dispatcher_done && rd->count == 0) {
            pthread_mutex_unlock(&rd->mutex);
            return -1;
        }
        pthread_cond_wait(&rd->not_empty, &rd->mutex);
    }

    *entry = shm->region_d_entries[rd->head];
    rd->head = (rd->head + 1) % rd->capacity;
    rd->count--;

    pthread_cond_signal(&rd->not_full);
    pthread_mutex_unlock(&rd->mutex);
    return 0;
}
