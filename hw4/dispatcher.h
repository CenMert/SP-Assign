#ifndef DISPATCHER_H
#define DISPATCHER_H

#include "types.h"

/* Entry point for the Dispatcher child process. Called after fork().
   Routes entries from Region A to Region B (by level) and Region D (priority). */
void dispatcher_process_main(const config_t *cfg, shared_memory_t *shm);

#endif /* DISPATCHER_H */
