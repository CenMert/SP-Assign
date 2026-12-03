#ifndef READER_H
#define READER_H

#include "types.h"

/* Entry point for a Reader child process. Called after fork().
   reader_index: which reader this is (0-based).
   pipe_fd: write-end of the heartbeat pipe to the Watchdog. */
void reader_process_main(const config_t *cfg, shared_memory_t *shm,
                         int reader_index, int pipe_fd);

#endif /* READER_H */
