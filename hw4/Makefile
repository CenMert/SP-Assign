CC      = gcc
CFLAGS  = -Wall -Wextra -pthread
LDFLAGS = -pthread -lrt

SRCS   = $(wildcard *.c)
OBJS   = $(SRCS:.c=.o)
TARGET = analyzer

all: $(TARGET)

$(TARGET): $(OBJS)
	$(CC) $(CFLAGS) -o $@ $^ $(LDFLAGS)

%.o: %.c $(wildcard *.h)
	$(CC) $(CFLAGS) -c $< -o $@

clean:
	rm -f $(OBJS) $(TARGET)

.PHONY: all clean
