CC ?= cc
CFLAGS ?= -Wall -Wextra -Werror

.PHONY: all clean test
all: greeting

greeting: main.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -o $@ main.c

test: greeting
	test "$$(./greeting)" = "Hello, Nubols!"

clean:
	rm -f greeting
