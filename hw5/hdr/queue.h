#ifndef QUEUE_H
#define QUEUE_H

#include "types.h"

void        pqueue_init(pqueue_t *q, int initial_cap);
void        pqueue_push(pqueue_t *q, const order_t *o);
void        pqueue_sort(pqueue_t *q);
order_t     pqueue_pop_locked(pqueue_t *q); /* caller must hold q->mutex */
void        pqueue_destroy(pqueue_t *q);

const char *priority_str(priority_t p);

#endif /* QUEUE_H */
