#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#include <errno.h>
#include "search.h"
#include "utils.h"

// you can increase this value, but for normal usage 1024 is enough.
#define MAX_DEPTH 1024

void print_indent(int depth) {
    if (depth == 0) return;
    printf("|");
    for (int i = 0; i < depth; i++) {
        printf("--");
    }
}

void search_recursive(  const char *path,
                        const SearchCriteria *criteria,
                        int depth, 
                        int *found_any, 
                        char path_stack[][256], 
                        int path_printed[]) 
{
    DIR *dir;
    struct dirent *entry;
    struct stat file_stat;
    char full_path[2048];

    // to prevent the crash which probably gonna ba caused by MAX_DEPTH
    // so ill add this, now it is not going to crash but gives a error and closes
    if (depth >= MAX_DEPTH) {
        fprintf(stderr, "Warning: Maximum directory depth reached (%d). Skipping: %s\n", MAX_DEPTH, path);
        return;
    }

    if ((dir = opendir(path)) == NULL) {
        fprintf(stderr, "Error opening directory %s: %s\n", path, strerror(errno));
        return;
    }

    while ((entry = readdir(dir)) != NULL) {
        
        if (!running) {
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

        //! --------------------------------- Criteria Check ---------------------------------
        //! Check each criterion in order.
        //! If any one fails, set matches_criteria = 0.
        //! We evaluate each parsed field from the criteria struct one by one.

        // -f
        if (criteria->filename_reg != NULL) {
            if (!match_regex(criteria->filename_reg, entry->d_name)) {
                matches_criteria = 0;
            }
        }

        // -b
        if (criteria->size_bytes != -1) {
            if (file_stat.st_size != criteria->size_bytes) {
                matches_criteria = 0;
            }
        }

        // -l
        if (criteria->num_links != -1) {
            if (file_stat.st_nlink != criteria->num_links) {
                matches_criteria = 0;
            }
        }

        // -t
        if (criteria->file_type != 0) {
            char type_char = '?';

            if (S_ISREG(file_stat.st_mode)) type_char = 'f';
            else if (S_ISDIR(file_stat.st_mode)) type_char = 'd';
            else if (S_ISCHR(file_stat.st_mode)) type_char = 'c';
            else if (S_ISBLK(file_stat.st_mode)) type_char = 'b';
            else if (S_ISFIFO(file_stat.st_mode)) type_char = 'p';
            else if (S_ISLNK(file_stat.st_mode)) type_char = 'l';
            else if (S_ISSOCK(file_stat.st_mode)) type_char = 's';
            
            if (criteria->file_type != type_char) {
                matches_criteria = 0;
            }
        }

        // -p
        if (criteria->permissions != NULL) {
            char perms[10] = "---------";
            if (file_stat.st_mode & S_IRUSR) perms[0] = 'r';
            if (file_stat.st_mode & S_IWUSR) perms[1] = 'w';
            if (file_stat.st_mode & S_IXUSR) perms[2] = 'x';
            if (file_stat.st_mode & S_IRGRP) perms[3] = 'r';
            if (file_stat.st_mode & S_IWGRP) perms[4] = 'w';
            if (file_stat.st_mode & S_IXGRP) perms[5] = 'x';
            if (file_stat.st_mode & S_IROTH) perms[6] = 'r';
            if (file_stat.st_mode & S_IWOTH) perms[7] = 'w';
            if (file_stat.st_mode & S_IXOTH) perms[8] = 'x';
            
            if (strcmp(criteria->permissions, perms) != 0) {
                matches_criteria = 0;
            }
        }

        if (is_dir) {
            
            strncpy(path_stack[depth], entry->d_name, 255);
            path_stack[depth][255] = '\0';
            
            // here is the algorithm that decides 
            // whether the file or directory name is going to be printed.
            if (matches_criteria) {
                
                for (int i = 0; i < depth; i++) {
                    if (!path_printed[i]) {
                        print_indent(i);
                        printf("%s\n", path_stack[i]);
                        path_printed[i] = 1;
                    }
                }
                print_indent(depth);
                printf("%s\n", entry->d_name);
                *found_any = 1;
                path_printed[depth] = 1; 
            } else {
                path_printed[depth] = 0; 
            }
            
            search_recursive(full_path, criteria, depth + 1, found_any, path_stack, path_printed);
        } else {
            // if a it is a file, part...
            if (matches_criteria) {

                for (int i = 0; i < depth; i++) {
                    if (!path_printed[i]) {
                        print_indent(i);
                        printf("%s\n", path_stack[i]);
                        path_printed[i] = 1;
                    }
                }
                // print the file itself
                print_indent(depth);
                printf("%s\n", entry->d_name);
                *found_any = 1;
            }
        }
    }

    if (closedir(dir) == -1) {
        fprintf(stderr, "Error closing directory %s: %s\n", path, strerror(errno));
    }
}

void start_search(const SearchCriteria *criteria) {
    int found_any = 0;
    char path_stack[MAX_DEPTH][256];
    int path_printed[MAX_DEPTH] = {0};

    strncpy(path_stack[0], criteria->target_dir, 255);
    path_stack[0][255] = '\0';
    path_printed[0] = 0;

    search_recursive(criteria->target_dir, criteria, 1, &found_any, path_stack, path_printed);
    
    if (!found_any) {
        printf("No file found\n");
    }
}