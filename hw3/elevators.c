#include "hw3.h"

static int g_sort_dir = DIR_UP;

static int cmp_delivery_from(const void *a, const void *b) {
    const DeliveryRequest *ra = (const DeliveryRequest *)a;
    const DeliveryRequest *rb = (const DeliveryRequest *)b;
    if (ra->from_floor == rb->from_floor) return ra->carrier_idx - rb->carrier_idx;
    return (g_sort_dir == DIR_UP) ? (ra->from_floor - rb->from_floor)
                                  : (rb->from_floor - ra->from_floor);
}

static int cmp_delivery_to(const void *a, const void *b) {
    const DeliveryRequest *ra = (const DeliveryRequest *)a;
    const DeliveryRequest *rb = (const DeliveryRequest *)b;
    if (ra->to_floor == rb->to_floor) return ra->carrier_idx - rb->carrier_idx;
    return (g_sort_dir == DIR_UP) ? (ra->to_floor - rb->to_floor)
                                  : (rb->to_floor - ra->to_floor);
}

static int cmp_reposition_from(const void *a, const void *b) {
    const RepositionRequest *ra = (const RepositionRequest *)a;
    const RepositionRequest *rb = (const RepositionRequest *)b;
    if (ra->from_floor == rb->from_floor) return ra->carrier_idx - rb->carrier_idx;
    return (g_sort_dir == DIR_UP) ? (ra->from_floor - rb->from_floor)
                                  : (rb->from_floor - ra->from_floor);
}

static int cmp_reposition_to(const void *a, const void *b) {
    const RepositionRequest *ra = (const RepositionRequest *)a;
    const RepositionRequest *rb = (const RepositionRequest *)b;
    if (ra->to_floor == rb->to_floor) return ra->carrier_idx - rb->carrier_idx;
    return (g_sort_dir == DIR_UP) ? (ra->to_floor - rb->to_floor)
                                  : (rb->to_floor - ra->to_floor);
}

static void travel_to_floor(const char *name, SharedState *shm, int *floor, Direction *dir,
                            int target, int max_floor) {
    if (target == *floor) {
        return;
    }

    Direction want = (target > *floor) ? DIR_UP : DIR_DOWN;
    if (want == DIR_UP) {
        log_line("[PID:%d] %s moving UP", getpid(), name);
    } else {
        log_line("[PID:%d] %s moving DOWN", getpid(), name);
    }

    while (!shm->shutdown && !g_stop_requested && *floor != target) {
        *dir = (*floor < target) ? DIR_UP : DIR_DOWN;
        if (*dir == DIR_UP && *floor < max_floor) {
            (*floor)++;
        } else if (*dir == DIR_DOWN && *floor > 0) {
            (*floor)--;
        }

        log_line("[PID:%d] %s arrived at floor %d", getpid(), name, *floor);
        sleep_micros(1000);
    }

    if (*floor == 0) *dir = DIR_UP;
    if (*floor == max_floor) *dir = DIR_DOWN;
}

static int collect_delivery_batch(SharedState *shm, const Config *cfg,
                                  DeliveryRequest *batch, int max_batch) {
    if (max_batch <= 0) return 0;
    if (dequeue_delivery(shm, &batch[0]) != 0) return 0;

    int count = 1;
    int cap = cfg->delivery_capacity;
    if (cap < 1) cap = 1;
    if (cap > max_batch) cap = max_batch;

    while (count < cap) {
        DeliveryRequest next;
        if (try_dequeue_delivery(shm, &next) != 0) {
            break;
        }
        batch[count++] = next;
    }
    return count;
}

static int collect_reposition_batch(SharedState *shm, const Config *cfg,
                                    RepositionRequest *batch, int max_batch) {
    if (max_batch <= 0) return 0;
    if (dequeue_reposition(shm, &batch[0]) != 0) return 0;

    int count = 1;
    int cap = cfg->reposition_capacity;
    if (cap < 1) cap = 1;
    if (cap > max_batch) cap = max_batch;

    while (count < cap) {
        RepositionRequest next;
        if (try_dequeue_reposition(shm, &next) != 0) {
            break;
        }
        batch[count++] = next;
    }
    return count;
}

static void pickup_carrier_into_elevator(SharedState *shm, int carrier_idx) {
    LetterCarrierState *lc = &shm->letter_states[carrier_idx];
    int from = lc->current_floor;
    if (from < 0 || from >= shm->num_floors) {
        lc->current_floor = -1;
        return;
    }

    FloorState *ff = &shm->floors[from];
    sem_wait_checked(&ff->lock);
    if (ff->letter_carriers_on_floor > 0) ff->letter_carriers_on_floor--;
    sem_post_checked(&ff->lock);

    lc->current_floor = -1;
}

