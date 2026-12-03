#ifndef WATCHDOG_H
#define WATCHDOG_H

#include "types.h"

/* Thread function for the Watchdog. Runs inside the parent process.
   Uses select() on pipe read-ends, prints progress to stderr every 3 seconds. */
void *watchdog_thread_func(void *arg);

#endif /* WATCHDOG_H */
