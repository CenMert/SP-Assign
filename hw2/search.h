#ifndef SEARCH_H
#define SEARCH_H

#include <stdio.h>
#include <sys/types.h>
#include <signal.h> // especially for sig_atomic_t type.

// get the global var.
extern volatile sig_atomic_t running;
extern volatile sig_atomic_t sigterm_received;

// define a struct to keep them in an order. 
typedef struct {
    /*
    This struct is needed to keep all the data we get from the command line in an organized way.
    It will be used to pass the search criteria to the search functions.
    */
    
    char *root_dir;     // -d (mandatory)

    int num_workers;    // -n (mandatory, between 2 and 8)

    char *pattern;      // -f (mandatory, for regexPlus)

    long min_size;      // -s (optional, can be -1 by default)
} SearchCriteria;

// this is the main function that will be called from main.c,
// and it will call the recursive function in search.c,
// and it will print "No file found" if no file is found after the search is done.

// mainly it does the lots of things except the regex mech.
void start_search(const SearchCriteria *criteria);

// Recursively searches from path and writes matched file paths to worker_output.
// Returns matched file count.
int search_recursive(const char *path, const SearchCriteria *criteria, FILE *worker_output);

#endif