CC ?= cc
PKG_CONFIG ?= pkg-config
app: main.c
	$(CC) -std=c17 -Wall -Wextra $(CFLAGS) $< $(shell $(PKG_CONFIG) --cflags --libs fdk) -o $@
.PHONY: clean
clean:
	rm -f app
