#ifndef SEARCH_H
#define SEARCH_H

#include <sys/types.h>
#include <signal.h> // especially for sig_atomic_t type.

// get the global var.
extern volatile sig_atomic_t running;

// define a struct to keep them in an order. 
typedef struct {
    /*
    This struct is needed to keep all the data we get from the command line in an organized way.
    It will be used to pass the search criteria to the search functions.
    */
    
    char *target_dir;   // -w (mandatory) 
                        // can be any name so *

    char *filename_reg; // -f
                        // can be any name so * again

    long size_bytes;    // -b
                        // fixed size, so long, 8 bytes

    char file_type;     // -t
                        // 'f', 'd', 'l', 'c', 'b', 'p', 's'
                        // 1 byte, char

    char *permissions;  // -p (9 characters)
                        // for flexible strign operations

    int num_links;      // -l
                        // fixed size, so int, 4 bytes
} SearchCriteria;

// this is the main function that will be called from main.c,
// and it will call the recursive function in search.c,
// and it will print "No file found" if no file is found after the search is done.

// mainly it does the lots of things exept the regex mech.
void start_search(const SearchCriteria *criteria);

#endif