CC      = gcc
CFLAGS  = -Wall -Wextra -std=c11 -D_POSIX_C_SOURCE=200809L -I./hdr
TARGETS = hogwarts wizard professor

.PHONY: all clean

all: $(TARGETS)

hogwarts: src/hogwarts.c hdr/common.h
	$(CC) $(CFLAGS) -o $@ $<

wizard: src/wizard.c hdr/common.h
	$(CC) $(CFLAGS) -o $@ $<

professor: src/professor.c hdr/common.h
	$(CC) $(CFLAGS) -o $@ $<

clean:
	rm -f $(TARGETS) *.o src/*.o
