#include "hw3.h"

int main(int argc, char **argv) {
    Config cfg;

    if (parse_args(argc, argv, &cfg) != 0) {
        return EXIT_FAILURE;
    }

    if (run_coordinator(&cfg) != 0) {
        return EXIT_FAILURE;
    }

    return EXIT_SUCCESS;
}