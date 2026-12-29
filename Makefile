CC = gcc
CFLAGS = -std=c23 -Wall -Wextra -D_POSIX_C_SOURCE=200809L

SRCS = src/main.c src/lexer.c src/runner.c src/commands.c src/input.c src/ast.c src/parser.c src/jobs.c src/redirect.c src/builtin.c src/signals.c src/terminal.c src/tab.c src/history.c
OBJS = $(SRCS:.c=.o)

all: mysh

mysh: $(OBJS)
	$(CC) $(CFLAGS) $(OBJS) -o mysh

debug: CFLAGS += -g -fsanitize=address,undefined
debug: clean mysh

clean:
	rm -f mysh $(OBJS)

.PHONY: all debug clean