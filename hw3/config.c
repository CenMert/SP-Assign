#include "hw3.h"

static int parse_positive(const char *arg, int *out) {
    char *end = NULL;
    long v = strtol(arg, &end, 10);
    if (end == arg || *end != '\0' || v <= 0 || v > 1000000) {
        return -1;
    }
    *out = (int)v;
    return 0;
}

int parse_args(int argc, char **argv, Config *cfg) {
    int opt;
    int got_f = 0, got_w = 0, got_l = 0, got_s = 0, got_c = 0;
    int got_d = 0, got_r = 0, got_i = 0, got_o = 0;

    memset(cfg, 0, sizeof(*cfg));

    while ((opt = getopt(argc, argv, "f:w:l:s:c:d:r:i:o:")) != -1) {
        switch (opt) {
            case 'f':
                if (parse_positive(optarg, &cfg->num_floors) != 0) goto bad;
                got_f = 1;
                break;
            case 'w':
                if (parse_positive(optarg, &cfg->word_carriers_per_floor) != 0) goto bad;
                got_w = 1;
                break;
            case 'l':
                if (parse_positive(optarg, &cfg->letter_carriers_per_floor) != 0) goto bad;
                got_l = 1;
                break;
            case 's':
                if (parse_positive(optarg, &cfg->sorting_processes_per_floor) != 0) goto bad;
                got_s = 1;
                break;
            case 'c':
                if (parse_positive(optarg, &cfg->max_words_per_floor) != 0) goto bad;
                got_c = 1;
                break;
            case 'd':
                if (parse_positive(optarg, &cfg->delivery_capacity) != 0) goto bad;
                got_d = 1;
                break;
            case 'r':
                if (parse_positive(optarg, &cfg->reposition_capacity) != 0) goto bad;
                got_r = 1;
                break;
            case 'i':
                strncpy(cfg->input_file, optarg, sizeof(cfg->input_file) - 1);
                got_i = 1;
                break;
            case 'o':
                strncpy(cfg->output_file, optarg, sizeof(cfg->output_file) - 1);
                got_o = 1;
                break;
            default:
                goto bad;
        }
    }

    if (!(got_f && got_w && got_l && got_s && got_c && got_d && got_r && got_i && got_o)) {
        fprintf(stderr, "Missing mandatory arguments.\n");
        return -1;
    }

    if (cfg->num_floors > 128) {
        fprintf(stderr, "num_floors cannot exceed 128 in this implementation.\n");
        return -1;
    }

    int fd = open(cfg->input_file, O_RDONLY);
    if (fd < 0) {
        perror("input file");
        return -1;
    }
    close(fd);

    return 0;

bad:
    fprintf(stderr, "Invalid parameter value.\n");
    return -1;
}
