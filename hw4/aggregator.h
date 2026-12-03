#ifndef AGGREGATOR_H
#define AGGREGATOR_H

#include "types.h"

/* Entry point for the Aggregator child process. Called after fork().
   Waits for all 4 Analyzer results, processes Region D, writes output files. */
void aggregator_process_main(const config_t *cfg, shared_memory_t *shm);

#endif /* AGGREGATOR_H */
