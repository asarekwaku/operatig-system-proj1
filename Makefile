CC=gcc
CFLAGS=-Wall -Wextra -std=c99

all: quash

quash: shell.c
	$(CC) $(CFLAGS) shell.c -o quash

clean:
	rm -f quash