static void dropoff_carrier_from_elevator(SharedState *shm, int carrier_idx, int to_floor) {
    if (to_floor < 0 || to_floor >= shm->num_floors) return;

    LetterCarrierState *lc = &shm->letter_states[carrier_idx];
    FloorState *tf = &shm->floors[to_floor];
    sem_wait_checked(&tf->lock);
    tf->letter_carriers_on_floor++;
    sem_post_checked(&tf->lock);

    lc->current_floor = to_floor;
    lc->busy = 0;
}

void delivery_elevator_loop(SharedState *shm, const Config *cfg) {
    int max_floor = cfg->num_floors - 1;
    DeliveryRequest batch[256];

    while (!shm->shutdown && !g_stop_requested) {
        int n = collect_delivery_batch(shm, cfg, batch, 256);
        if (n <= 0) {
            continue;
        }
        if (shm->shutdown) break;

        g_sort_dir = shm->delivery_dir;
        qsort(batch, (size_t)n, sizeof(batch[0]), cmp_delivery_from);

        for (int i = 0; i < n; ++i) {
            travel_to_floor("Delivery elevator", shm,
                            &shm->delivery_floor, &shm->delivery_dir,
                            batch[i].from_floor, max_floor);
            pickup_carrier_into_elevator(shm, batch[i].carrier_idx);
        }

        g_sort_dir = shm->delivery_dir;
        qsort(batch, (size_t)n, sizeof(batch[0]), cmp_delivery_to);

        for (int i = 0; i < n; ++i) {
            DeliveryRequest *req = &batch[i];
            travel_to_floor("Delivery elevator", shm,
                            &shm->delivery_floor, &shm->delivery_dir,
                            req->to_floor, max_floor);

            Word *w = &shm->words[req->word_idx];
            sem_wait_checked(&w->lock);
            int placed = place_char_first_empty_nonfixed(w, req->ch);
            if (placed >= 0) {
                w->char_delivered[req->char_idx] = 1;
            } else {
                w->char_claimed[req->char_idx] = 0;
            }
            sem_post_checked(&w->lock);

            dropoff_carrier_from_elevator(shm, req->carrier_idx, req->to_floor);
            sem_post_checked(&shm->letter_states[req->carrier_idx].delivery_done);

            sem_wait_checked(&shm->stats.lock);
            if (placed >= 0) {
                shm->stats.chars_transported++;
                shm->letter_carrier_stats[req->carrier_idx].chars_delivered++;
            } else {
                shm->stats.retries++;
            }
            shm->stats.delivery_ops++;
            sem_post_checked(&shm->stats.lock);

            if (placed >= 0) {
                log_line("[PID:%d] Delivery elevator drop off at floor %d (currently 0 letter-carrier inside):",
                         getpid(), req->to_floor);
                log_line("    Letter-carrier-process_%d carrying char '%c' of word %d",
                         req->carrier_idx, req->ch, shm->words[req->word_idx].id);
            } else {
                log_line("[PID:%d] Delivery elevator could not place '%c' for word %d on floor %d, request released",
                         getpid(), req->ch, shm->words[req->word_idx].id, req->to_floor);
            }
        }
    }

    _exit(0);
}

void reposition_elevator_loop(SharedState *shm, const Config *cfg) {
    int max_floor = cfg->num_floors - 1;
    RepositionRequest batch[256];

    while (!shm->shutdown && !g_stop_requested) {
        int n = collect_reposition_batch(shm, cfg, batch, 256);
        if (n <= 0) {
            continue;
        }
        if (shm->shutdown) break;

        g_sort_dir = shm->reposition_dir;
        qsort(batch, (size_t)n, sizeof(batch[0]), cmp_reposition_from);

        for (int i = 0; i < n; ++i) {
            travel_to_floor("Reposition elevator", shm,
                            &shm->reposition_floor, &shm->reposition_dir,
                            batch[i].from_floor, max_floor);
            pickup_carrier_into_elevator(shm, batch[i].carrier_idx);
        }

        g_sort_dir = shm->reposition_dir;
        qsort(batch, (size_t)n, sizeof(batch[0]), cmp_reposition_to);

        for (int i = 0; i < n; ++i) {
            RepositionRequest *req = &batch[i];
            travel_to_floor("Reposition elevator", shm,
                            &shm->reposition_floor, &shm->reposition_dir,
                            req->to_floor, max_floor);
            dropoff_carrier_from_elevator(shm, req->carrier_idx, req->to_floor);
            sem_post_checked(&shm->letter_states[req->carrier_idx].reposition_done);

            sem_wait_checked(&shm->stats.lock);
            shm->stats.reposition_ops++;
            sem_post_checked(&shm->stats.lock);

            log_line("[PID:%d] Reposition elevator drop off at floor %d (currently 0 letter-carrier inside):",
                     getpid(), req->to_floor);
            log_line("    Letter-carrier-process_%d", req->carrier_idx);
        }
    }

    _exit(0);
}
