#ifndef SHM_TYPES_H
#define SHM_TYPES_H

#include <semaphore.h>
#include <sys/types.h>

#define MAX_WORDS 4096
#define MAX_WORD_LEN 64
#define MAX_QUEUE 8192
#define MAX_CHILDREN 8192

typedef enum {
    DIR_UP = 1,
    DIR_DOWN = -1
} Direction;

typedef struct {
    int id;
    char text[MAX_WORD_LEN + 1];
    int sorting_floor;
    int len;

    int arrival_floor;

    char sorting_area[MAX_WORD_LEN];
    int occupied[MAX_WORD_LEN];
    int fixed[MAX_WORD_LEN];

    int char_claimed[MAX_WORD_LEN];
    int char_delivered[MAX_WORD_LEN];

    int claimed;
    int admitted;
    int completed;

    sem_t lock;
} Word;

typedef struct {
    int active_words;
    int letter_carriers_on_floor;
    sem_t lock;
} FloorState;

typedef struct {
    int retries;
    int chars_transported;
    int delivery_ops;
    int reposition_ops;
    sem_t lock;
} GlobalStats;

typedef struct {
    int words_admitted;
    int chars_delivered;
    int sort_steps;
} ProcStats;

typedef struct {
    int current_floor;
    int busy;
    int alive;
    sem_t delivery_done;
    sem_t reposition_done;
} LetterCarrierState;

typedef struct {
    int carrier_idx;
    int from_floor;
    int to_floor;
    int word_idx;
    int char_idx;
    char ch;
} DeliveryRequest;

typedef struct {
    int carrier_idx;
    int from_floor;
    int to_floor;
} RepositionRequest;

typedef struct {
    DeliveryRequest items[MAX_QUEUE];
    int head;
    int tail;
    int size;
    sem_t lock;
    sem_t has_items;
} DeliveryQueue;

typedef struct {
    RepositionRequest items[MAX_QUEUE];
    int head;
    int tail;
    int size;
    sem_t lock;
    sem_t has_items;
} RepositionQueue;

typedef struct {
    int shutdown;
    sem_t log_lock;

    int num_floors;
    int num_words;
    int max_words_per_floor;

    int rr_next;
    sem_t rr_lock;

    int total_word_carriers;
    int total_letter_carriers;
    int total_sorters;
    int next_letter_carrier_idx;

    FloorState floors[128];
    Word words[MAX_WORDS];

    LetterCarrierState letter_states[MAX_CHILDREN];
    ProcStats word_carrier_stats[MAX_CHILDREN];
    ProcStats letter_carrier_stats[MAX_CHILDREN];
    ProcStats sorter_stats[MAX_CHILDREN];

    DeliveryQueue delivery_q;
    RepositionQueue reposition_q;

    int delivery_floor;
    Direction delivery_dir;

    int reposition_floor;
    Direction reposition_dir;

    GlobalStats stats;

    long long refill_guard_until_us[128];
} SharedState;

#endif
