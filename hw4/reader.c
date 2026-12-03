#include "reader.h"
#include "parser.h"
#include "shm.h"
#include "ipc_sync.h"
#include "utils.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <pthread.h>

/* ── Internal buffer operations (default mutex/condvar, NOT process-shared) ── */

static void ibuf_init(internal_buffer_t *buf, int capacity) {
    /* Initialize the reader-private bounded circular buffer. */
    buf->entries = safe_malloc((size_t)capacity * sizeof(log_entry_t));
    buf->capacity = capacity;
    buf->head = 0;
    buf->tail = 0;
    buf->count = 0;
    buf->finished = 0;
    init_default_mutex(&buf->mutex);
    init_default_cond(&buf->not_full);
    init_default_cond(&buf->not_empty);
}

static void ibuf_destroy(internal_buffer_t *buf) {
    destroy_mutex(&buf->mutex);
    destroy_cond(&buf->not_full);
    destroy_cond(&buf->not_empty);
    free(buf->entries);
}

static void ibuf_push(internal_buffer_t *buf, const log_entry_t *entry) {
    /* Push to internal buffer. Blocks if full. */
    pthread_mutex_lock(&buf->mutex);
    while (buf->count >= buf->capacity) {
        pthread_cond_wait(&buf->not_full, &buf->mutex);
    }
    buf->entries[buf->tail] = *entry;
    buf->tail = (buf->tail + 1) % buf->capacity;
    buf->count++;
    pthread_cond_signal(&buf->not_empty);
    pthread_mutex_unlock(&buf->mutex);
}

static int ibuf_pop(internal_buffer_t *buf, log_entry_t *entry) {
    /* Pop from internal buffer. Returns 0 on success, -1 if finished and empty. */
    pthread_mutex_lock(&buf->mutex);
    while (buf->count == 0) {
        if (buf->finished) {
            pthread_mutex_unlock(&buf->mutex);
            return -1;
        }
        pthread_cond_wait(&buf->not_empty, &buf->mutex);
    }
    *entry = buf->entries[buf->head];
    buf->head = (buf->head + 1) % buf->capacity;
    buf->count--;
    pthread_cond_signal(&buf->not_full);
    pthread_mutex_unlock(&buf->mutex);
    return 0;
}

static void ibuf_mark_finished(internal_buffer_t *buf) {
    /* Signal that no more entries will be pushed. */
    pthread_mutex_lock(&buf->mutex);
    buf->finished = 1;
    pthread_cond_broadcast(&buf->not_empty);
    pthread_mutex_unlock(&buf->mutex);
}

/* ── Reader thread: reads a byte range from the log file ───────────── */

static void *reader_thread_func(void *arg) {
    /* Each reader thread processes a byte range [start_offset, end_offset)
       of the log file, aligning to newline boundaries. Pushes parsed entries
       to the internal bounded buffer. Writes heartbeat every 50 lines. */
    reader_thread_arg_t *rta = (reader_thread_arg_t *)arg;

    FILE *fp = fopen(rta->filepath, "r");
    if (!fp) {
        LOG_ERR("Reader thread %d: cannot open %s", rta->thread_index, rta->filepath);
        return NULL;
    }

    /* Align start to newline boundary (except for thread 0) */
    long start = rta->start_offset;
    long end = rta->end_offset;

    if (start > 0) {
        fseek(fp, start - 1, SEEK_SET);
        int c = fgetc(fp);
        if (c != '\n' && c != EOF) {
            /* We're in the middle of a line; skip to next line */
            char skip_buf[MAX_LINE_LEN];
            if (fgets(skip_buf, sizeof(skip_buf), fp) == NULL) {
                fclose(fp);
                return NULL;
            }
            start = ftell(fp);
        }
        /* If previous char was '\n', start is already at a line boundary */
    }

    fseek(fp, start, SEEK_SET);

    pid_t tid = (pid_t)syscall(SYS_gettid);
    LOG_THREAD(tid, "Reader thread %d: range [%ld, %ld) bytes",
               rta->thread_index, start, end);

    char line[MAX_LINE_LEN];
    rta->lines_read = 0;
    rta->malformed = 0;
    int heartbeat_counter = 0;

    while (ftell(fp) < end && fgets(line, sizeof(line), fp)) {
        log_entry_t entry;
        if (parse_log_line(line, &entry) == 0) {
            ibuf_push(rta->buffer, &entry);
            rta->lines_read++;
        } else {
            /* Blank or malformed line — silently skip */
            size_t len = strlen(line);
            int is_blank = 1;
            for (size_t i = 0; i < len; i++) {
                if (line[i] != ' ' && line[i] != '\t' && line[i] != '\n' && line[i] != '\r') {
                    is_blank = 0;
                    break;
                }
            }
            if (!is_blank) rta->malformed++;
        }

        heartbeat_counter++;
        if (heartbeat_counter >= HEARTBEAT_INTERVAL) {
            /* Write heartbeat to pipe */
            char hb[128];
            int n = snprintf(hb, sizeof(hb), "[R%d] %d lines processed\n",
                             rta->reader_index, rta->lines_read);
            if (n > 0 && rta->pipe_fd >= 0) {
                (void)write(rta->pipe_fd, hb, (size_t)n);
            }
            heartbeat_counter = 0;
        }
    }

    /* Final heartbeat */
    if (rta->pipe_fd >= 0) {
        char hb[128];
        int n = snprintf(hb, sizeof(hb), "[R%d] %d lines processed\n",
                         rta->reader_index, rta->lines_read);
        if (n > 0) (void)write(rta->pipe_fd, hb, (size_t)n);
    }

    LOG_THREAD(tid, "Reader thread %d: finished, lines_read=%d, malformed=%d",
               rta->thread_index, rta->lines_read, rta->malformed);

    fclose(fp);
    return NULL;
}

