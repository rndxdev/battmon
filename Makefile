CC = gcc
CFLAGS = -Wall -O2 $(shell pkg-config --cflags gtk+-3.0 libnotify)
LDFLAGS = $(shell pkg-config --libs gtk+-3.0 libnotify)

battmon: battmon.c
	$(CC) $(CFLAGS) -o $@ $< $(LDFLAGS)

install: battmon
	cp battmon /usr/local/bin/

clean:
	rm -f battmon

.PHONY: install clean
