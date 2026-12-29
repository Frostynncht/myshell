// история команд в памяти и в файле ~/.mysh_history

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include "history.h"

#define HISTORY_MAX 1000

static char **history_list = NULL;
static int history_count = 0;
static int history_cap = 0;

// собирает путь $HOME/.mysh_history
static char *get_history_path(void) {
    const char *home = getenv("HOME");
    if (home == NULL || home[0] == '\0') {
        return NULL;
    }

    size_t size = strlen(home) + strlen("/.mysh_history") + 1;
    char *path = malloc(size);
    if (path == NULL) {
        return NULL;
    }

    snprintf(path, size, "%s/.mysh_history", home);
    return path;
}

// записывает весь буфер в файл с повтором при EINTR (1 - ок, 0 - ошибка)
static int write_all(int fd, const char *buf, size_t len) {
    size_t done = 0;
    while (done < len) {
        ssize_t written = write(fd, buf + done, len - done);
        if (written == -1) {
            if (errno == EINTR) {
                continue;
            }
            return 0;
        }
        done += (size_t)written;
    }

    return 1;
}

// добавляет строку в массив истории в памяти (не больше 1000)
static void add_to_memory(const char *line) {
    char *copy = strdup(line);
    if (copy == NULL) {
        return;
    }

    // если уже 1000 записей, удаляем самую старую и сдвигаем влево
    if (history_count == HISTORY_MAX) {
        free(history_list[0]);
        memmove(history_list, history_list + 1, (HISTORY_MAX - 1) * sizeof(char *));
        history_list[HISTORY_MAX - 1] = copy;
        return;
    }

    if (history_count >= history_cap) {
        int new_cap = 32;
        if (history_cap > 0) {
            new_cap = history_cap * 2;
        }
        if (new_cap > HISTORY_MAX) {
            new_cap = HISTORY_MAX;
        }

        char **new_list = realloc(history_list, (size_t)new_cap * sizeof(char *));
        if (new_list == NULL) {
            free(copy);
            return;
        }

        history_list = new_list;
        history_cap = new_cap;
    }

    history_list[history_count] = copy;
    history_count++;
}

// перезаписывает файл истории строками из памяти
static void rewrite_history_file(const char *path) {
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    while (fd == -1 && errno == EINTR) {
        fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    }
    if (fd == -1) {
        return;
    }

    for (int i = 0; i < history_count; i++) {
        size_t len = strlen(history_list[i]);
        char *buf = malloc(len + 2);
        if (buf == NULL) {
            break;
        }
        snprintf(buf, len + 2, "%s\n", history_list[i]);
        write_all(fd, buf, len + 1);
        free(buf);
    }

    close(fd);
}

// загружает историю из файла и обрезает его если записей больше 1000
void history_init(void) {
    char *path = get_history_path();
    if (path == NULL) {
        return;
    }

    FILE *file = fopen(path, "r");
    if (file == NULL) {
        // отсутствие файла при первом запуске не ошибка
        free(path);
        return;
    }

    char *line = NULL;
    size_t cap = 0;
    ssize_t len = 0;
    int total = 0; // сколько всего непустых строк было в файле

    while ((len = getline(&line, &cap, file)) != -1) {
        // убираем \n и \r в конце строки
        while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) {
            line[len - 1] = '\0';
            len--;
        }

        if (len > 0) {
            add_to_memory(line);
            total++;
        }
    }

    free(line);
    fclose(file);

    // если в файле было больше 1000 строк то обрезаем его
    if (total > HISTORY_MAX) {
        rewrite_history_file(path);
    }

    free(path);
}

// добавляет строку в память и дописывает в файл через O_APPEND
void history_add(const char *line) {
    if (line == NULL || line[0] == '\0') {
        return;
    }

    add_to_memory(line);

    char *path = get_history_path();
    if (path == NULL) {
        return;
    }

    int fd = open(path, O_WRONLY | O_CREAT | O_APPEND, 0600);
    while (fd == -1 && errno == EINTR) {
        fd = open(path, O_WRONLY | O_CREAT | O_APPEND, 0600);
    }
    free(path);

    if (fd == -1) {
        return;
    }

    // склеиваем строку и \n чтобы дописать за один write
    size_t len = strlen(line);
    char *buf = malloc(len + 2);
    if (buf != NULL) {
        snprintf(buf, len + 2, "%s\n", line);
        write_all(fd, buf, len + 1);
        free(buf);
    }

    close(fd);
}

void history_free(void) {
    for (int i = 0; i < history_count; i++) {
        free(history_list[i]);
    }

    free(history_list);
    history_list = NULL;
    history_count = 0;
    history_cap = 0;
}

int history_size(void) {
    return history_count;
}

const char *history_get(int index) {
    if (index < 0 || index >= history_count) {
        return NULL;
    }

    return history_list[index];
}

// встроенная команда history: печатает историю с номерами
int run_history(char **arg) {
    if (arg[1] != NULL) {
        fprintf(stderr, "mysh: history: no arguments expected\n");
        return 1;
    }

    for (int i = 0; i < history_count; i++) {
        if (printf("%5d  %s\n", i + 1, history_list[i]) < 0) {
            perror("mysh: history");
            return 1;
        }
    }

    if (fflush(stdout) == EOF || ferror(stdout)) {
        perror("mysh: history");
        return 1;
    }

    return 0;
}