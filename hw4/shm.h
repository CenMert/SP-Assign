#ifndef SHM_H
#define SHM_H

#include "types.h"

/* Create and initialize all four shared memory regions via mmap(MAP_SHARED|MAP_ANONYMOUS).
   Must be called before any fork(). Returns NULL on failure. */
shared_memory_t *create_shared_memory(const config_t *cfg);

/* Destroy all synchronization primitives and munmap the shared memory. */
void destroy_shared_memory(shared_memory_t *shm);

/* ── Region A circular buffer operations (process-shared) ──────────── */
void region_a_push(shared_memory_t *shm, const log_entry_t *entry);
int  region_a_pop(shared_memory_t *shm, log_entry_t *entry, int timeout_sec);

/* ── Region B circular buffer operations (process-shared) ──────────── */
void region_b_push(shared_memory_t *shm, int level, const log_entry_t *entry);
int  region_b_pop(shared_memory_t *shm, int level, log_entry_t *entry);

/* ── Region D circular buffer operations (process-shared) ──────────── */
void region_d_push(shared_memory_t *shm, const log_entry_t *entry);
int  region_d_pop(shared_memory_t *shm, log_entry_t *entry);

#endif /* SHM_H */
