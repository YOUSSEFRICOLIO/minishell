CC = gcc
CFLAGS = -std=c11 -Wall -Wextra -Wpedantic -g
TARGET = mini-shell

all: $(TARGET)

$(TARGET): mini_shell.c
	$(CC) $(CFLAGS) -o $(TARGET) mini_shell.c

clean:
	rm -f $(TARGET)

.PHONY: all clean
