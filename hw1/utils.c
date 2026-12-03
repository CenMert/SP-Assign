#include <ctype.h>
#include "utils.h"

// returns 1 if matched, 0 if not matched
int match_regex(const char *pattern, const char *filename) {
    int p = 0; // pattern index
    int f = 0; // filename index

    while (pattern[p] != '\0' && filename[f] != '\0') {
        char p_char = tolower(pattern[p]);
        char f_char = tolower(filename[f]);

        // next character in the pattern is '+' ?
        if (pattern[p + 1] == '+') {
            // next char has to match!
            if (f_char != p_char) {
                return 0; // return if not
            }
            
            while (filename[f] != '\0' && tolower(filename[f]) == p_char) {
                f++;
            }
            
            // pass that '+' sign we used
            p += 2;
            
            // safety for repeated '+' symbols (los++t)
            // and also it is not given in the reqs, so kinda unnecessary
            while (pattern[p] == '+') {
                p++;
            }
        } else {
            // default char match
            if (p_char != f_char) {
                return 0;
            }
            p++;
            f++;
        }
    }

    return (pattern[p] == '\0' && filename[f] == '\0');
}