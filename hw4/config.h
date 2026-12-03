#ifndef CONFIG_H
#define CONFIG_H

#include "types.h"

/* Parse command-line arguments using getopt. Returns 0 on success, -1 on error. */
int parse_args(int argc, char *argv[], config_t *cfg);

/* Load the config file (-c) listing log file paths, one per line. */
int load_config_file(config_t *cfg);

/* Load the priority source filter file (-f), one SOURCE per line. */
int load_filter_file(config_t *cfg);

/* Validate all configuration values (bounds, file existence). Returns 0 on success. */
int validate_config(const config_t *cfg);

/* Check if a source is in the priority filter list. Returns 1 if found. */
int is_priority_source(const config_t *cfg, const char *source);

#endif /* CONFIG_H */
