#include "hw3.h"

static void lock_two_floors(FloorState *a, FloorState *b) {
    if (a < b) {
        sem_wait_checked(&a->lock);
        sem_wait_checked(&b->lock);
    } else if (a > b) {
        sem_wait_checked(&b->lock);
        sem_wait_checked(&a->lock);
    } else {
        sem_wait_checked(&a->lock);
    }
}

static void unlock_two_floors(FloorState *a, FloorState *b) {
    if (a < b) {
        sem_post_checked(&b->lock);
        sem_post_checked(&a->lock);
    } else if (a > b) {
        sem_post_checked(&a->lock);
        sem_post_checked(&b->lock);
    } else {
        sem_post_checked(&a->lock);
    }
}

void word_carrier_loop(SharedState *shm, int carrier_idx, int home_floor) {
    while (!shm->shutdown && !g_stop_requested) {
        int idx = -1;
        sem_wait_checked(&shm->rr_lock);
        if (shm->num_words > 0) {
            idx = shm->rr_next % shm->num_words;
            shm->rr_next = (shm->rr_next + 1) % shm->num_words;
        }
        sem_post_checked(&shm->rr_lock);

        if (idx < 0) {
            sleep_micros(1000);
            continue;
        }

        Word *w = &shm->words[idx];
        sem_wait_checked(&w->lock);
        if (w->completed || w->admitted || w->claimed) {
            sem_post_checked(&w->lock);
            sleep_micros(1000);
            continue;
        }
        FloorState *fa = &shm->floors[home_floor];
        FloorState *fs = &shm->floors[w->sorting_floor];

        w->claimed = 1;
        log_line("[PID:%d] Word-carrier-process_%d claimed word %d", getpid(), carrier_idx, w->id);

        lock_two_floors(fa, fs);

        int ok = (fa->active_words < shm->max_words_per_floor) &&
                 (fs->active_words < shm->max_words_per_floor);

        if (ok && !w->admitted && !w->completed) {
            fa->active_words++;
            if (fs != fa) fs->active_words++;
            w->arrival_floor = home_floor;
            w->admitted = 1;
            shm->word_carrier_stats[carrier_idx].words_admitted++;
            log_line("[PID:%d] Word %d admitted to floor %d (sorting floor: %d)",
                     getpid(), w->id, home_floor, w->sorting_floor);
        } else {
            w->claimed = 0;
            sem_wait_checked(&shm->stats.lock);
            shm->stats.retries++;
            sem_post_checked(&shm->stats.lock);
        }

        unlock_two_floors(fa, fs);
        sem_post_checked(&w->lock);

        sleep_micros(1000);
    }

    _exit(0);
}

static int claim_char_on_floor(SharedState *shm, int floor, int *word_idx, int *char_idx, char *ch_out) {
    for (int wi = 0; wi < shm->num_words; ++wi) {
        Word *w = &shm->words[wi];

        sem_wait_checked(&w->lock);
        if (!(w->admitted && !w->completed && w->arrival_floor == floor)) {
            sem_post_checked(&w->lock);
            continue;
        }

        for (int ci = 0; ci < w->len; ++ci) {
            if (!w->char_claimed[ci] && !w->char_delivered[ci]) {
                w->char_claimed[ci] = 1;
                *word_idx = wi;
                *char_idx = ci;
                *ch_out = w->text[ci];
                sem_post_checked(&w->lock);
                return 1;
            }
        }

        sem_post_checked(&w->lock);
    }

    return 0;
}

void letter_carrier_loop(SharedState *shm, int carrier_idx, int initial_floor, const Config *cfg) {
    LetterCarrierState *state = &shm->letter_states[carrier_idx];
    state->current_floor = initial_floor;
    state->busy = 0;
    state->alive = 1;

    sem_wait_checked(&shm->floors[initial_floor].lock);
    shm->floors[initial_floor].letter_carriers_on_floor++;
    sem_post_checked(&shm->floors[initial_floor].lock);

    while (!shm->shutdown && !g_stop_requested) {
        int word_idx = -1, char_idx = -1;
        char ch = 0;
        int floor = state->current_floor;

        if (claim_char_on_floor(shm, floor, &word_idx, &char_idx, &ch)) {
            Word *w = &shm->words[word_idx];
            int to_floor;

            sem_wait_checked(&w->lock);
            to_floor = w->sorting_floor;
            sem_post_checked(&w->lock);

            if (to_floor == floor) {
                sem_wait_checked(&w->lock);
                int placed = place_char_first_empty_nonfixed(w, ch);
                if (placed >= 0) {
                    w->char_delivered[char_idx] = 1;
                } else {
                    w->char_claimed[char_idx] = 0;
                }
                sem_post_checked(&w->lock);

                if (placed < 0) {
                    sem_wait_checked(&shm->stats.lock);
                    shm->stats.retries++;
                    sem_post_checked(&shm->stats.lock);
                    sleep_micros(500);
                    continue;
                }

                sem_wait_checked(&shm->stats.lock);
                shm->stats.chars_transported++;
                sem_post_checked(&shm->stats.lock);
                shm->letter_carrier_stats[carrier_idx].chars_delivered++;

                log_line("[PID:%d] Letter-carrier %d directly placed '%c' of word %d on floor %d",
                         getpid(), carrier_idx, ch, w->id, floor);
                continue;
            }

            state->busy = 1;
            DeliveryRequest req;
            req.carrier_idx = carrier_idx;
            req.from_floor = floor;
            req.to_floor = to_floor;
            req.word_idx = word_idx;
            req.char_idx = char_idx;
            req.ch = ch;

            if (enqueue_delivery(shm, &req) != 0) {
                sem_wait_checked(&w->lock);
                w->char_claimed[char_idx] = 0;
                sem_post_checked(&w->lock);
                state->busy = 0;
                sleep_micros(1000);
                continue;
            }

            log_line("[PID:%d] Letter-carrier %d requested delivery elevator: %d -> %d (word %d, '%c')",
                     getpid(), carrier_idx, floor, to_floor, w->id, ch);

            sem_wait_checked(&state->delivery_done);
            sleep_micros(1000);
            continue;
        }

        if (all_words_completed(shm)) {
            sleep_micros(10000);
            continue;
        }

        int to_floor = rand() % cfg->num_floors;
        if (to_floor == state->current_floor && cfg->num_floors > 1) {
            to_floor = (to_floor + 1) % cfg->num_floors;
        }

        state->busy = 1;
        RepositionRequest rr;
        rr.carrier_idx = carrier_idx;
        rr.from_floor = state->current_floor;
        rr.to_floor = to_floor;

        if (enqueue_reposition(shm, &rr) == 0) {
            log_line("[PID:%d] Letter-carrier %d requested reposition: %d -> %d",
                     getpid(), carrier_idx, rr.from_floor, rr.to_floor);
            sem_wait_checked(&state->reposition_done);
            sleep_micros(5000);
        } else {
            state->busy = 0;
            sleep_micros(1000);
        }
    }

    sem_wait_checked(&shm->floors[state->current_floor].lock);
    if (shm->floors[state->current_floor].letter_carriers_on_floor > 0) {
        shm->floors[state->current_floor].letter_carriers_on_floor--;
    }
    sem_post_checked(&shm->floors[state->current_floor].lock);
    state->alive = 0;

    _exit(0);
}
