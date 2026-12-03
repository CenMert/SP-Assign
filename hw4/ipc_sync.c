#include "ipc_sync.h"
#include <stdio.h>
#include <string.h>

int init_process_shared_mutex(pthread_mutex_t *mtx) {
    /* Initialize mutex with PTHREAD_PROCESS_SHARED for cross-process use. */
    pthread_mutexattr_t attr;
    pthread_mutexattr_init(&attr);
    pthread_mutexattr_setpshared(&attr, PTHREAD_PROCESS_SHARED);
    int ret = pthread_mutex_init(mtx, &attr);
    pthread_mutexattr_destroy(&attr);
    if (ret != 0) {
        fprintf(stderr, "ERROR: pthread_mutex_init (process-shared) failed: %s\n",
                strerror(ret));
    }
    return ret;
}

int init_process_shared_cond(pthread_cond_t *cond) {
    /* Initialize condvar with PTHREAD_PROCESS_SHARED for cross-process use. */
    pthread_condattr_t attr;
    pthread_condattr_init(&attr);
    pthread_condattr_setpshared(&attr, PTHREAD_PROCESS_SHARED);
    int ret = pthread_cond_init(cond, &attr);
    pthread_condattr_destroy(&attr);
    if (ret != 0) {
        fprintf(stderr, "ERROR: pthread_cond_init (process-shared) failed: %s\n",
                strerror(ret));
    }
    return ret;
}

int init_process_shared_sem(sem_t *sem, unsigned int value) {
    /* Initialize unnamed semaphore with pshared=1 for cross-process use. */
    if (sem_init(sem, 1, value) != 0) {
        perror("ERROR: sem_init (process-shared) failed");
        return -1;
    }
    return 0;
}

int init_default_mutex(pthread_mutex_t *mtx) {
    /* Initialize mutex with default attributes (for Reader internal buffer). */
    int ret = pthread_mutex_init(mtx, NULL);
    if (ret != 0) {
        fprintf(stderr, "ERROR: pthread_mutex_init (default) failed: %s\n",
                strerror(ret));
    }
    return ret;
}

int init_default_cond(pthread_cond_t *cond) {
    /* Initialize condvar with default attributes (for Reader internal buffer). */
    int ret = pthread_cond_init(cond, NULL);
    if (ret != 0) {
        fprintf(stderr, "ERROR: pthread_cond_init (default) failed: %s\n",
                strerror(ret));
    }
    return ret;
}

int init_barrier(pthread_barrier_t *barrier, unsigned int count) {
    /* Initialize barrier for synchronizing count threads. */
    int ret = pthread_barrier_init(barrier, NULL, count);
    if (ret != 0) {
        fprintf(stderr, "ERROR: pthread_barrier_init failed: %s\n", strerror(ret));
    }
    return ret;
}

void destroy_mutex(pthread_mutex_t *mtx) {
    pthread_mutex_destroy(mtx);
}

void destroy_cond(pthread_cond_t *cond) {
    pthread_cond_destroy(cond);
}

void destroy_sem(sem_t *sem) {
    sem_destroy(sem);
}

void destroy_barrier(pthread_barrier_t *barrier) {
    pthread_barrier_destroy(barrier);
}
