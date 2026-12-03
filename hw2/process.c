#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <signal.h>
#include <errno.h>
#include <limits.h>

#include "process.h"

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

typedef struct {
    char **items;
    size_t count;
    size_t capacity;
} StringList;

static char *duplicate_string(const char *src) {
    size_t len = strlen(src) + 1;
    char *dst = malloc(len);
    if (dst != NULL) {
        memcpy(dst, src, len);
    }
    return dst;
}

static void free_string_list(StringList *list) {
    if (list == NULL || list->items == NULL) {
        return;
    }

    for (size_t i = 0; i < list->count; ++i) {
        free(list->items[i]);
    }

    free(list->items);
    list->items = NULL;
    list->count = 0;
    list->capacity = 0;
}

static int push_string(StringList *list, const char *value, int unique) {
    if (unique) {
        for (size_t i = 0; i < list->count; ++i) {
            if (strcmp(list->items[i], value) == 0) {
                return 0;
            }
        }
    }

    if (list->count == list->capacity) {
        size_t new_capacity = (list->capacity == 0) ? 8 : (list->capacity * 2);
        char **tmp = realloc(list->items, new_capacity * sizeof(char *));
        if (tmp == NULL) {
            return -1;
        }
        list->items = tmp;
        list->capacity = new_capacity;
    }

    list->items[list->count] = duplicate_string(value);
    if (list->items[list->count] == NULL) {
        return -1;
    }

    list->count++;
    return 0;
}

static int cmp_string_ptrs(const void *a, const void *b) {
    const char *sa = *(const char * const *)a;
    const char *sb = *(const char * const *)b;
    return strcmp(sa, sb);
}

static int contains_string(const StringList *list, const char *value) {
    if (list == NULL || value == NULL) {
        return 0;
    }

    for (size_t i = 0; i < list->count; ++i) {
        if (strcmp(list->items[i], value) == 0) {
            return 1;
        }
    }

    return 0;
}

static void terminate_children(const pid_t *child_pids, int child_count) {
    if (child_pids == NULL || child_count <= 0) {
        return;
    }

    for (int i = 0; i < child_count; ++i) {
        if (child_pids[i] > 0) {
            if (kill(child_pids[i], SIGTERM) == -1 && errno != ESRCH) {
                fprintf(stderr, "Warning: failed to terminate child PID %d: %s\n",
                        (int)child_pids[i], strerror(errno));
            }
        }
    }
}

static const char *path_basename_ptr(const char *path) {
    const char *slash = strrchr(path, '/');
    return (slash == NULL) ? path : (slash + 1);
}

static int print_matched_tree_recursive(const char *current_dir,
                                        const char *root_dir,
                                        const StringList *matched_dirs,
                                        const StringList *matched_files,
                                        int depth)
{
    DIR *dir = opendir(current_dir);
    if (dir == NULL) {
        fprintf(stderr, "Warning: cannot open directory '%s' while printing tree: %s\n",
                current_dir, strerror(errno));
        return -1;
    }

    StringList entries = {0};
    struct dirent *entry;

    while ((entry = readdir(dir)) != NULL) {
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) {
            continue;
        }

        if (push_string(&entries, entry->d_name, 0) != 0) {
            fprintf(stderr, "Warning: memory allocation failed while printing tree.\n");
            free_string_list(&entries);
            closedir(dir);
            return -1;
        }
    }

    if (closedir(dir) == -1) {
        fprintf(stderr, "Warning: failed to close directory '%s': %s\n", current_dir, strerror(errno));
    }

    qsort(entries.items, entries.count, sizeof(char *), cmp_string_ptrs);

    for (size_t i = 0; i < entries.count; ++i) {
        char full_path[PATH_MAX];
        int written = snprintf(full_path, sizeof(full_path), "%s/%s", current_dir, entries.items[i]);
        if (written < 0 || (size_t)written >= sizeof(full_path)) {
            fprintf(stderr, "Warning: path too long while printing tree, skipping '%s/%s'\n",
                    current_dir, entries.items[i]);
            continue;
        }

        struct stat st;
        if (lstat(full_path, &st) == -1) {
            fprintf(stderr, "Warning: stat failed for '%s' while printing tree: %s\n",
                    full_path, strerror(errno));
            continue;
        }

        if (S_ISDIR(st.st_mode)) {
            if (contains_string(matched_dirs, full_path)) {
                const char *name = path_basename_ptr(full_path);
                printf("%*s|- %s/\n", depth * 2, "", name);
                print_matched_tree_recursive(full_path, root_dir, matched_dirs, matched_files, depth + 1);
            }
        } else {
            if (contains_string(matched_files, full_path)) {
                const char *name = path_basename_ptr(full_path);
                printf("%*s|- %s\n", depth * 2, "", name);
            }
        }
    }

    free_string_list(&entries);
    (void)root_dir;
    return 0;
}

