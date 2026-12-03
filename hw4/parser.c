#include "parser.h"
#include "utils.h"
#include <string.h>
#include <ctype.h>

int parse_log_line(const char *line, log_entry_t *entry) {
    /* Parse: [YYYY-MM-DD HH:MM:SS] [LEVEL] [SOURCE] MESSAGE
       Returns 0 on success, -1 on malformed.
       Handles variable-length SOURCE and MESSAGE. */
    if (!line || !entry) return -1;

    memset(entry, 0, sizeof(log_entry_t));

    const char *p = line;

    /* Skip leading whitespace */
    while (*p && isspace((unsigned char)*p)) p++;
    if (*p == '\0') return -1; /* blank line */

    /* Parse TIMESTAMP: [YYYY-MM-DD HH:MM:SS] */
    if (*p != '[') return -1;
    p++;
    const char *ts_start = p;
    const char *ts_end = strchr(p, ']');
    if (!ts_end) return -1;

    size_t ts_len = (size_t)(ts_end - ts_start);
    if (ts_len == 0 || ts_len >= MAX_TIMESTAMP_LEN) return -1;
    memcpy(entry->timestamp, ts_start, ts_len);
    entry->timestamp[ts_len] = '\0';
    p = ts_end + 1;

    /* Skip whitespace between fields */
    while (*p && isspace((unsigned char)*p)) p++;

    /* Parse LEVEL: [LEVEL] */
    if (*p != '[') return -1;
    p++;
    const char *lv_start = p;
    const char *lv_end = strchr(p, ']');
    if (!lv_end) return -1;

    char level_str[16];
    size_t lv_len = (size_t)(lv_end - lv_start);
    if (lv_len == 0 || lv_len >= sizeof(level_str)) return -1;
    memcpy(level_str, lv_start, lv_len);
    level_str[lv_len] = '\0';

    /* Validate level */
    if (string_to_level(level_str, &entry->level) != 0)
        return -1; /* not ERROR/WARN/INFO/DEBUG → silently skip */

    entry->level_weight = get_level_weight(entry->level);
    p = lv_end + 1;

    /* Skip whitespace */
    while (*p && isspace((unsigned char)*p)) p++;

    /* Parse SOURCE: [SOURCE] */
    if (*p != '[') return -1;
    p++;
    const char *src_start = p;
    const char *src_end = strchr(p, ']');
    if (!src_end) return -1;

    size_t src_len = (size_t)(src_end - src_start);
    if (src_len == 0 || src_len >= MAX_SOURCE_LEN) return -1;
    memcpy(entry->source, src_start, src_len);
    entry->source[src_len] = '\0';
    p = src_end + 1;

    /* Strip leading whitespace from MESSAGE */
    while (*p && isspace((unsigned char)*p)) p++;

    /* Rest is MESSAGE (may be empty) */
    size_t msg_len = strlen(p);
    /* Strip trailing whitespace/newline from message */
    while (msg_len > 0 && (p[msg_len - 1] == '\n' || p[msg_len - 1] == '\r' ||
           isspace((unsigned char)p[msg_len - 1])))
        msg_len--;

    if (msg_len >= MAX_MSG_LEN)
        msg_len = MAX_MSG_LEN - 1;

    memcpy(entry->message, p, msg_len);
    entry->message[msg_len] = '\0';

    entry->is_eof = 0;
    return 0;
}
