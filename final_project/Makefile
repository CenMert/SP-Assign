CC      = gcc
CFLAGS  = -Wall -Wextra -std=c11
TARGETS = ServerTrd trader analyst ticker

.PHONY: all clean

all: $(TARGETS)

ServerTrd: ServerTrd.c
	$(CC) $(CFLAGS) -o $@ $<

trader: trader.c
	$(CC) $(CFLAGS) -o $@ $<

analyst: analyst.c
	$(CC) $(CFLAGS) -o $@ $<

ticker: ticker.c
	$(CC) $(CFLAGS) -o $@ $<

clean:
	rm -f $(TARGETS) *.o server.log /tmp/smoke_*.log /tmp/ticker_smoke.log
