#ifndef IPC_SYNC_H
#define IPC_SYNC_H

#include <pthread.h>
#include <semaphore.h>

/* Initialize a mutex with PTHREAD_PROCESS_SHARED attribute. */
int init_process_shared_mutex(pthread_mutex_t *mtx);

/* Initialize a condvar with PTHREAD_PROCESS_SHARED attribute. */
int init_process_shared_cond(pthread_cond_t *cond);

/* Initialize an unnamed semaphore with pshared=1. */
int init_process_shared_sem(sem_t *sem, unsigned int value);

/* Initialize a mutex with default attributes (for Reader internal buffer). */
int init_default_mutex(pthread_mutex_t *mtx);

/* Initialize a condvar with default attributes (for Reader internal buffer). */
int init_default_cond(pthread_cond_t *cond);

/* Initialize a barrier for count threads. */
int init_barrier(pthread_barrier_t *barrier, unsigned int count);

/* Destroy helpers */
void destroy_mutex(pthread_mutex_t *mtx);
void destroy_cond(pthread_cond_t *cond);
void destroy_sem(sem_t *sem);
void destroy_barrier(pthread_barrier_t *barrier);

#endif /* IPC_SYNC_H */
