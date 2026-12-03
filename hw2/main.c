#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <signal.h>
#include <errno.h>

#include "process.h"
#include "search.h"

static void print_usage(const char *program_name)
{
    fprintf(stderr,
            "Usage: %s -d <root_dir> -n <2-8> -f <pattern> [-s <min_size>]\n"
            "  -d : root directory (mandatory)\n"
            "  -n : worker count, integer in [2, 8] (mandatory)\n"
            "  -f : regex+ pattern for file names (mandatory)\n"
            "  -s : minimum file size in bytes (optional, default: no limit)\n",
            program_name);
}

static int parse_long_value(const char *text, long *out)
{
    char *endptr = NULL;
    errno = 0;
    long value = strtol(text, &endptr, 10);

    if (errno != 0 || endptr == text || *endptr != '\0') {
        return -1;
    }

    *out = value;
    return 0;
}

static void signal_handler(int sig)
{
    (void)sig;
    // Keep handler async-signal-safe: only touch sig_atomic_t flags here.
    running = 0;
    sigterm_received = 1;
}

int main(int argc, char *argv[])
{
    SearchCriteria criteria;
    criteria.root_dir = NULL;
    criteria.num_workers = 0;
    criteria.pattern = NULL;
    criteria.min_size = -1;

    int opt;
    while ((opt = getopt(argc, argv, "d:n:f:s:")) != -1) {
        switch (opt) {
            case 'd':
                criteria.root_dir = optarg;
                break;

            case 'n': {
                long workers = 0;
                if (parse_long_value(optarg, &workers) != 0 || workers < 2 || workers > 8) {
                    fprintf(stderr, "Error: -n must be an integer between 2 and 8.\n");
                    print_usage(argv[0]);
                    return 1;
                }
                criteria.num_workers = (int)workers;
                break;
            }

            case 'f':
                criteria.pattern = optarg;
                break;

            case 's': {
                long min_size = 0;
                if (parse_long_value(optarg, &min_size) != 0 || min_size < 0) {
                    fprintf(stderr, "Error: -s must be a non-negative integer.\n");
                    print_usage(argv[0]);
                    return 1;
                }
                criteria.min_size = min_size;
                break;
            }

            default:
                print_usage(argv[0]);
                return 1;
        }
    }

    if (criteria.root_dir == NULL || criteria.pattern == NULL || criteria.num_workers == 0) {
        fprintf(stderr, "Error: missing mandatory argument(s).\n");
        print_usage(argv[0]);
        return 1;
    }

    struct sigaction sa;
    sa.sa_handler = signal_handler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;

    if (sigaction(SIGINT, &sa, NULL) == -1 || sigaction(SIGTERM, &sa, NULL) == -1) {
        fprintf(stderr, "Warning: failed to install signal handlers.\n");
    }

    int result = manage_processes(&criteria);
    if (result < 0) {
        return 1;
    }

    if (result == 0) {
        printf("No file found\n");
    }

    return 0;
}