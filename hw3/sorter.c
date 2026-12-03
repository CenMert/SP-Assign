#include "hw3.h"

static void maybe_mark_completed(SharedState *shm, Word *w) {
    for (int i = 0; i < w->len; ++i) {
        if (!w->fixed[i]) return;
    }

    if (!w->completed) {
        w->completed = 1;

        if (w->arrival_floor >= 0 && w->arrival_floor < shm->num_floors) {
            FloorState *fa = &shm->floors[w->arrival_floor];
            FloorState *fs = &shm->floors[w->sorting_floor];

            if (fa < fs) {
                sem_wait_checked(&fa->lock);
                sem_wait_checked(&fs->lock);
            } else if (fa > fs) {
                sem_wait_checked(&fs->lock);
                sem_wait_checked(&fa->lock);
            } else {
                sem_wait_checked(&fa->lock);
            }

            if (fa->active_words > 0) fa->active_words--;
            if (fs != fa && fs->active_words > 0) fs->active_words--;

            if (fa < fs) {
                sem_post_checked(&fs->lock);
                sem_post_checked(&fa->lock);
            } else if (fa > fs) {
                sem_post_checked(&fa->lock);
                sem_post_checked(&fs->lock);
            } else {
                sem_post_checked(&fa->lock);
            }
        }

        log_line("[PID:%d] Word %d COMPLETED", getpid(), w->id);
    }
}

static int sort_one_word(SharedState *shm, Word *w) {
    int changed = 0;

    for (int i = 0; i < w->len; ++i) {
        if (!w->occupied[i] || w->fixed[i]) continue;

        char c = w->sorting_area[i];

        if (c == w->text[i]) {
            w->fixed[i] = 1;
            changed = 1;
            continue;
        }

        int target = -1;
        for (int j = 0; j < w->len; ++j) {
            if (!w->fixed[j] && w->text[j] == c) {
                target = j;
                break;
            }
        }

        if (target < 0 || target == i) continue;

        if (!w->occupied[target]) {
            w->sorting_area[target] = w->sorting_area[i];
            w->occupied[target] = 1;
            w->occupied[i] = 0;
            changed = 1;
        } else if (!w->fixed[target]) {
            char tmp = w->sorting_area[target];
            w->sorting_area[target] = w->sorting_area[i];
            w->sorting_area[i] = tmp;
            changed = 1;
        }

        if (w->occupied[target] && w->sorting_area[target] == w->text[target]) {
            w->fixed[target] = 1;
            changed = 1;
        }
        if (w->occupied[i] && w->sorting_area[i] == w->text[i]) {
            w->fixed[i] = 1;
            changed = 1;
        }
    }

    maybe_mark_completed(shm, w);
    return changed;
}

void sorter_loop(SharedState *shm, int sorter_idx, int floor) {
    (void)sorter_idx;

    while (!shm->shutdown && !g_stop_requested) {
        int did_work = 0;

        for (int wi = 0; wi < shm->num_words; ++wi) {
            Word *w = &shm->words[wi];

            sem_wait_checked(&w->lock);
            if (!(w->admitted && !w->completed && w->sorting_floor == floor)) {
                sem_post_checked(&w->lock);
                continue;
            }

            if (sort_one_word(shm, w)) {
                shm->sorter_stats[sorter_idx].sort_steps++;
                did_work = 1;
            }
            sem_post_checked(&w->lock);
        }

        if (!did_work) {
            sleep_micros(3000);
        }
    }

    _exit(0);
}
