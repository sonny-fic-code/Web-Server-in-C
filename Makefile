CC ?= cc
CFLAGS ?= -std=c11 -O2 -Wall -Wextra -Wpedantic

.PHONY: all run clean

all: webserver

webserver: server.c
	$(CC) $(CFLAGS) server.c -o webserver

run: webserver
	./webserver 8080 www

clean:
	rm -f webserver

