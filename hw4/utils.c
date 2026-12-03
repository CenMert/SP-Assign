#include "utils.h"
#include <stdlib.h>
#include <string.h>

void *safe_malloc(size_t size) {
    /* malloc wrapper that exits on failure */
    void *ptr = malloc(size);
    if (!ptr) {
        LOG_ERR("malloc(%zu) failed", size);
        exit(EXIT_FAILURE);
    }
    return ptr;
}

int count_keyword_overlapping(const char *text, const char *keyword) {
    /* Sliding window search: advance by exactly 1 byte to catch overlaps.
       E.g. "errorerror" + "error" → 2 matches (at index 0 and 5).
       E.g. "aaaa" + "aa" → 3 matches (at index 0, 1, 2). */
    if (!text || !keyword) return 0;

    int count = 0;
    size_t tlen = strlen(text);
    size_t klen = strlen(keyword);

    if (klen == 0 || klen > tlen) return 0;

    for (size_t i = 0; i <= tlen - klen; i++) {
        if (memcmp(text + i, keyword, klen) == 0)
            count++;
    }
    return count;
}

int get_level_weight(log_level_t level) {
    /* Returns level weight: ERROR=4, WARN=3, INFO=2, DEBUG=1 */
    switch (level) {
    case LEVEL_ERROR: return WEIGHT_ERROR;
    case LEVEL_WARN:  return WEIGHT_WARN;
    case LEVEL_INFO:  return WEIGHT_INFO;
    case LEVEL_DEBUG: return WEIGHT_DEBUG;
    default:          return 0;
    }
}

const char *level_to_string(log_level_t level) {
    /* Convert enum to string representation */
    switch (level) {
    case LEVEL_ERROR: return "ERROR";
    case LEVEL_WARN:  return "WARN";
    case LEVEL_INFO:  return "INFO";
    case LEVEL_DEBUG: return "DEBUG";
    default:          return "UNKNOWN";
    }
}

int string_to_level(const char *str, log_level_t *out) {
    /* Convert string to log_level_t. Returns 0 on success, -1 on invalid. */
    if (strcmp(str, "ERROR") == 0)      { *out = LEVEL_ERROR; return 0; }
    else if (strcmp(str, "WARN") == 0)  { *out = LEVEL_WARN;  return 0; }
    else if (strcmp(str, "INFO") == 0)  { *out = LEVEL_INFO;  return 0; }
    else if (strcmp(str, "DEBUG") == 0) { *out = LEVEL_DEBUG; return 0; }
    return -1;
}

int level_index(log_level_t level) {
    /* Level index is same as enum value */
    return (int)level;
}
