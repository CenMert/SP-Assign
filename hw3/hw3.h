#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#ifndef HW3_H
#define HW3_H

#include "shm_types.h"

#include <errno.h>
#include <fcntl.h>
#include <getopt.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

typedef struct {
    int num_floors;
    int word_carriers_per_floor;
    int letter_carriers_per_floor;
    int sorting_processes_per_floor;
    int max_words_per_floor;
    int delivery_capacity;
    int reposition_capacity;
    char input_file[512];
    char output_file[512];
} Config;

typedef struct {
    pid_t pid;
    int role;
    int index;
    int floor;
} ChildInfo;

extern volatile sig_atomic_t g_stop_requested;

enum {
    ROLE_WORD_CARRIER = 1,
    ROLE_LETTER_CARRIER = 2,
    ROLE_SORTER = 3,
    ROLE_DELIVERY_ELEVATOR = 4,
    ROLE_REPOSITION_ELEVATOR = 5
};

/* config.c */
int parse_args(int argc, char **argv, Config *cfg);

/* input.c */
int load_input_words(const Config *cfg, SharedState *shm);

/* coordinator.c */
int run_coordinator(const Config *cfg);

/* carriers.c */
void word_carrier_loop(SharedState *shm, int carrier_idx, int home_floor);
void letter_carrier_loop(SharedState *shm, int carrier_idx, int initial_floor, const Config *cfg);

/* sorter.c */
void sorter_loop(SharedState *shm, int sorter_idx, int floor);

/* elevators.c */
void delivery_elevator_loop(SharedState *shm, const Config *cfg);
void reposition_elevator_loop(SharedState *shm, const Config *cfg);

/* utils.c */
void die_perror(const char *msg);
void set_logging_shared_state(SharedState *shm);
void log_line(const char *fmt, ...);
int sem_wait_checked(sem_t *s);
int sem_post_checked(sem_t *s);
int enqueue_delivery(SharedState *shm, const DeliveryRequest *req);
int dequeue_delivery(SharedState *shm, DeliveryRequest *req_out);
int try_dequeue_delivery(SharedState *shm, DeliveryRequest *req_out);
int enqueue_reposition(SharedState *shm, const RepositionRequest *req);
int dequeue_reposition(SharedState *shm, RepositionRequest *req_out);
int try_dequeue_reposition(SharedState *shm, RepositionRequest *req_out);
int place_char_first_empty_nonfixed(Word *w, char ch);
int all_words_completed(const SharedState *shm);
void safe_kill(pid_t pid, int sig);
void sleep_micros(long micros);
long long monotonic_micros(void);

#endif
