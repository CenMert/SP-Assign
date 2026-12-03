// Regex + operator implementation in C

#include <ctype.h>

static int match_here(const char *pattern, const char *filename) {

    // Pattern fully consumed => success (substring semantics).
    if (*pattern == '\0') {
        return 1;
    }

    // invalid start with +
    if (*pattern == '+') {
        return 0;
    }

    char p0 = (char)tolower((unsigned char)pattern[0]);

    // Case: current pattern char is followed by '+'
    if (pattern[1] == '+') {
        // Need at least one occurrence
        if (*filename == '\0' ||
            (char)tolower((unsigned char)*filename) != p0) {
            return 0;
        }

        // Consume maximal run of this char in filename
        const char *end = filename;
        while (*end != '\0' &&
               (char)tolower((unsigned char)*end) == p0) {
            end++;
        }

        // Backtrack: try all possible lengths (>=1)
        // from greedy to minimal
        for (const char *cut = end; cut > filename; --cut) {
            if (match_here(pattern + 2, cut)) {
                return 1;
            }
        }
        return 0;
    }

    // Normal single-char match
    if (*filename == '\0') {
        return 0;
    }

    if ((char)tolower((unsigned char)*filename) != p0) {
        return 0;
    }

    return match_here(pattern + 1, filename + 1);
}

// returns 1 if matched, 0 if not matched
int match_regex(const char *pattern, const char *filename) {
    if (!pattern || !filename) {
        return 0;
    }

    // Try matching from every start position in filename.
    // This makes patterns behave as "contains" instead of strict full-name match.
    for (const char *start = filename;; ++start) {
        if (match_here(pattern, start)) {
            return 1;
        }
        if (*start == '\0') {
            break;
        }
    }

    return 0;
}