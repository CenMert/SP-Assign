#define _POSIX_C_SOURCE 200809L

#include "courier.h"
#include "queue.h"

#include <stdio.h>
#include <time.h>

static void sleep_ms(long ms) {
    struct timespec ts;
    ts.tv_sec  = ms / 1000;
    ts.tv_nsec = (ms % 1000) * 1000000L;
    nanosleep(&ts, NULL);
}

void *courier_fn(void *arg) {
    courier_arg_t *ca = (courier_arg_t *)arg;

    while (1) {
        pthread_mutex_lock(&g_queue.mutex);

        /* Log WAITING once before blocking, only if we'll actually block */
        if (g_queue.count == 0 && !g_shutdown && !g_queue.done) {
            pthread_mutex_unlock(&g_queue.mutex);

            pthread_mutex_lock(&log_mutex);
            printf("[COURIER-%d] WAITING\n", ca->id);
            fflush(stdout);
            pthread_mutex_unlock(&log_mutex);

            pthread_mutex_lock(&g_queue.mutex);
        }

        /* Block until an order is available, or shutdown/done */
        while (g_queue.count == 0 && !g_shutdown && !g_queue.done)
            pthread_cond_wait(&g_queue.cond, &g_queue.mutex);

        /* Nothing left to do */
        if (g_queue.count == 0) {
            pthread_mutex_unlock(&g_queue.mutex);
            break;
        }

        order_t order = pqueue_pop_locked(&g_queue);

        /* Last order taken: mark done and wake all waiting couriers */
        if (g_queue.count == 0) {
            g_queue.done = 1;
            pthread_cond_broadcast(&g_queue.cond);
        }
        pthread_mutex_unlock(&g_queue.mutex);

        long dur_ms = (long)order.duration * 500L;

        pthread_mutex_lock(&log_mutex);
        printf("[COURIER-%d] DELIVERY_START id=%d recipient=%s priority=%s\n",
               ca->id, order.id, order.name, priority_str(order.priority));
        fflush(stdout);
        pthread_mutex_unlock(&log_mutex);

        sleep_ms(dur_ms);

        pthread_mutex_lock(&log_mutex);
        printf("[COURIER-%d] DELIVERY_COMPLETE id=%d recipient=%s duration=%ldms\n",
               ca->id, order.id, order.name, dur_ms);
        fflush(stdout);
        pthread_mutex_unlock(&log_mutex);

        atomic_fetch_add(&completed_orders, 1);
        atomic_fetch_add(&total_delivery_time, dur_ms);
        ca->completed++;
        ca->total_time_ms += dur_ms;
    }

    pthread_mutex_lock(&log_mutex);
    printf("[COURIER-%d] SHIFT_OVER\n", ca->id);
    fflush(stdout);
    pthread_mutex_unlock(&log_mutex);

    return NULL;
}
