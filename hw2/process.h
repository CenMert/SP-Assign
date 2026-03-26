#ifndef PROCESS_H
#define PROCESS_H

#include "search.h"

// Parent process splits the root directory and creates workers.
int manage_processes(SearchCriteria *criteria);

#endif
