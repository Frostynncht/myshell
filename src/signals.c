// настройка сигналов оболочки и разбор имен сигналов

#include <stdio.h>
#include <string.h>
#include <signal.h>
#include "signals.h"

// имя сигнала и его числовой код
typedef struct {
    const char *name;
    int sig;
} SignalInfo;

// таблица поддерживаевых сигналов
static const SignalInfo signals[] = {{"HUP", SIGHUP},   {"INT", SIGINT},   {"QUIT", SIGQUIT},
                                     {"KILL", SIGKILL}, {"PIPE", SIGPIPE}, {"ALRM", SIGALRM},
                                     {"TERM", SIGTERM}, {"USR1", SIGUSR1}, {"USR2", SIGUSR2},
                                     {"CONT", SIGCONT}, {"STOP", SIGSTOP}, {"TSTP", SIGTSTP}};

// настраивает обработку сигналов в оболочке
int set_shell_signals(int interactive) {
    if (signal(SIGINT, SIG_IGN) == SIG_ERR || signal(SIGQUIT, SIG_IGN) == SIG_ERR) {

        perror("mysh: signal");
        return 0;
    }

    if (interactive == 1) {
        if (signal(SIGTSTP, SIG_IGN) == SIG_ERR || signal(SIGTTIN, SIG_IGN) == SIG_ERR ||
            signal(SIGTTOU, SIG_IGN) == SIG_ERR) {

            perror("mysh: signal");
            return 0;
        }
    }

    return 1;
}

// возвращает базовую обработку сигналов для ребенка
int reset_child_signal(void) {
    if (signal(SIGINT, SIG_DFL) == SIG_ERR || signal(SIGQUIT, SIG_DFL) == SIG_ERR ||
        signal(SIGPIPE, SIG_DFL) == SIG_ERR || signal(SIGTSTP, SIG_DFL) == SIG_ERR ||
        signal(SIGTTIN, SIG_DFL) == SIG_ERR || signal(SIGTTOU, SIG_DFL) == SIG_ERR) {

        perror("mysh: signal");
        return 0;
    }

    return 1;
}

// переводит номер или имя сигнала в числовой код
int get_signal_number(const char *text, int *sig) {
    if (text == NULL || text[0] == '\0') {
        return 0;
    }

    // если сигнал задан от 0 до 9 переводим строку в число
    if (text[0] >= '0' && text[0] <= '9') {
        int num = 0;

        for (int i = 0; text[i] != '\0'; i++) {
            if (text[i] < '0' || text[i] > '9') {
                return 0;
            }

            // собираем число и проверяем что оно <= 64
            num = num * 10 + (text[i] - '0');
            if (num > 64) {
                return 0;
            }
        }
        *sig = num;
        return 1;
    }

    // если имя начинается с SIG пропускаем их
    if (strncmp(text, "SIG", 3) == 0) {
        text += 3;
    }

    // ищем имя сигнала в таблицк
    size_t count = sizeof(signals) / sizeof(signals[0]);
    for (size_t i = 0; i < count; i++) {
        if (strcmp(text, signals[i].name) == 0) {
            *sig = signals[i].sig;
            return 1;
        }
    }

    return 0;
}