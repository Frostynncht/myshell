// поиск вариантов по Tab

#ifndef TAB_H
#define TAB_H

#include <stddef.h>

typedef struct {
    char **found; // найденные варианты
    int count;
    int cap;
} TabList;

// освобождает память списка вариантов
void free_tab_list(TabList *list);

// ищет файлы и папки начинающиеся с word
void tab_files(const char *word, TabList *list);

// ищет варианты слова под курсором
void tab_find(const char *line, size_t cursor, size_t *word_start, int *is_cmd, TabList *list);

#endif