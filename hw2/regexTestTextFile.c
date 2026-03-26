// I checked if the function runs properly
// testing in this way is much efficient than finding 
// files in a directory

#include "regexPlus.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// returns line count of file.txt, returns 1 if file cannot be opened
// basic file reading function to check if the file is read properly
int getFileRowNumber() {
    FILE *file;
    int ch;
    int line_count = 0;

    file = fopen("rgxTest.txt", "r");

    if (file == NULL) {
        return 1;
    }

    while ((ch = fgetc(file)) != EOF) {
        if (ch == '\n') {
            line_count++;
        }
    }

    fclose(file);

    return line_count;
}

int main() {
    int lineCount = getFileRowNumber();

    if (lineCount <= 0) {
        printf("File could not be read or has no rows.\n");
        return 1;
    }

    char pattern[128];
    char filename[256];

    printf("Enter pattern: ");
    if (fgets(pattern, sizeof(pattern), stdin) == NULL) {
        printf("Pattern could not be read.\n");
        return 1;
    }
    pattern[strcspn(pattern, "\n")] = '\0';

    FILE *file = fopen("rgxTest.txt", "r");
    if (file == NULL) {
        printf("rgxTest.txt could not be opened.\n");
        return 1;
    }

    for (int i = 0; i < lineCount; i++) {
        if (fgets(filename, sizeof(filename), file) == NULL) {
            break;
        }

        filename[strcspn(filename, "\n")] = '\0';

        if (match_regex(pattern, filename)) {
            printf("MATCH: %s\n", filename);
        } else {
            printf("NO MATCH: %s\n", filename);
        }
    }

    fclose(file);

    return 0;
}