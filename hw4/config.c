#include "config.h"
#include "utils.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <getopt.h>

int parse_args(int argc, char *argv[], config_t *cfg) {
    /* Initialize defaults */
    memset(cfg, 0, sizeof(config_t));
    cfg->timeout_sec = 10;
    cfg->reader_threads = 0;
    cfg->worker_threads = 0;
    cfg->capacity_a = 0;
    cfg->capacity_b = 0;
    cfg->capacity_d = 0;

    int opt;
    while ((opt = getopt(argc, argv, "c:f:k:t:w:a:b:d:T:o:O:")) != -1) {
        switch (opt) {
        case 'c':
            strncpy(cfg->config_file, optarg, MAX_PATH_LEN - 1);
            break;
        case 'f':
            strncpy(cfg->filter_file, optarg, MAX_PATH_LEN - 1);
            break;
        case 'k': {
            /* Parse comma-separated keywords */
            char *copy = strdup(optarg);
            if (!copy) { LOG_ERR("strdup failed"); return -1; }
            char *tok = strtok(copy, ",");
            cfg->num_keywords = 0;
            while (tok && cfg->num_keywords < MAX_KEYWORDS) {
                strncpy(cfg->keywords[cfg->num_keywords], tok, MAX_SOURCE_LEN - 1);
                cfg->num_keywords++;
                tok = strtok(NULL, ",");
            }
            free(copy);
            break;
        }
        case 't':
            cfg->reader_threads = atoi(optarg);
            break;
        case 'w':
            cfg->worker_threads = atoi(optarg);
            break;
        case 'a':
            cfg->capacity_a = atoi(optarg);
            break;
        case 'b':
            cfg->capacity_b = atoi(optarg);
            break;
        case 'd':
            cfg->capacity_d = atoi(optarg);
            break;
        case 'T':
            cfg->timeout_sec = atoi(optarg);
            break;
        case 'o':
            strncpy(cfg->output_file, optarg, MAX_PATH_LEN - 1);
            break;
        case 'O':
            strncpy(cfg->binary_file, optarg, MAX_PATH_LEN - 1);
            break;
        default:
            fprintf(stderr, "Usage: %s -c <config> -f <filter> -k <keywords> "
                    "-t <threads> -w <workers> -a <capA> -b <capB> -d <capD> "
                    "[-T <timeout>] -o <output> -O <binary>\n", argv[0]);
            return -1;
        }
    }
    return 0;
}

int load_config_file(config_t *cfg) {
    /* Read log file paths from config file, one per line */
    FILE *fp = fopen(cfg->config_file, "r");
    if (!fp) {
        LOG_ERR("Cannot open config file: %s", cfg->config_file);
        return -1;
    }

    char line[MAX_PATH_LEN];
    cfg->num_files = 0;
    while (fgets(line, sizeof(line), fp) && cfg->num_files < MAX_FILES) {
        /* Strip trailing newline and whitespace */
        size_t len = strlen(line);
        while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r' ||
               line[len - 1] == ' ' || line[len - 1] == '\t'))
            line[--len] = '\0';

        /* Skip blank lines */
        if (len == 0) continue;

        strncpy(cfg->log_files[cfg->num_files], line, MAX_PATH_LEN - 1);
        cfg->num_files++;
    }

    fclose(fp);

    if (cfg->num_files == 0) {
        LOG_ERR("Config file contains no log file entries");
        return -1;
    }
    return 0;
}

int load_filter_file(config_t *cfg) {
    /* Read priority source names from filter file, one per line */
    FILE *fp = fopen(cfg->filter_file, "r");
    if (!fp) {
        LOG_ERR("Cannot open filter file: %s", cfg->filter_file);
        return -1;
    }

    char line[MAX_SOURCE_LEN];
    cfg->num_priority_sources = 0;
    while (fgets(line, sizeof(line), fp) && cfg->num_priority_sources < MAX_PRIORITY_SOURCES) {
        size_t len = strlen(line);
        while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r' ||
               line[len - 1] == ' ' || line[len - 1] == '\t'))
            line[--len] = '\0';

        if (len == 0) continue;

        strncpy(cfg->priority_sources[cfg->num_priority_sources], line, MAX_SOURCE_LEN - 1);
        cfg->num_priority_sources++;
    }

    fclose(fp);
    return 0; /* empty filter is allowed */
}

int validate_config(const config_t *cfg) {
    /* Validate all required fields and constraints */
    if (cfg->config_file[0] == '\0') {
        LOG_ERR("Missing -c <config_file>"); return -1;
    }
    if (cfg->filter_file[0] == '\0') {
        LOG_ERR("Missing -f <filter_file>"); return -1;
    }
    if (cfg->num_keywords == 0) {
        LOG_ERR("Missing or empty -k <keywords>"); return -1;
    }
    if (cfg->reader_threads < 1) {
        LOG_ERR("-t must be >= 1"); return -1;
    }
    if (cfg->worker_threads < 1 || cfg->worker_threads > MAX_WORKERS) {
        LOG_ERR("-w must be 1..%d", MAX_WORKERS); return -1;
    }
    if (cfg->capacity_a < 4) {
        LOG_ERR("-a must be >= 4"); return -1;
    }
    if (cfg->capacity_b < 4) {
        LOG_ERR("-b must be >= 4"); return -1;
    }
    if (cfg->capacity_d < 2) {
        LOG_ERR("-d must be >= 2"); return -1;
    }
    if (cfg->timeout_sec < 1) {
        LOG_ERR("-T must be >= 1"); return -1;
    }
    if (cfg->output_file[0] == '\0') {
        LOG_ERR("Missing -o <output_file>"); return -1;
    }
    if (cfg->binary_file[0] == '\0') {
        LOG_ERR("Missing -O <binary_file>"); return -1;
    }
    return 0;
}

int is_priority_source(const config_t *cfg, const char *source) {
    /* Linear scan through priority source list */
    for (int i = 0; i < cfg->num_priority_sources; i++) {
        if (strcmp(cfg->priority_sources[i], source) == 0)
            return 1;
    }
    return 0;
}