int manage_processes(SearchCriteria *criteria) {
    if (criteria == NULL || criteria->root_dir == NULL) {
        fprintf(stderr, "Error: invalid search criteria.\n");
        return -1;
    }

    if (criteria->num_workers <= 0) {
        fprintf(stderr, "Error: invalid worker count (%d).\n", criteria->num_workers);
        return -1;
    }

    StringList subdirs = {0};
    DIR *dir = opendir(criteria->root_dir);
    if (dir == NULL) {
        fprintf(stderr, "Error: cannot open root directory '%s': %s\n", criteria->root_dir, strerror(errno));
        return -1;
    }

    struct dirent *entry;
    struct stat st;
    char full_path[PATH_MAX];

    while ((entry = readdir(dir)) != NULL) {
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) {
            continue;
        }

        int written = snprintf(full_path, sizeof(full_path), "%s/%s", criteria->root_dir, entry->d_name);
        if (written < 0 || (size_t)written >= sizeof(full_path)) {
            fprintf(stderr, "Warning: path too long, skipping '%s/%s'\n", criteria->root_dir, entry->d_name);
            continue;
        }

        if (stat(full_path, &st) == -1) {
            fprintf(stderr, "Warning: stat failed for '%s': %s\n", full_path, strerror(errno));
            continue;
        }

        if (S_ISDIR(st.st_mode)) {
            if (push_string(&subdirs, full_path, 0) != 0) {
                fprintf(stderr, "Error: memory allocation failed while reading subdirectories.\n");
                closedir(dir);
                free_string_list(&subdirs);
                return -1;
            }
        }
    }

    if (closedir(dir) == -1) {
        fprintf(stderr, "Warning: failed to close directory '%s': %s\n", criteria->root_dir, strerror(errno));
    }

    if (subdirs.count == 0) {
        printf("Notice: Root directory has no immediate subdirectories.\n");
        free_string_list(&subdirs);
        return 0;
    }

    int active_workers = criteria->num_workers;
    if ((size_t)active_workers > subdirs.count) {
        printf("Notice: Worker count (%d) is greater than subdirectory count (%zu). Using %zu worker(s).\n",
               criteria->num_workers, subdirs.count, subdirs.count);
        active_workers = (int)subdirs.count;
    }

    pid_t *child_pids = calloc((size_t)active_workers, sizeof(pid_t));
    if (child_pids == NULL) {
        fprintf(stderr, "Error: memory allocation failed for PID list.\n");
        free_string_list(&subdirs);
        return -1;
    }

    char tmp_log_path[PATH_MAX];
    snprintf(tmp_log_path, sizeof(tmp_log_path), "/tmp/procSearch_tmp_log_%d.txt", (int)getpid());

    FILE *tmp_init = fopen(tmp_log_path, "w");
    if (tmp_init == NULL) {
        fprintf(stderr, "Error: cannot create temp log '%s': %s\n", tmp_log_path, strerror(errno));
        free(child_pids);
        free_string_list(&subdirs);
        return -1;
    }
    fclose(tmp_init);

    for (int worker_idx = 0; worker_idx < active_workers; ++worker_idx) {
        pid_t pid = fork();

        if (pid < 0) {
            fprintf(stderr, "Error: fork failed for worker %d: %s\n", worker_idx, strerror(errno));
            terminate_children(child_pids, worker_idx);

            for (int k = 0; k < worker_idx; ++k) {
                if (child_pids[k] > 0) {
                    while (waitpid(child_pids[k], NULL, 0) == -1 && errno == EINTR) {
                        /* Retry interrupted waits. */
                    }
                }
            }

            unlink(tmp_log_path);
            free(child_pids);
            free_string_list(&subdirs);
            return -1;
        }

        if (pid == 0) {
            int match_count = 0;
            FILE *tmp_output = fopen(tmp_log_path, "a");
            if (tmp_output == NULL) {
                fprintf(stderr, "Error: worker %d failed to open temp log '%s': %s\n",
                        (int)getpid(), tmp_log_path, strerror(errno));
                free(child_pids);
                free_string_list(&subdirs);
                _exit(1);
            }

            setvbuf(tmp_output, NULL, _IOLBF, 0);

            for (size_t j = (size_t)worker_idx; j < subdirs.count; j += (size_t)active_workers) {
                match_count += search_recursive(subdirs.items[j], criteria, tmp_output);
            }

            fclose(tmp_output);

            free(child_pids);
            free_string_list(&subdirs);
            _exit(match_count % 256);
        }

        child_pids[worker_idx] = pid;
    }

    int remaining = active_workers;
    int termination_sent = 0;

    while (remaining > 0) {
        if ((sigterm_received || !running) && !termination_sent) {
            terminate_children(child_pids, active_workers);
            termination_sent = 1;
        }

        int status = 0;
        pid_t waited = waitpid(-1, &status, 0);
        if (waited == -1) {
            if (errno == EINTR) {
                continue;
            }

            fprintf(stderr, "Warning: waitpid failed while collecting workers: %s\n", strerror(errno));
            break;
        }

        for (int i = 0; i < active_workers; ++i) {
            if (child_pids[i] == waited) {
                child_pids[i] = 0;
                break;
            }
        }

        remaining--;

        if (WIFEXITED(status)) {
            (void)WEXITSTATUS(status);
        }
    }

    for (int i = 0; i < active_workers; ++i) {
        if (child_pids[i] > 0) {
            while (waitpid(child_pids[i], NULL, 0) == -1 && errno == EINTR) {
                /* Retry interrupted waits. */
            }
            child_pids[i] = 0;
        }
    }

    StringList matched_files = {0};
    StringList matched_dirs = {0};

    FILE *fp = fopen(tmp_log_path, "r");
    if (fp != NULL) {
        char line[PATH_MAX];
        while (fgets(line, sizeof(line), fp) != NULL) {
            size_t len = strlen(line);
            while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) {
                line[len - 1] = '\0';
                len--;
            }

            if (line[0] == '\0') {
                continue;
            }

            if (push_string(&matched_files, line, 1) != 0) {
                fclose(fp);
                unlink(tmp_log_path);
                fprintf(stderr, "Error: memory allocation failed while collecting worker output.\n");
                free(child_pids);
                free_string_list(&subdirs);
                free_string_list(&matched_files);
                free_string_list(&matched_dirs);
                return -1;
            }

            char work[PATH_MAX];
            if (strlen(line) < sizeof(work)) {
                strcpy(work, line);

                char *last_slash = strrchr(work, '/');
                if (last_slash != NULL) {
                    size_t root_len = strlen(criteria->root_dir);
                    *last_slash = '\0';

                    while (strlen(work) >= root_len && strncmp(work, criteria->root_dir, root_len) == 0) {
                        if (push_string(&matched_dirs, work, 1) != 0) {
                            fclose(fp);
                            unlink(tmp_log_path);
                            fprintf(stderr, "Error: memory allocation failed while collecting parent directories.\n");
                            free(child_pids);
                            free_string_list(&subdirs);
                            free_string_list(&matched_files);
                            free_string_list(&matched_dirs);
                            return -1;
                        }

                        char *prev = strrchr(work, '/');
                        if (prev == NULL || (size_t)(prev - work) < root_len) {
                            break;
                        }
                        *prev = '\0';
                    }
                }
            }
        }

        fclose(fp);
    }

    unlink(tmp_log_path);

    printf("%s/\n", criteria->root_dir);
    print_matched_tree_recursive(criteria->root_dir,
                                 criteria->root_dir,
                                 &matched_dirs,
                                 &matched_files,
                                 1);

    printf("\n===== Summary =====\n");
    printf("Workers: %d\n", active_workers);
    printf("Matched directories: %zu\n", matched_dirs.count);
    printf("Matched files: %zu\n", matched_files.count);

    int total_matches = (int)matched_files.count;

    free(child_pids);
    free_string_list(&subdirs);
    free_string_list(&matched_files);
    free_string_list(&matched_dirs);

    return total_matches;
}