/* ── Parser thread: consumes internal buffer, pushes to Region A ───── */

static void *parser_thread_func(void *arg) {
    /* Consumes entries from the internal buffer and pushes them to Region A.
       After all reader threads finish and buffer drains, sends EOF markers
       for each severity level to Region A. */
    parser_thread_arg_t *pta = (parser_thread_arg_t *)arg;
    memset(pta->counts, 0, sizeof(pta->counts));

    log_entry_t entry;
    while (ibuf_pop(pta->buffer, &entry) == 0) {
        region_a_push(pta->shm, &entry);
        pta->counts[entry.level]++;
    }

    /* Send one EOF marker per severity level to Region A */
    for (int i = 0; i < NUM_LEVELS; i++) {
        log_entry_t eof_entry;
        memset(&eof_entry, 0, sizeof(eof_entry));
        eof_entry.is_eof = 1;
        eof_entry.level = (log_level_t)i;
        region_a_push(pta->shm, &eof_entry);
    }

    LOG_PROCESS("Parser thread: dispatched E:%d W:%d I:%d D:%d -> Region A",
                pta->counts[LEVEL_ERROR], pta->counts[LEVEL_WARN],
                pta->counts[LEVEL_INFO], pta->counts[LEVEL_DEBUG]);

    return NULL;
}

/* ── Main entry point for a Reader child process ───────────────────── */

void reader_process_main(const config_t *cfg, shared_memory_t *shm,
                         int reader_index, int pipe_fd) {
    /* Reader process: spawns T reader threads to divide the file into byte ranges,
       a parser thread to consume the internal buffer, then exits. */
    int T = cfg->reader_threads;
    const char *filepath = cfg->log_files[reader_index];

    LOG_PROCESS("Reader %d started. File: %s, Threads: %d", reader_index, filepath, T);

    /* Get file size */
    struct stat st;
    if (stat(filepath, &st) != 0) {
        LOG_ERR("Reader %d: cannot stat %s", reader_index, filepath);
        _exit(1);
    }
    long file_size = st.st_size;

    /* Initialize internal bounded buffer */
    int buf_capacity = cfg->capacity_a; /* use Region A capacity as internal buffer size */
    if (buf_capacity < 4) buf_capacity = 4;
    internal_buffer_t ibuf;
    ibuf_init(&ibuf, buf_capacity);

    /* Create parser thread */
    pthread_t parser_tid;
    parser_thread_arg_t parser_arg;
    parser_arg.buffer = &ibuf;
    parser_arg.shm = shm;
    parser_arg.cfg = (config_t *)cfg;
    parser_arg.reader_index = reader_index;
    pthread_create(&parser_tid, NULL, parser_thread_func, &parser_arg);

    /* Create T reader threads with byte ranges */
    pthread_t *threads = safe_malloc((size_t)T * sizeof(pthread_t));
    reader_thread_arg_t *thread_args = safe_malloc((size_t)T * sizeof(reader_thread_arg_t));

    long chunk_size = file_size / T;
    for (int i = 0; i < T; i++) {
        thread_args[i].thread_index = i;
        thread_args[i].reader_index = reader_index;
        strncpy(thread_args[i].filepath, filepath, MAX_PATH_LEN - 1);
        thread_args[i].start_offset = i * chunk_size;
        thread_args[i].end_offset = (i == T - 1) ? file_size : (i + 1) * chunk_size;
        thread_args[i].pipe_fd = pipe_fd;
        thread_args[i].buffer = &ibuf;
        thread_args[i].lines_read = 0;
        thread_args[i].malformed = 0;
        pthread_create(&threads[i], NULL, reader_thread_func, &thread_args[i]);
    }

    /* Wait for all reader threads to finish */
    for (int i = 0; i < T; i++) {
        pthread_join(threads[i], NULL);
    }

    /* Signal internal buffer that no more entries are coming */
    ibuf_mark_finished(&ibuf);

    /* Wait for parser thread */
    pthread_join(parser_tid, NULL);

    /* Cleanup */
    if (pipe_fd >= 0) close(pipe_fd);
    ibuf_destroy(&ibuf);
    free(threads);
    free(thread_args);

    LOG_PROCESS("Reader %d exiting.", reader_index);
    _exit(0);
}
