#ifndef COURIER_H
#define COURIER_H

#include "types.h"

/* Globals defined in main.c, used in courier.c */
extern volatile sig_atomic_t g_shutdown;
extern pthread_mutex_t       log_mutex;
extern pqueue_t              g_queue;
extern _Atomic long          completed_orders;
extern _Atomic long          cancelled_orders;
extern _Atomic long          total_delivery_time;

void *courier_fn(void *arg);

#endif /* COURIER_H */
