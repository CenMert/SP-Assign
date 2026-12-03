/*

• -f : filename (case insensitive), supporting the following regular expression: +
• -b : file size (in bytes)
• -t : file type (d: directory, s: socket, b: block device, c: character device f: regular file, p:
pipe, l: symbolic link)
• -p : permissions, as 9 characters (e.g. ‘rwxr-xr--’)
• -l: number of links

*/

// this is needed to say that we want to use the POSIX.1-2008 standard (for sigaction and sig_atomic_t)
// We need to define this before including any headers to ensure we get the correct definitions.
// The libraries will understand that we want to use the features from this standard, which includes the signal handling functions we need.

// and also it prevents the warnings that comes from "sa.sa_flags = 0;" line in main(), for example.
#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include "search.h"
#include <signal.h>

// define a global variable so we can controll the signal via this var over the program
// 1 = running, 0 = interrupted (CTRL+C)
volatile sig_atomic_t running = 1;

// cathc the signal 
void sigint_handler(int sig) {
    running = 0;
}

// print this if error or unvalid req occurs.
void print_usage() {
    fprintf(stderr, "Usage: ./myFind -w <path> [-f <filename+>] [-b <size>] [-t <type>] [-p <perms>] [-l <links>]\n");
}

int main(int argc, char *argv[]) {
    SearchCriteria criteria = {NULL, NULL, -1, 0, NULL, -1};
    int opt;


    struct sigaction sa;
    sa.sa_handler = sigint_handler;
    sa.sa_flags = 0;
    sigemptyset(&sa.sa_mask);
    if (sigaction(SIGINT, &sa, NULL) == -1) {
        perror("Error setting up signal handler");
        return EXIT_FAILURE;
    }

    while ((opt = getopt(argc, argv, "w:f:b:t:p:l:")) != -1) {
        switch (opt) {
            case 'w': criteria.target_dir = optarg; break;
            case 'f': criteria.filename_reg = optarg; break;
            case 'b': criteria.size_bytes = atol(optarg); break;
            case 't': criteria.file_type = optarg[0]; break;
            case 'p': criteria.permissions = optarg; break;
            case 'l': criteria.num_links = atoi(optarg); break;
            default: print_usage(); return EXIT_FAILURE;
        }
    }

    if (criteria.target_dir == NULL) {
        fprintf(stderr, "Error: -w parameter is mandatory.\n");
        print_usage();
        return EXIT_FAILURE;
    }

    start_search(&criteria);

    if (!running) {
        fprintf(stderr, "\nSearch interrupted by user (CTRL-C). All resources freed successfully.\n");
    }
    return 0;
}