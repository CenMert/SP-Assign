#include "hw3.h"

static int is_lower_english(const char *s) {
    for (size_t i = 0; s[i] != '\0'; ++i) {
        if (s[i] < 'a' || s[i] > 'z') return 0;
    }
    return 1;
}

int load_input_words(const Config *cfg, SharedState *shm) {
    FILE *fp = fopen(cfg->input_file, "r");
    if (!fp) {
        perror("fopen input");
        return -1;
    }

    int count = 0;
    while (!feof(fp)) {
        int id, floor;
        char word[MAX_WORD_LEN + 1];
        int n = fscanf(fp, "%d %64s %d", &id, word, &floor);
        if (n == EOF) break;
        if (n != 3) {
            fprintf(stderr, "Invalid input line format.\n");
            fclose(fp);
            return -1;
        }
        if ((int)strlen(word) == 0 || (int)strlen(word) > MAX_WORD_LEN || !is_lower_english(word)) {
            fprintf(stderr, "Invalid word in input: %s\n", word);
            fclose(fp);
            return -1;
        }
        if (floor < 0 || floor >= cfg->num_floors) {
            fprintf(stderr, "Invalid sorting floor for word id %d\n", id);
            fclose(fp);
            return -1;
        }
        if (count >= MAX_WORDS) {
            fprintf(stderr, "Too many words (max=%d).\n", MAX_WORDS);
            fclose(fp);
            return -1;
        }

        Word *w = &shm->words[count];
        memset(w, 0, sizeof(*w));
        w->id = id;
        strncpy(w->text, word, MAX_WORD_LEN);
        w->sorting_floor = floor;
        w->len = (int)strlen(word);
        w->arrival_floor = -1;
        if (sem_init(&w->lock, 1, 1) != 0) {
            perror("sem_init word lock");
            fclose(fp);
            return -1;
        }

        ++count;
    }

    fclose(fp);
    shm->num_words = count;
    return 0;
}
