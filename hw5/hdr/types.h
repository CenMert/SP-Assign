#ifndef TYPES_H
#define TYPES_H

#include <pthread.h>
#include <stdatomic.h>
#include <signal.h>

typedef enum {
    PRIORITY_EXPRESS  = 1,
    PRIORITY_STANDARD = 2,
    PRIORITY_ECONOMY  = 3
} priority_t;

typedef struct {
    int        id;
    char       name[33];
    priority_t priority;
    int        duration;    /* simulation units; 1 unit = 500ms */
} order_t;

typedef struct {
    order_t        *orders;
    int             count;
    int             capacity;
    int             done;   /* set to 1 when last order is popped */
    pthread_mutex_t mutex;
    pthread_cond_t  cond;
} pqueue_t;

typedef struct {
    int  id;                /* 1-based courier ID */
    long completed;
    long total_time_ms;
} courier_arg_t;

typedef struct {
    int  n_couriers;
    char input_file[256];
    char stats_file[256];
} config_t;

#endif /* TYPES_H */
