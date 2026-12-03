#ifndef UTILS_H
#define UTILS_H

#include "types.h"
#include <stdio.h>
#include <unistd.h>

/* ── Logging macros ────────────────────────────────────────────────── */
#define LOG_PARENT(fmt, ...) \
    printf("[PID:%d] " fmt "\n", getpid(), ##__VA_ARGS__)

#define LOG_PROCESS(fmt, ...) \
    printf("[PID:%d] " fmt "\n", getpid(), ##__VA_ARGS__)

#define LOG_THREAD(tid, fmt, ...) \
    printf("[PID:%d][TID:%d] " fmt "\n", getpid(), (int)(tid), ##__VA_ARGS__)

#define LOG_WATCHDOG(fmt, ...) \
    fprintf(stderr, "[WATCHDOG] " fmt "\n", ##__VA_ARGS__)

#define LOG_ERR(fmt, ...) \
    fprintf(stderr, "ERROR: " fmt "\n", ##__VA_ARGS__)

/* ── Safe wrappers ─────────────────────────────────────────────────── */

/* malloc with NULL check — exits on failure. */
void *safe_malloc(size_t size);

/* ── Keyword search ────────────────────────────────────────────────── */

/* Count overlapping occurrences of keyword in text using sliding window.
   Increments by exactly 1 byte to catch overlaps.
   E.g. "errorerror" with "error" → 2, "aaaa" with "aa" → 3. */
int count_keyword_overlapping(const char *text, const char *keyword);

/* ── Level helpers ─────────────────────────────────────────────────── */

/* Returns weight for a log level (ERROR=4, WARN=3, INFO=2, DEBUG=1). */
int get_level_weight(log_level_t level);

/* Convert log_level_t to string ("ERROR", "WARN", "INFO", "DEBUG"). */
const char *level_to_string(log_level_t level);

/* Convert string to log_level_t. Returns -1 if invalid. */
int string_to_level(const char *str, log_level_t *out);

/* Get level index (same as enum value). */
int level_index(log_level_t level);

#endif /* UTILS_H */
