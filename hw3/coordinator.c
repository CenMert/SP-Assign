#include "hw3.h"

static SharedState *g_shm = NULL;
static ChildInfo g_children[MAX_CHILDREN];
static int g_child_count = 0;
static SharedState *g_sort_ctx = NULL;
static Config g_cfg;

static void on_sigint(int sig) {
    (void)sig;
    g_stop_requested = 1;
    if (g_shm) g_shm->shutdown = 1;
}

static void init_shared(SharedState *shm, const Config *cfg) {
    memset(shm, 0, sizeof(*shm));
    if (sem_init(&shm->log_lock, 1, 1) != 0) die_perror("sem_init log_lock");
    shm->num_floors = cfg->num_floors;
    shm->max_words_per_floor = cfg->max_words_per_floor;

    shm->delivery_floor = 0;
    shm->delivery_dir = DIR_UP;
    shm->reposition_floor = 0;
    shm->reposition_dir = DIR_UP;

    if (sem_init(&shm->rr_lock, 1, 1) != 0) die_perror("sem_init rr_lock");
    if (sem_init(&shm->stats.lock, 1, 1) != 0) die_perror("sem_init stats");

    if (sem_init(&shm->delivery_q.lock, 1, 1) != 0) die_perror("sem_init delivery lock");
    if (sem_init(&shm->delivery_q.has_items, 1, 0) != 0) die_perror("sem_init delivery items");

    if (sem_init(&shm->reposition_q.lock, 1, 1) != 0) die_perror("sem_init reposition lock");
    if (sem_init(&shm->reposition_q.has_items, 1, 0) != 0) die_perror("sem_init reposition items");

    for (int i = 0; i < cfg->num_floors; ++i) {
        if (sem_init(&shm->floors[i].lock, 1, 1) != 0) {
            die_perror("sem_init floor");
        }
        shm->floors[i].active_words = 0;
    }

    for (int i = 0; i < MAX_CHILDREN; ++i) {
        if (sem_init(&shm->letter_states[i].delivery_done, 1, 0) != 0) {
            die_perror("sem_init delivery_done");
        }
        if (sem_init(&shm->letter_states[i].reposition_done, 1, 0) != 0) {
            die_perror("sem_init reposition_done");
        }
    }
}

static void append_child(pid_t pid, int role, int index, int floor) {
    if (g_child_count >= MAX_CHILDREN) {
        fprintf(stderr, "Too many children.\n");
        exit(EXIT_FAILURE);
    }
    g_children[g_child_count].pid = pid;
    g_children[g_child_count].role = role;
    g_children[g_child_count].index = index;
    g_children[g_child_count].floor = floor;
    g_child_count++;
}

static int spawn_letter_carrier(SharedState *shm, const Config *cfg, int floor) {
    if (shm->next_letter_carrier_idx >= MAX_CHILDREN) {
        return -1;
    }

    int idx = shm->next_letter_carrier_idx++;
    pid_t pid = fork();
    if (pid < 0) {
        return -1;
    }
    if (pid == 0) {
        srand((unsigned int)(time(NULL) ^ getpid()));
        letter_carrier_loop(shm, idx, floor, cfg);
    }

    append_child(pid, ROLE_LETTER_CARRIER, idx, floor);
    log_line("[PID:%d] Letter-carrier-process_%d initialized on floor %d", pid, idx, floor);
    shm->total_letter_carriers++;
    return 0;
}

static void spawn_processes(SharedState *shm, const Config *cfg) {
    int wc_index = 0;
    int lc_index = 0;
    int s_index = 0;

    for (int floor = 0; floor < cfg->num_floors; ++floor) {
        log_line("--- Initializing Floor %d ---", floor);

        for (int i = 0; i < cfg->word_carriers_per_floor; ++i) {
            pid_t pid = fork();
            if (pid < 0) die_perror("fork word carrier");
            if (pid == 0) {
                word_carrier_loop(shm, wc_index, floor);
            }
            append_child(pid, ROLE_WORD_CARRIER, wc_index, floor);
            log_line("[PID:%d] Word-carrier-process_%d initialized on floor %d", pid, wc_index, floor);
            wc_index++;
        }

        for (int i = 0; i < cfg->letter_carriers_per_floor; ++i) {
            if (spawn_letter_carrier(shm, cfg, floor) != 0) {
                die_perror("fork letter carrier");
            }
            lc_index++;
        }

        for (int i = 0; i < cfg->sorting_processes_per_floor; ++i) {
            pid_t pid = fork();
            if (pid < 0) die_perror("fork sorter");
            if (pid == 0) {
                sorter_loop(shm, s_index, floor);
            }
            append_child(pid, ROLE_SORTER, s_index, floor);
            log_line("[PID:%d] Sorting-process_%d initialized on floor %d", pid, s_index, floor);
            s_index++;
        }
    }

    pid_t dpid = fork();
    if (dpid < 0) die_perror("fork delivery elevator");
    if (dpid == 0) {
        delivery_elevator_loop(shm, cfg);
    }
    append_child(dpid, ROLE_DELIVERY_ELEVATOR, 0, -1);
    log_line("[PID:%d] Delivery elevator process started", dpid);

    pid_t rpid = fork();
    if (rpid < 0) die_perror("fork reposition elevator");
    if (rpid == 0) {
        reposition_elevator_loop(shm, cfg);
    }
    append_child(rpid, ROLE_REPOSITION_ELEVATOR, 0, -1);
    log_line("[PID:%d] Reposition elevator process started", rpid);

    shm->total_word_carriers = wc_index;
    shm->total_letter_carriers = lc_index;
    shm->next_letter_carrier_idx = lc_index;
    shm->total_sorters = s_index;
}

