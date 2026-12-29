// история команд в памяти и в файле ~/.mysh_history

#ifndef HISTORY_H
#define HISTORY_H

// загружает историю из файла и обрезает если строк больше 1000
void history_init(void);

// добавляет строку в историю и дописывает в файл
void history_add(const char *line);

// освобождает память истории
void history_free(void);

// сколько записей сейчас в истории
int history_size(void);

// возвращает запись по индексу (0 .. size-1) или NULL
const char *history_get(int index);

// встроенная команда history
int run_history(char **arg);

#endif