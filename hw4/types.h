#ifndef TYPES_H
#define TYPES_H

#include <pthread.h>
#include <semaphore.h>
#include <signal.h>
#include <stdint.h>
#include <sys/types.h>

/* ── System-wide constants ─────────────────────────────────────────── */
#define MAX_KEYWORDS 8
#define MAX_WORKERS 64
#define MAX_SOURCE_LEN 64
#define MAX_MSG_LEN 4096
#define MAX_TIMESTAMP_LEN 20
#define MAX_FILES 32
#define MAX_PATH_LEN 512
#define MAX_LINE_LEN (MAX_MSG_LEN + MAX_SOURCE_LEN + MAX_TIMESTAMP_LEN + 32)
#define NUM_LEVELS 4
#define MAX_SOURCES_TRACK 256 /* max distinct sources tracked per analyzer */
#define TOP_SOURCES 3
#define HEARTBEAT_INTERVAL 50 /* lines between heartbeat writes */
#define BINARY_MAGIC 0xC5E3440BU
#define BINARY_VERSION 1
#define MAX_PRIORITY_SOURCES 64

/* ── Level weights ─────────────────────────────────────────────────── */
#define WEIGHT_ERROR 4
#define WEIGHT_WARN 3
#define WEIGHT_INFO 2
#define WEIGHT_DEBUG 1

/* ── Log severity levels ───────────────────────────────────────────── */
typedef enum {
  LEVEL_ERROR = 0,
  LEVEL_WARN = 1,
  LEVEL_INFO = 2,
  LEVEL_DEBUG = 3
} log_level_t;

/* ── Single log entry (used in all circular buffers) ───────────────── */
typedef struct {
  int is_eof; /* 1 = EOF sentinel, 0 = normal */
  log_level_t level;
  int level_weight;
  char timestamp[MAX_TIMESTAMP_LEN];
  char source[MAX_SOURCE_LEN];
  char message[MAX_MSG_LEN];
} log_entry_t;

/* ── Region A: Dispatcher Input Queue ──────────────────────────────── */
typedef struct {
  pthread_mutex_t mutex;
  pthread_cond_t not_full;
  pthread_cond_t not_empty;
  int capacity;
  int head;
  int tail;
  int count;
  int total_readers;
  int eof_count_per_level[NUM_LEVELS];
  /* entries array follows immediately after this struct in shared memory */
} region_a_t;

/* ── Region B: Per-Level Analysis Buffer (one per level) ───────────── */
typedef struct {
  pthread_mutex_t mutex;
  pthread_cond_t not_full;
  pthread_cond_t not_empty;
  int capacity;
  int head;
  int tail;
  int count;
  int eof_posted; /* set to 1 by Dispatcher when EOF forwarded */
  /* entries array follows immediately after this struct in shared memory */
} level_buffer_t;

/* ── Region C: Level Result (one per level) ────────────────────────── */
typedef struct {
  char level_name[8];
  long total_entries;
  double total_weighted_score;
  double per_keyword_score[MAX_KEYWORDS];
  double per_thread_score[MAX_WORKERS];
  char top_source[TOP_SOURCES][MAX_SOURCE_LEN];
  long top_source_hits[TOP_SOURCES];
  int ready;               /* set to 1 when Analyzer finishes */
  int num_workers_flushed; /* count of workers whose TLS destructor ran */
} level_result_t;

typedef struct {
  pthread_mutex_t mutex;       /* protects all level_result_t writes */
  pthread_cond_t all_ready;    /* Aggregator waits on this */
  sem_t level_sem[NUM_LEVELS]; /* one per level, Analyzer posts */
  level_result_t results[NUM_LEVELS];
} region_c_t;

/* ── Region D: High-Priority Buffer ────────────────────────────────── */
typedef struct {
  pthread_mutex_t mutex;
  pthread_cond_t not_full;
  pthread_cond_t not_empty;
  int capacity;
  int head;
  int tail;
  int count;
  int dispatcher_done; /* set to 1 when Dispatcher finishes */
  /* entries array follows immediately after this struct in shared memory */
} region_d_t;

