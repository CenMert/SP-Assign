#ifndef ANALYZER_H
#define ANALYZER_H

#include "types.h"

/* Entry point for an Analyzer child process. Called after fork().
   level: which severity level this analyzer handles (one of the four). */
void analyzer_process_main(const config_t *cfg, shared_memory_t *shm,
                           log_level_t level);

#endif /* ANALYZER_H */
