#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <errno.h>
#include "input.h"
#include "commands.h"
#include "lexer.h"

static char *read_input(int interactive, int *input_error, const char **text) {
    *input_error = 0;
    size_t capacity = 64;
    size_t len = 0;
    char *line = malloc(capacity);

    if (line == NULL) {
        *input_error = 1;
        perror("mysh: malloc");
        return NULL;
    }

    int input_char; 

    // читаем по одному символу(чтобы не забирать воод след команды)
    while(1) {
        if (text != NULL) {
            // конец текста переданного через -c
            if (**text == '\0') {
                input_char = EOF;
                break;
            }

            input_char = (unsigned char)**text;
            (*text)++;
        } else {
            char symbol;
            ssize_t result = read(STDIN_FILENO, &symbol, 1);

            if (result == -1) {
                if (errno == EINTR) {
                    continue;
                }

                *input_error = 1;
                perror("mysh: input");
                free(line);
                return NULL;
            }

            if (result == 0) {
                input_char = EOF;
                break;
            }

            input_char = (unsigned char)symbol;
        }

        if (input_char == '\n') {
            line[len] = '\0';
            LineState state = get_line_state(line);

            if (state == LINE_READY) {
                break;
            }

            if (state == LINE_SLASH) {
                // убираем завершающий "\"
                len--;
            }

            // вывод приглашения при продолжении в терминале
            if (interactive == 1) {
                if (fprintf(stderr, "> ") < 0 || fflush(stderr) == EOF) {
                    *input_error = 1;
                    perror("mysh: prompt");
                    free(line);
                    return NULL;
                }
            }

            if (state == LINE_SLASH) {
                // Enter тоже не записываем
                continue;
            }
        }

        // перевыделяем память под строку
        if (len + 1 >= capacity) {
            capacity *= 2;
            char *new_line = realloc(line, capacity);

            if (new_line == NULL) {
                *input_error = 1;
                perror("mysh: realloc");
                free(line);
                return NULL;
            }

            line = new_line;
        }

        line[len] = (char)input_char;
        len++;
    }

    // если ввод закончился до первого символа - строки нет
    if (input_char == EOF && len == 0) {
        free(line);
        return NULL;
    }

    line[len] = '\0';
    return line;
}

// читает команду из стандартного ввода
char *read_line(int interactive, int *input_error) {
    return read_input(interactive, input_error, NULL);
}

// читает команду из строки аргумента -c
char *read_command(const char **text, int *input_error) {
    return read_input(0, input_error, text);
}

int print_prompt(void) {
    // при вводе из файла или пайпа приглашение не выводим
    if (isatty(STDIN_FILENO) == 0) {
        return 1;
    }

    char *dir = get_curr_dir();

    if (dir == NULL) {
        return 0;
    }

    // выводим текущую директорию и знак 
    if (fprintf(stderr, "%s$ ", dir) < 0 || fflush(stderr) == EOF) {
        perror("mysh: prompt");
        free(dir);
        return 0;
    }

    free(dir);
    return 1;
}