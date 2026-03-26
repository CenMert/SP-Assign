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
    size_t len = strlen(src) + 1U;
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
    list->count = 0U;
    list->capacity = 0U;
}

static int append_string(StringList *list, const char *value) {
    if (list->count == list->capacity) {
        size_t new_capacity = (list->capacity == 0U) ? 8U : (list->capacity * 2U);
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

static int list_contains(const StringList *list, const char *value) {
    for (size_t i = 0; i < list->count; ++i) {
        if (strcmp(list->items[i], value) == 0) {
            return 1;
        }
    }
    return 0;
}

static int append_unique_string(StringList *list, const char *value) {
    if (list_contains(list, value)) {
        return 0;
    }
    return append_string(list, value);
}

static int cmp_string_ptrs(const void *a, const void *b) {
    const char *sa = *(const char * const *)a;
    const char *sb = *(const char * const *)b;
    return strcmp(sa, sb);
}

static void free_subdirs(char **subdirs, size_t count) {
    if (subdirs == NULL) {
        return;
    }

    for (size_t i = 0; i < count; ++i) {
        free(subdirs[i]);
    }

    free(subdirs);
}

static int append_subdir(char ***subdirs, size_t *count, size_t *capacity, const char *path) {
    if (*count == *capacity) {
        size_t new_capacity = (*capacity == 0U) ? 8U : (*capacity * 2U);
        char **tmp = realloc(*subdirs, new_capacity * sizeof(char *));
        if (tmp == NULL) {
            return -1;
        }

        *subdirs = tmp;
        *capacity = new_capacity;
    }

    (*subdirs)[*count] = duplicate_string(path);
    if ((*subdirs)[*count] == NULL) {
        return -1;
    }

    (*count)++;
    return 0;
}

static int read_immediate_subdirs(const char *root_dir, char ***subdirs_out, size_t *subdir_count_out) {
    DIR *dir = NULL;
    struct dirent *entry;
    struct stat st;
    char full_path[PATH_MAX];

    char **subdirs = NULL;
    size_t subdir_count = 0U;
    size_t capacity = 0U;

    dir = opendir(root_dir);
    if (dir == NULL) {
        fprintf(stderr, "Error: cannot open root directory '%s': %s\n", root_dir, strerror(errno));
        return -1;
    }

    while ((entry = readdir(dir)) != NULL) {
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) {
            continue;
        }

        int written = snprintf(full_path, sizeof(full_path), "%s/%s", root_dir, entry->d_name);
        if (written < 0 || (size_t)written >= sizeof(full_path)) {
            fprintf(stderr, "Warning: path too long, skipping '%s/%s'\n", root_dir, entry->d_name);
            continue;
        }

        if (stat(full_path, &st) == -1) {
            fprintf(stderr, "Warning: lstat failed for '%s': %s\n", full_path, strerror(errno));
            continue;
        }

        if (!S_ISDIR(st.st_mode)) {
            continue;
        }

        if (append_subdir(&subdirs, &subdir_count, &capacity, full_path) != 0) {
            fprintf(stderr, "Error: memory allocation failed while reading subdirectories.\n");
            closedir(dir);
            free_subdirs(subdirs, subdir_count);
            return -1;
        }
    }

    if (closedir(dir) == -1) {
        fprintf(stderr, "Warning: failed to close directory '%s': %s\n", root_dir, strerror(errno));
    }

    *subdirs_out = subdirs;
    *subdir_count_out = subdir_count;
    return 0;
}

static void make_worker_tmp_path(pid_t pid, char *out, size_t out_size) {
    snprintf(out, out_size, "/tmp/procSearch_worker_%d.txt", (int)pid);
}

static int path_depth_from_root(const char *root_dir, const char *full_path) {
    const char *rel = full_path;
    size_t root_len = strlen(root_dir);

    if (strncmp(full_path, root_dir, root_len) == 0) {
        rel = full_path + root_len;
        if (*rel == '/') {
            rel++;
        }
    }

    if (*rel == '\0') {
        return 0;
    }

    int depth = 1;
    for (const char *p = rel; *p != '\0'; ++p) {
        if (*p == '/') {
            depth++;
        }
    }

    return depth;
}

static const char *path_basename_ptr(const char *path) {
    const char *slash = strrchr(path, '/');
    return (slash == NULL) ? path : (slash + 1);
}

static int collect_parent_dirs(const char *root_dir, const char *file_path, StringList *dirs) {
    char work[PATH_MAX];
    size_t root_len = strlen(root_dir);

    if (strlen(file_path) >= sizeof(work)) {
        return 0;
    }

    strcpy(work, file_path);

    char *last_slash = strrchr(work, '/');
    if (last_slash == NULL) {
        return 0;
    }

    *last_slash = '\0';
    while (strlen(work) >= root_len && strncmp(work, root_dir, root_len) == 0) {
        if (append_unique_string(dirs, work) != 0) {
            return -1;
        }

        char *prev = strrchr(work, '/');
        if (prev == NULL) {
            break;
        }

        if ((size_t)(prev - work) < root_len) {
            break;
        }

        *prev = '\0';
    }

    return 0;
}

static int collect_worker_results(const pid_t *child_pids,
                                  int worker_count,
                                  const char *root_dir,
                                  StringList *matched_files,
                                  StringList *matched_dirs) {
    char tmp_path[PATH_MAX];

    for (int i = 0; i < worker_count; ++i) {
        make_worker_tmp_path(child_pids[i], tmp_path, sizeof(tmp_path));

        FILE *fp = fopen(tmp_path, "r");
        if (fp == NULL) {
            continue;
        }

        char line[PATH_MAX];
        while (fgets(line, sizeof(line), fp) != NULL) {
            size_t len = strlen(line);
            while (len > 0U && (line[len - 1] == '\n' || line[len - 1] == '\r')) {
                line[len - 1] = '\0';
                len--;
            }

            if (line[0] == '\0') {
                continue;
            }

            if (append_unique_string(matched_files, line) != 0) {
                fclose(fp);
                return -1;
            }

            if (collect_parent_dirs(root_dir, line, matched_dirs) != 0) {
                fclose(fp);
                return -1;
            }
        }

        fclose(fp);
        unlink(tmp_path);
    }

    return 0;
}

static void print_consolidated_tree_and_summary(const char *root_dir,
                                                const StringList *matched_dirs,
                                                const StringList *matched_files,
                                                int worker_count) {
    printf("\n===== Consolidated Tree =====\n");
    printf("%s/\n", root_dir);

    for (size_t i = 0; i < matched_dirs->count; ++i) {
        int depth = path_depth_from_root(root_dir, matched_dirs->items[i]);
        const char *name = path_basename_ptr(matched_dirs->items[i]);
        printf("%*s|- %s/\n", depth * 2, "", name);
    }

    for (size_t i = 0; i < matched_files->count; ++i) {
        int depth = path_depth_from_root(root_dir, matched_files->items[i]);
        const char *name = path_basename_ptr(matched_files->items[i]);
        printf("%*s|- %s\n", depth * 2, "", name);
    }

    printf("\n===== Summary =====\n");
    printf("Workers: %d\n", worker_count);
    printf("Matched directories: %zu\n", matched_dirs->count);
    printf("Matched files: %zu\n", matched_files->count);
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

    char **subdirs = NULL;
    size_t subdir_count = 0U;

    if (read_immediate_subdirs(criteria->root_dir, &subdirs, &subdir_count) != 0) {
        return -1;
    }

    if (subdir_count == 0U) {
        printf("Notice: Root directory has no immediate subdirectories.\n");
        free_subdirs(subdirs, subdir_count);
        return 0;
    }

    int active_workers = criteria->num_workers;
    if ((size_t)active_workers > subdir_count) {
        printf("Notice: Worker count (%d) is greater than subdirectory count (%zu). Using %zu worker(s).\n",
               criteria->num_workers, subdir_count, subdir_count);
        active_workers = (int)subdir_count;
    }

    pid_t *child_pids = calloc((size_t)active_workers, sizeof(pid_t));
    if (child_pids == NULL) {
        fprintf(stderr, "Error: memory allocation failed for PID list.\n");
        free_subdirs(subdirs, subdir_count);
        return -1;
    }

    for (int worker_idx = 0; worker_idx < active_workers; ++worker_idx) {
        pid_t pid = fork();

        if (pid < 0) {
            fprintf(stderr, "Error: fork failed for worker %d: %s\n", worker_idx, strerror(errno));
            for (int k = 0; k < worker_idx; ++k) {
                if (child_pids[k] > 0) {
                    kill(child_pids[k], SIGTERM);
                }
            }
            free(child_pids);
            free_subdirs(subdirs, subdir_count);
            return -1;
        }

        if (pid == 0) {
            int match_count = 0;
            char tmp_path[PATH_MAX];
            make_worker_tmp_path(getpid(), tmp_path, sizeof(tmp_path));

            FILE *tmp_output = fopen(tmp_path, "w");
            if (tmp_output == NULL) {
                fprintf(stderr, "Error: worker %d failed to open temp file '%s': %s\n",
                        (int)getpid(), tmp_path, strerror(errno));
                free(child_pids);
                free_subdirs(subdirs, subdir_count);
                _exit(1);
            }

            for (size_t j = (size_t)worker_idx; j < subdir_count; j += (size_t)active_workers) {
                match_count += search_recursive(subdirs[j], criteria, tmp_output);
            }

            fclose(tmp_output);

            free(child_pids);
            free_subdirs(subdirs, subdir_count);
            _exit(match_count % 256);
        }

        child_pids[worker_idx] = pid;
    }

    for (int i = 0; i < active_workers; ++i) {
        int status = 0;
        pid_t waited = waitpid(child_pids[i], &status, 0);
        if (waited == -1) {
            fprintf(stderr, "Warning: waitpid failed for PID %d: %s\n", child_pids[i], strerror(errno));
            continue;
        }

        if (WIFEXITED(status)) {
            (void)WEXITSTATUS(status);
        }
    }

    StringList matched_files = {0};
    StringList matched_dirs = {0};

    if (collect_worker_results(child_pids, active_workers, criteria->root_dir, &matched_files, &matched_dirs) != 0) {
        fprintf(stderr, "Error: failed while consolidating worker outputs.\n");
        free(child_pids);
        free_subdirs(subdirs, subdir_count);
        free_string_list(&matched_files);
        free_string_list(&matched_dirs);
        return -1;
    }

    qsort(matched_dirs.items, matched_dirs.count, sizeof(char *), cmp_string_ptrs);
    qsort(matched_files.items, matched_files.count, sizeof(char *), cmp_string_ptrs);

    print_consolidated_tree_and_summary(criteria->root_dir, &matched_dirs, &matched_files, active_workers);

    free(child_pids);
    free_subdirs(subdirs, subdir_count);
    free_string_list(&matched_files);
    free_string_list(&matched_dirs);

    return (int)matched_files.count;
}
