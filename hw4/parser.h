#ifndef PARSER_H
#define PARSER_H

#include "types.h"

/* Parse a single log line into a log_entry_t struct.
   Format: [YYYY-MM-DD HH:MM:SS] [LEVEL] [SOURCE] MESSAGE
   Returns 0 on success, -1 on malformed line (silently skipped).
   Strips leading whitespace from MESSAGE.
   Validates LEVEL is one of ERROR/WARN/INFO/DEBUG. */
int parse_log_line(const char *line, log_entry_t *entry);

#endif /* PARSER_H */