/* ── Master shared memory layout ───────────────────────────────────── */
typedef struct {
  void *raw_ptr; /* base of mmap'd region for munmap */
  size_t total_size;

  region_a_t *region_a;
  log_entry_t *region_a_entries;

  level_buffer_t *region_b[NUM_LEVELS];
  log_entry_t *region_b_entries[NUM_LEVELS];

  region_c_t *region_c;

  region_d_t *region_d;
  log_entry_t *region_d_entries;
} shared_memory_t;

/* ── Runtime configuration ─────────────────────────────────────────── */
typedef struct {
  /* Files */
  char config_file[MAX_PATH_LEN];
  char filter_file[MAX_PATH_LEN];
  char output_file[MAX_PATH_LEN];
  char binary_file[MAX_PATH_LEN];
  char log_files[MAX_FILES][MAX_PATH_LEN];
  int num_files;

  /* Keywords */
  char keywords[MAX_KEYWORDS][MAX_SOURCE_LEN];
  int num_keywords;

  /* Priority sources */
  char priority_sources[MAX_PRIORITY_SOURCES][MAX_SOURCE_LEN];
  int num_priority_sources;

  /* Thread counts */
  int reader_threads; /* -t */
  int worker_threads; /* -w */

  /* Buffer capacities */
  int capacity_a; /* -a */
  int capacity_b; /* -b (per level) */
  int capacity_d; /* -d */

  /* Timeout */
  int timeout_sec; /* -T, default 10 */
} config_t;

/* ── Reader internal bounded buffer (NOT shared, default attrs) ────── */
typedef struct {
  log_entry_t *entries;
  int capacity;
  int head;
  int tail;
  int count;
  int finished; /* set when all reader threads are done */
  pthread_mutex_t mutex;
  pthread_cond_t not_full;
  pthread_cond_t not_empty;
} internal_buffer_t;

/* ── Binary output file header ─────────────────────────────────────── */
typedef struct {
  uint32_t magic;
  uint32_t version;
  uint32_t num_levels;
  uint32_t num_keywords;
  double total_weighted;
  double high_priority_weighted;
} binary_header_t;

/* ── Thread argument structs ───────────────────────────────────────── */
typedef struct {
  int thread_index;
  int reader_index;
  char filepath[MAX_PATH_LEN];
  long start_offset;
  long end_offset;
  int pipe_fd;
  internal_buffer_t *buffer;
  int lines_read;
  int malformed;
} reader_thread_arg_t;

typedef struct {
  internal_buffer_t *buffer;
  shared_memory_t *shm;
  config_t *cfg;
  int reader_index;
  int counts[NUM_LEVELS]; /* per-level dispatch counts */
} parser_thread_arg_t;

typedef struct {
  int thread_index;
  int worker_index;
  log_level_t level;
  shared_memory_t *shm;
  config_t *cfg;
  pthread_barrier_t *barrier;
  pthread_key_t tls_key;
  pid_t tid; /* filled by worker: syscall(SYS_gettid) */
  long entries_processed;
  double weighted_score;
  /* per-source tracking */
  char source_names[MAX_SOURCES_TRACK][MAX_SOURCE_LEN];
  long source_hits[MAX_SOURCES_TRACK];
  int num_sources;
} worker_thread_arg_t;

typedef struct {
  int num_readers;
  int *pipe_fds;                   /* array of read-end FDs */
  char (*log_names)[MAX_PATH_LEN]; /* pointer to log file names */
  volatile sig_atomic_t *shutdown_flag;
  pid_t *child_pids;
  int num_children;
} watchdog_arg_t;

/* ── Analyzer shared context (passed to workers via their arg) ─────── */
typedef struct {
  log_level_t level;
  shared_memory_t *shm;
  config_t *cfg;
  pthread_barrier_t barrier;
  pthread_key_t tls_key;
  worker_thread_arg_t *worker_args;
  int num_workers;
  /* shared among workers for min-TID election after barrier */
  pthread_mutex_t election_mutex;
  pid_t min_tid;
  int barrier_arrived; /* how many workers passed barrier */
} analyzer_context_t;

#endif /* TYPES_H */
