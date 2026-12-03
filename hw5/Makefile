CC      = gcc
CFLAGS  = -Wall -Wextra -std=c11 -pthread -Ihdr
LDFLAGS = -pthread

SRCS    = src/main.c src/queue.c src/courier.c
OBJS    = $(SRCS:.c=.o)
TARGET  = cargoGTU

all: $(TARGET)

$(TARGET): $(OBJS)
	$(CC) $(CFLAGS) -o $@ $^ $(LDFLAGS)

src/%.o: src/%.c hdr/types.h hdr/queue.h hdr/courier.h
	$(CC) $(CFLAGS) -c $< -o $@

clean:
	rm -f $(OBJS) $(TARGET)

.PHONY: all clean
