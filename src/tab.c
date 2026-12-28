// поиск вариантов по Tab

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include "tab.h"
#include <unistd.h>
#include <sys/stat.h>
#include "builtin.h"

// добавляет копию строки в список вариантов
static int add_found(TabList *list, const char *text) {
    if (list->count >= list->cap) {
        int new_cap = 16;
        if (list->cap > 0) {
            new_cap = list->cap * 2;
        }

        char **new_found = realloc(list->found, (size_t)new_cap * sizeof(char *));
        if (new_found == NULL) {
            return 0;
        }

        list->found = new_found;
        list->cap = new_cap;
    }

    char *copy = strdup(text);
    if (copy == NULL) {
        return 0;
    }

    list->found[list->count] = copy;
    list->count++;
    return 1;
}

// освобождает память списка вариантов
void free_tab_list(TabList *list) {
    for (int i = 0; i < list->count; i++) {
        free(list->found[i]);
    }

    free(list->found);
    list->found = NULL;
    list->count = 0;
    list->cap = 0;
}

// ищет файлы и папки, начинающиеся с word
void tab_files(const char *word, TabList *list) {
    const char *slash = strrchr(word, '/');
    const char *dir_name = ".";
    const char *start = word;
    size_t dir_len = 0; // длина части пути вместе с '/'
    char *dir_buf = NULL;

    // если в слове есть '/', отделяем папку от начала имени файла
    if (slash != NULL) {
        dir_len = (size_t)(slash - word) + 1;
        start = slash + 1;

        if (slash == word) {
            dir_name = "/";
        } else {
            dir_buf = strndup(word, (size_t)(slash - word));
            if (dir_buf == NULL) {
                return;
            }
            dir_name = dir_buf;
        }
    }

    DIR *dir = opendir(dir_name);
    if (dir == NULL) {
        free(dir_buf);
        return;
    }

    size_t start_len = strlen(start);
    struct dirent *file;

    while ((file = readdir(dir)) != NULL) {
        const char *name = file->d_name;

        // пропускаем . и ..
        if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) {
            continue;
        }

        // пропускаем скрытые файлы если слово не начинается с .
        if (start[0] != '.' && name[0] == '.') {
            continue;
        }

        if (strncmp(name, start, start_len) != 0) {
            continue;
        }

        // склеиваем путь папки и найденное имя
        size_t name_len = strlen(name);
        char *result = malloc(dir_len + name_len + 1);
        if (result == NULL) {
            break;
        }

        memcpy(result, word, dir_len);
        memcpy(result + dir_len, name, name_len + 1);
        add_found(list, result);
        free(result);
    }

    closedir(dir);
    free(dir_buf);
}

// ищет встроенные команды и программы из PATH
static void tab_commands(const char *word, TabList *list) {
    size_t word_len = strlen(word);

    // exec нет в массиве builtins, поэтому проверяем отдельно
    if (strncmp("exec", word, word_len) == 0) {
        add_found(list, "exec");
    }

    // перебираем встроенные команды
    for (size_t i = 0;; i++) {
        const char *name = get_builtin_name(i);
        if (name == NULL) {
            break;
        }
        if (strncmp(name, word, word_len) == 0) {
            add_found(list, name);
        }
    }

    // берем папки из PATH
    const char *path = getenv("PATH");
    if (path == NULL) {
        path = "/bin:/usr/bin";
    }

    while (1) {
        size_t dir_len = 0;
        while (path[dir_len] != ':' && path[dir_len] != '\0') {
            dir_len++;
        }

        char *dir_name = NULL;
        if (dir_len == 0) {
            dir_name = strdup(".");
        } else {
            dir_name = strndup(path, dir_len);
        }
        if (dir_name == NULL) {
            break;
        }

        DIR *dir = opendir(dir_name);
        if (dir != NULL) {
            struct dirent *file;
            while ((file = readdir(dir)) != NULL) {
                const char *name = file->d_name;
                if (name[0] == '.' || strncmp(name, word, word_len) != 0) {
                    continue;
                }

                // собираем полный путь, чтобы проверить права на запуск
                size_t full_size = strlen(dir_name) + strlen(name) + 2;
                char *full = malloc(full_size);
                if (full == NULL) {
                    break;
                }
                snprintf(full, full_size, "%s/%s", dir_name, name);

                struct stat info;
                if (stat(full, &info) == 0 && !S_ISDIR(info.st_mode) && access(full, X_OK) == 0) {
                    add_found(list, name);
                }
                free(full);
            }
            closedir(dir);
        }
        free(dir_name);

        if (path[dir_len] == '\0') {
            break;
        }
        path += dir_len + 1;
    }
}

// сравнение двух строк для сортировки(быстрой)
static int cmp_strings(const void *a, const void *b) {
    const char *str1 = *(const char *const *)a;
    const char *str2 = *(const char *const *)b;
    return strcmp(str1, str2);
}

// сортирует список и убирает дубликаты
static void sort_tab_list(TabList *list) {
    if (list->count < 2) {
        return;
    }

    qsort(list->found, (size_t)list->count, sizeof(char *), cmp_strings);

    int write = 1;
    for (int i = 1; i < list->count; i++) {
        if (strcmp(list->found[i], list->found[write - 1]) == 0) {
            free(list->found[i]);
        } else {
            list->found[write] = list->found[i];
            write++;
        }
    }
    list->count = write;
}

// ищет варианты для слова под курсором
void tab_find(const char *line, size_t cursor, size_t *word_start, int *is_cmd, TabList *list) {
    list->found = NULL;
    list->count = 0;
    list->cap = 0;

    // идем назад от курсора до пробела или оператора
    size_t start = cursor;
    while (start > 0 && line[start - 1] != ' ' && line[start - 1] != '\t' &&
           strchr("|&;()<>", line[start - 1]) == NULL) {
        start--;
    }

    *word_start = start;

    // проверяем, стоит ли слово в начале команды
    size_t prev = start;
    while (prev > 0 && (line[prev - 1] == ' ' || line[prev - 1] == '\t')) {
        prev--;
    }
    if (prev == 0 || strchr("|&;(", line[prev - 1]) != NULL) {
        *is_cmd = 1;
    } else {
        *is_cmd = 0;
    }

    char *word = strndup(line + start, cursor - start);
    if (word == NULL) {
        return;
    }

    // если в слове есть '/', ищем файлы даже в начале команды
    if (*is_cmd == 1 && strchr(word, '/') == NULL) {
        tab_commands(word, list);
    } else {
        *is_cmd = 0;
        tab_files(word, list);
    }

    sort_tab_list(list);
    free(word);
}