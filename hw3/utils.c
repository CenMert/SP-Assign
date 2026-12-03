#include "hw3.h"

volatile sig_atomic_t g_stop_requested = 0;
static SharedState *g_log_shm = NULL;

void set_logging_shared_state(SharedState *shm) {
    g_log_shm = shm;
}

void die_perror(const char *msg) {
    perror(msg);
    exit(EXIT_FAILURE);
}

void log_line(const char *fmt, ...) {
    if (g_log_shm) {
        sem_wait_checked(&g_log_shm->log_lock);
    }

    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    printf("\n");
    fflush(stdout);
    va_end(ap);

    if (g_log_shm) {
        sem_post_checked(&g_log_shm->log_lock);
    }
}

int sem_wait_checked(sem_t *s) {
    while (sem_wait(s) != 0) {
        if (errno == EINTR) continue;
        return -1;
    }
    return 0;
}

int sem_post_checked(sem_t *s) {
    return sem_post(s);
}

int enqueue_delivery(SharedState *shm, const DeliveryRequest *req) {
    if (sem_wait_checked(&shm->delivery_q.lock) != 0) return -1;
    if (shm->delivery_q.size >= MAX_QUEUE) {
        sem_post_checked(&shm->delivery_q.lock);
        return -1;
    }
    shm->delivery_q.items[shm->delivery_q.tail] = *req;
    shm->delivery_q.tail = (shm->delivery_q.tail + 1) % MAX_QUEUE;
    shm->delivery_q.size++;
    sem_post_checked(&shm->delivery_q.lock);
    sem_post_checked(&shm->delivery_q.has_items);
    return 0;
}

int dequeue_delivery(SharedState *shm, DeliveryRequest *req_out) {
    if (sem_wait_checked(&shm->delivery_q.has_items) != 0) return -1;
    if (sem_wait_checked(&shm->delivery_q.lock) != 0) return -1;

    if (shm->delivery_q.size <= 0) {
        sem_post_checked(&shm->delivery_q.lock);
        return -1;
    }

    *req_out = shm->delivery_q.items[shm->delivery_q.head];
    shm->delivery_q.head = (shm->delivery_q.head + 1) % MAX_QUEUE;
    shm->delivery_q.size--;

    sem_post_checked(&shm->delivery_q.lock);
    return 0;
}

int try_dequeue_delivery(SharedState *shm, DeliveryRequest *req_out) {
    if (sem_trywait(&shm->delivery_q.has_items) != 0) {
        if (errno == EAGAIN || errno == EINTR) {
            return -1;
        }
        return -1;
    }

    if (sem_wait_checked(&shm->delivery_q.lock) != 0) {
        return -1;
    }

    if (shm->delivery_q.size <= 0) {
        sem_post_checked(&shm->delivery_q.lock);
        return -1;
    }

    *req_out = shm->delivery_q.items[shm->delivery_q.head];
    shm->delivery_q.head = (shm->delivery_q.head + 1) % MAX_QUEUE;
    shm->delivery_q.size--;

    sem_post_checked(&shm->delivery_q.lock);
    return 0;
}

int enqueue_reposition(SharedState *shm, const RepositionRequest *req) {
    if (sem_wait_checked(&shm->reposition_q.lock) != 0) return -1;
    if (shm->reposition_q.size >= MAX_QUEUE) {
        sem_post_checked(&shm->reposition_q.lock);
        return -1;
    }
    shm->reposition_q.items[shm->reposition_q.tail] = *req;
    shm->reposition_q.tail = (shm->reposition_q.tail + 1) % MAX_QUEUE;
    shm->reposition_q.size++;
    sem_post_checked(&shm->reposition_q.lock);
    sem_post_checked(&shm->reposition_q.has_items);
    return 0;
}

int dequeue_reposition(SharedState *shm, RepositionRequest *req_out) {
    if (sem_wait_checked(&shm->reposition_q.has_items) != 0) return -1;
    if (sem_wait_checked(&shm->reposition_q.lock) != 0) return -1;

    if (shm->reposition_q.size <= 0) {
        sem_post_checked(&shm->reposition_q.lock);
        return -1;
    }

    *req_out = shm->reposition_q.items[shm->reposition_q.head];
    shm->reposition_q.head = (shm->reposition_q.head + 1) % MAX_QUEUE;
    shm->reposition_q.size--;

    sem_post_checked(&shm->reposition_q.lock);
    return 0;
}

int try_dequeue_reposition(SharedState *shm, RepositionRequest *req_out) {
    if (sem_trywait(&shm->reposition_q.has_items) != 0) {
        if (errno == EAGAIN || errno == EINTR) {
            return -1;
        }
        return -1;
    }

    if (sem_wait_checked(&shm->reposition_q.lock) != 0) {
        return -1;
    }

    if (shm->reposition_q.size <= 0) {
        sem_post_checked(&shm->reposition_q.lock);
        return -1;
    }

    *req_out = shm->reposition_q.items[shm->reposition_q.head];
    shm->reposition_q.head = (shm->reposition_q.head + 1) % MAX_QUEUE;
    shm->reposition_q.size--;

    sem_post_checked(&shm->reposition_q.lock);
    return 0;
}

int place_char_first_empty_nonfixed(Word *w, char ch) {
    for (int i = 0; i < w->len; ++i) {
        if (!w->fixed[i] && !w->occupied[i]) {
            w->sorting_area[i] = ch;
            w->occupied[i] = 1;
            return i;
        }
    }
    return -1;
}

int all_words_completed(const SharedState *shm) {
    for (int i = 0; i < shm->num_words; ++i) {
        if (!shm->words[i].completed) return 0;
    }
    return 1;
}

void safe_kill(pid_t pid, int sig) {
    if (pid > 0) {
        (void)kill(pid, sig);
    }
}

void sleep_micros(long micros) {
    if (micros <= 0) {
        return;
    }

    struct timespec ts;
    ts.tv_sec = micros / 1000000;
    ts.tv_nsec = (micros % 1000000) * 1000;

    while (nanosleep(&ts, &ts) != 0 && errno == EINTR) {
    }
}

long long monotonic_micros(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        return 0;
    }
    return (long long)ts.tv_sec * 1000000LL + (long long)(ts.tv_nsec / 1000);
}
