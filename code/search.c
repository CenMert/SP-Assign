#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#include <errno.h>
#include "search.h"
#include "regexPlus.h"

volatile sig_atomic_t running = 1;
volatile sig_atomic_t sigterm_received = 0;

int search_recursive(const char *path, const SearchCriteria *criteria, FILE *worker_output)
{
    DIR *dir;
    struct dirent *entry;
    struct stat file_stat;
    char full_path[2048];
    int match_count = 0;

    if ((dir = opendir(path)) == NULL) {
        fprintf(stderr, "Error opening directory %s: %s\n", path, strerror(errno));
        return 0;
    }

    while ((entry = readdir(dir)) != NULL) {

        if (sigterm_received || !running) {
            break; 
        }

        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) {
            continue;
        }

        snprintf(full_path, sizeof(full_path), "%s/%s", path, entry->d_name);

        if (lstat(full_path, &file_stat) == -1) {
            fprintf(stderr, "Error getting stats for %s: %s\n", full_path, strerror(errno));
            continue;
        }

        int is_dir = S_ISDIR(file_stat.st_mode);
        int matches_criteria = 1;

        // -f (mandatory in HW2)
        if (criteria->pattern != NULL) {
            if (!match_regex(criteria->pattern, entry->d_name)) {
                matches_criteria = 0;
            }
        }

        // -s (minimum file size)
        if (criteria->min_size != -1 && file_stat.st_size < criteria->min_size) {
                matches_criteria = 0;
        }

        if (is_dir) {
            match_count += search_recursive(full_path, criteria, worker_output);
        } else {
            if (matches_criteria) {
                match_count++;
                printf("[Worker PID:%d] MATCH: %s (%ld bytes)\n",
                       (int)getpid(),
                       full_path,
                       (long)file_stat.st_size);

                if (worker_output != NULL) {
                    fprintf(worker_output, "%s\n", full_path);
                }
            }
        }
    }

    if (closedir(dir) == -1) {
        fprintf(stderr, "Error closing directory %s: %s\n", path, strerror(errno));
    }

    return match_count;
}

void start_search(const SearchCriteria *criteria) {
    int match_count = search_recursive(criteria->root_dir, criteria, NULL);

    if (match_count == 0) {
        printf("No file found\n");
    }
}