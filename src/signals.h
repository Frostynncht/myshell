// настройка сигналов оболочки и разбор имен сигналов

#ifndef SIGNALS_H
#define SIGNALS_H

// настраивает обработку сигналов для оболочки
int set_shell_signals(int interactive);

// возвращает базовую обработку сигналов в ребенке
int reset_child_signal(void);

// переводит номер или имя сигнала в числовой код
int get_signal_number(const char *text, int *sig);

#endif