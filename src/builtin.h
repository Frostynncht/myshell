// таблица и запуск встроенных команд оболочки

#ifndef BUILTIN_H
#define BUILTIN_H

// проверяет является ли имя встроенной командой
int is_builtin(const char *name);

// выполняет встроенную команду и возвращает код встроенной команды
int run_builtin(char **arg, int previous_status, int *end_Shell);

#endif