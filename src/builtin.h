// таблица и запуск встроенных команд оболочки

#ifndef BUILTIN_H
#define BUILTIN_H

#include <stddef.h>

// проверяет является ли имя встроенной командой
int is_builtin(const char *name);

// возвращает имя встроенной команды по индексу
const char *get_builtin_name(size_t index);

// выполняет встроенную команду и возвращает код встроенной команды
int run_builtin(char **arg, int previous_status, int *end_Shell);

#endif