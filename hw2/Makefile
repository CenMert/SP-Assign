CC := gcc
CFLAGS := -Wall -Wextra -std=c11 -g
TARGET := procSearch
SRCS := main.c process.c search.c regexPlus.c
OBJS := $(SRCS:.c=.o)

.PHONY: all clean

all: $(TARGET)

$(TARGET): $(OBJS)
	$(CC) $(CFLAGS) -o $@ $^

%.o: %.c
	$(CC) $(CFLAGS) -c $< -o $@

clean:
	rm -f $(OBJS) $(TARGET)
