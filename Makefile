CC=gcc
CFLAGS=-Wall -Wextra -g -std=c11 -Iinclude
TARGET=myshell
SRCS=src/main.c src/parser.c src/executor.c src/signals.c src/utils.c

all: $(TARGET)

$(TARGET): $(SRCS)
	$(CC) $(CFLAGS) -o $@ $(SRCS)

clean:
	rm -f $(TARGET)

.PHONY: all clean