static void refill_empty_floors(SharedState *shm, const Config *cfg) {
    const long long refill_cooldown_us = 200000;
    long long now_us = monotonic_micros();

    for (int floor = 0; floor < cfg->num_floors; ++floor) {
        int need_spawn = 0;

        sem_wait_checked(&shm->floors[floor].lock);
        if (shm->floors[floor].letter_carriers_on_floor == 0 &&
            now_us >= shm->refill_guard_until_us[floor]) {
            need_spawn = 1;
            shm->refill_guard_until_us[floor] = now_us + refill_cooldown_us;
        }
        sem_post_checked(&shm->floors[floor].lock);

        if (!need_spawn || shm->shutdown) {
            continue;
        }

        for (int i = 0; i < cfg->letter_carriers_per_floor; ++i) {
            if (spawn_letter_carrier(shm, cfg, floor) != 0) {
                fprintf(stderr, "Failed to spawn refill letter carrier on floor %d\n", floor);
                break;
            }
        }
    }
}

static int cmp_word_idx(const void *a, const void *b) {
    SharedState *shm = g_sort_ctx;
    int ia = *(const int *)a;
    int ib = *(const int *)b;

    const Word *wa = &shm->words[ia];
    const Word *wb = &shm->words[ib];

    if (wa->sorting_floor != wb->sorting_floor) {
        return wa->sorting_floor - wb->sorting_floor;
    }
    return wa->id - wb->id;
}

static int write_output_file(const Config *cfg, SharedState *shm) {
    FILE *fp = fopen(cfg->output_file, "w");
    if (!fp) {
        perror("fopen output");
        return -1;
    }

    int *idx = calloc((size_t)shm->num_words, sizeof(int));
    if (!idx) {
        fclose(fp);
        return -1;
    }

    for (int i = 0; i < shm->num_words; ++i) idx[i] = i;

    g_sort_ctx = shm;
    qsort(idx, (size_t)shm->num_words, sizeof(int), cmp_word_idx);
    g_sort_ctx = NULL;

    for (int k = 0; k < shm->num_words; ++k) {
        Word *w = &shm->words[idx[k]];
        fprintf(fp, "%d %s %d\n", w->id, w->text, w->sorting_floor);
    }

    free(idx);
    fclose(fp);
    return 0;
}

static void shutdown_children(void) {
    for (int i = 0; i < g_child_count; ++i) {
        safe_kill(g_children[i].pid, SIGTERM);
    }

    for (int i = 0; i < g_child_count; ++i) {
        int status;
        (void)waitpid(g_children[i].pid, &status, 0);
    }
}

int run_coordinator(const Config *cfg) {
    g_cfg = *cfg;

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_sigint;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    if (sigaction(SIGINT, &sa, NULL) != 0) {
        die_perror("sigaction");
    }

    SharedState *shm = mmap(NULL, sizeof(SharedState), PROT_READ | PROT_WRITE,
                            MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    if (shm == MAP_FAILED) die_perror("mmap");

    g_shm = shm;

    init_shared(shm, cfg);
    set_logging_shared_state(shm);

    log_line("Program is starting...");
    log_line("Shared memory is initialized...");
    log_line("Synchronization primitives are created...");
    log_line("Input file is being read...");

    if (load_input_words(cfg, shm) != 0) {
        munmap(shm, sizeof(SharedState));
        return -1;
    }

    log_line("Processes are being created...");
    log_line("[PID:%d] Parent process started", getpid());
    spawn_processes(shm, cfg);

    while (!g_stop_requested) {
        if (all_words_completed(shm)) break;
        refill_empty_floors(shm, &g_cfg);
        sleep_micros(5000);
    }

    shm->shutdown = 1;

    for (int i = 0; i < 8; ++i) {
        sem_post_checked(&shm->delivery_q.has_items);
        sem_post_checked(&shm->reposition_q.has_items);
    }

    shutdown_children();

    if (!g_stop_requested) {
        if (write_output_file(cfg, shm) != 0) {
            fprintf(stderr, "Failed to write output file.\n");
            munmap(shm, sizeof(SharedState));
            return -1;
        }

        log_line("System Summary:");
        log_line("Total words: %d", shm->num_words);

        int completed = 0;
        for (int i = 0; i < shm->num_words; ++i) {
            if (shm->words[i].completed) completed++;
        }

        log_line("Completed words: %d", completed);
        log_line("Retries: %d", shm->stats.retries);
        log_line("Characters transported: %d", shm->stats.chars_transported);
        log_line("Delivery elevator operations: %d", shm->stats.delivery_ops);
        log_line("Reposition elevator operations: %d", shm->stats.reposition_ops);

        log_line("Per-process statistics:");
        for (int i = 0; i < shm->total_word_carriers; ++i) {
            log_line("Word-carrier[%d] admitted=%d", i, shm->word_carrier_stats[i].words_admitted);
        }
        for (int i = 0; i < shm->next_letter_carrier_idx; ++i) {
            if (shm->letter_states[i].alive || shm->letter_carrier_stats[i].chars_delivered > 0) {
                log_line("Letter-carrier[%d] delivered=%d", i, shm->letter_carrier_stats[i].chars_delivered);
            }
        }
        for (int i = 0; i < shm->total_sorters; ++i) {
            log_line("Sorter[%d] steps=%d", i, shm->sorter_stats[i].sort_steps);
        }
    }

    munmap(shm, sizeof(SharedState));
    return g_stop_requested ? 1 : 0;
}
