#define _POSIX_C_SOURCE 200809L

#include "queue.h"
#include <stdlib.h>

const char *priority_str(priority_t p) {
    switch (p) {
    case PRIORITY_EXPRESS:  return "EXPRESS";
    case PRIORITY_STANDARD: return "STANDARD";
    case PRIORITY_ECONOMY:  return "ECONOMY";
    default:                return "UNKNOWN";
    }
}

static int order_cmp(const void *a, const void *b) {
    const order_t *oa = (const order_t *)a;
    const order_t *ob = (const order_t *)b;
    /* Sort descending by priority level: ECONOMY(3) at low indices, EXPRESS(1) at high */
    if (oa->priority != ob->priority)
        return (int)ob->priority - (int)oa->priority;
    /* Among equal priority: higher id at low indices, lower id at high (popped first) */
    return ob->id - oa->id;
}

void pqueue_init(pqueue_t *q, int initial_cap) {
    q->orders   = malloc((size_t)initial_cap * sizeof(order_t));
    q->count    = 0;
    q->capacity = initial_cap;
    q->done     = 0;
    pthread_mutex_init(&q->mutex, NULL);
    pthread_cond_init(&q->cond, NULL);
}

void pqueue_push(pqueue_t *q, const order_t *o) {
    if (q->count == q->capacity) {
        q->capacity *= 2;
        q->orders = realloc(q->orders, (size_t)q->capacity * sizeof(order_t));
    }
    q->orders[q->count++] = *o;
}

void pqueue_sort(pqueue_t *q) {
    if (q->count > 0)
        qsort(q->orders, (size_t)q->count, sizeof(order_t), order_cmp);
}

/* Caller must hold q->mutex. Returns the highest-priority order. */
order_t pqueue_pop_locked(pqueue_t *q) {
    return q->orders[--q->count];
}

void pqueue_destroy(pqueue_t *q) {
    free(q->orders);
    q->orders = NULL;
    pthread_mutex_destroy(&q->mutex);
    pthread_cond_destroy(&q->cond);
}
