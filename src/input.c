// чтение входных строк и вывод приглашения

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <errno.h>
#include <string.h>
#include "input.h"
#include "commands.h"
#include "lexer.h"
#include "terminal.h"
#include "history.h"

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
    while (1) {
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

// читаем команлу с терминала через raw mode с поддержкой переноса строк
static char *read_interactive(int *input_error) {
    *input_error = 0;
    size_t capacity = 64;
    size_t len = 0;
    char *line = malloc(capacity);
    if (line == NULL) {
        *input_error = 1;
        perror("mysh: malloc");
        return NULL;
    }

    line[0] = '\0';
    int new_line = 0;

    // читаем по одной строке, склеиваем пока команда не закончится
    while (1) {
        EditStatus status;
        char *part = terminal_getline(new_line, &status);

        if (status == EDIT_ERROR) {
            *input_error = 1;
            free(line);
            return NULL;
        }

        if (status == EDIT_CANCEL) {
            // после ctrl+c выбрасываем ввод и возвращаем пустую строко для нового приглашения
            line[0] = '\0';
            return line;
        }

        if (status == EDIT_EOF) {
            // на пустой строке ctrl+d завершает mysh
            if (len == 0) {
                free(line);
                return NULL;
            }

            // если ctrl+d посреди незаконченной команды отдаем что есть для ошибки синтаксиса
            fprintf(stderr, "\n");
            return line;
        }

        // сохраняем в историю
        if (part[0] != '\0') {
            history_add(part);
        }

        size_t part_len = strlen(part);

        // расширяем буфер под старую строку + новую часть + \n + \0
        while (len + part_len + 2 > capacity) {
            capacity *= 2;
            char *new_line = realloc(line, capacity);
            if (new_line == NULL) {
                *input_error = 1;
                perror("mysh: realloc");
                free(part);
                free(line);
                return NULL;
            }

            line = new_line;
        }

        // дописываем прочитанную часть в конец общей строки
        memcpy(line + len, part, part_len);
        len += part_len;
        line[len] = '\0';
        free(part);

        LineState state = get_line_state(line);

        if (state == LINE_READY) {
            return line;
        }

        if (state == LINE_SLASH) {
            // убираем завершающий '\' перед соединением со следующей строкой
            len--;
            line[len] = '\0';
        } else {
            // сохраняем перенос строки внутри незакрытой кавычки, скобки, после оператора
            line[len] = '\n';
            len++;
            line[len] = '\0';
        }

        // печатаем вторичное приглашение для продолжения команды
        if (fprintf(stderr, "> ") < 0 || fflush(stderr) == EOF) {
            *input_error = 1;
            perror("mysh: prompt");
            free(line);
            return NULL;
        }

        new_line = 1;
    }
}

// читает команду из стандартного ввода
char *read_line(int interactive, int *input_error) {
    if (interactive == 1) {
        return read_interactive(input_error);
    }

    return read_input(0, input_error, NULL);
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