// таблица и запуск встроенных команд оболочки

#include <stddef.h>
#include <string.h>
#include "builtin.h"
#include "commands.h"
#include "jobs.h"
#include "history.h"

// общий тип обработчика для всех встроенныз комманд
typedef int (*BuiltinHandler)(char **arg, int previous_status, int *end_shell);

typedef struct {
    const char *name;
    BuiltinHandler handler;
} BuiltinCommand;

// приводим встроенные команды к общему виду для словаря
static int builtin_cd(char **arg, int previous_status, int *end_shell) {
    (void)previous_status;
    (void)end_shell;

    return run_cd(arg);
}

static int builtin_pwd(char **arg, int previous_status, int *end_shell) {
    (void)previous_status;
    (void)end_shell;

    return run_pwd(arg);
}

static int builtin_echo(char **arg, int previous_status, int *end_shell) {
    (void)previous_status;
    (void)end_shell;

    return run_echo(arg);
}

static int builtin_help(char **arg, int previous_status, int *end_shell) {
    (void)arg;
    (void)previous_status;
    (void)end_shell;

    return run_help();
}

static int builtin_jobs(char **arg, int previous_status, int *end_shell) {
    (void)previous_status;
    (void)end_shell;

    return run_jobs(arg);
}

static int builtin_bg(char **arg, int previous_status, int *end_shell) {
    (void)previous_status;
    (void)end_shell;

    return run_bg(arg);
}

static int builtin_fg(char **arg, int previous_status, int *end_shell) {
    (void)previous_status;
    (void)end_shell;

    return run_fg(arg);
}

static int builtin_wait(char **arg, int previous_status, int *end_shell) {
    (void)previous_status;
    (void)end_shell;

    return run_wait(arg);
}

static int builtin_kill(char **arg, int previous_status, int *end_shell) {
    (void)previous_status;
    (void)end_shell;

    return run_kill(arg);
}

static int builtin_disown(char **arg, int previous_status, int *end_shell) {
    (void)previous_status;
    (void)end_shell;

    return run_disown(arg);
}

static int builtin_umask(char **arg, int previous_status, int *end_shell) {
    (void)previous_status;
    (void)end_shell;

    return run_umask(arg);
}

static int builtin_ulimit(char **arg, int previous_status, int *end_shell) {
    (void)previous_status;
    (void)end_shell;

    return run_ulimit(arg);
}

static int builtin_test(char **arg, int previous_status, int *end_shell) {
    (void)previous_status;
    (void)end_shell;

    return run_test(arg);
}

static int builtin_history(char **arg, int previous_status, int *end_shell) {
    (void)previous_status;
    (void)end_shell;

    return run_history(arg);
}

static int builtin_exit(char **arg, int previous_status, int *end_shell) {
    int result = 2;
    if (get_exit_code(arg, previous_status, &result) == 1) {
        *end_shell = 1;
    } else {
        result = 2;
    }

    return result;
}

// словарь поддерживаемых встроенных комманд
static const BuiltinCommand builtins[] = {
    {"cd", builtin_cd},         {"pwd", builtin_pwd},     {"echo", builtin_echo},
    {"help", builtin_help},     {"wait", builtin_wait},   {"jobs", builtin_jobs},
    {"bg", builtin_bg},         {"fg", builtin_fg},       {"kill", builtin_kill},
    {"disown", builtin_disown}, {"umask", builtin_umask}, {"ulimit", builtin_ulimit},
    {"exit", builtin_exit},     {"test", builtin_test},   {"history", builtin_history}};

// ищет встроенную команду в словаре по имени
static const BuiltinCommand *find_builtin(const char *name) {
    if (name == NULL) {
        return NULL;
    }

    size_t count = sizeof(builtins) / sizeof(builtins[0]);
    for (size_t i = 0; i < count; i++) {
        if (strcmp(name, builtins[i].name) == 0) {
            return &builtins[i];
        }
    }

    return NULL;
}

// возвращает имя встроенной команды по индексу или NULL
const char *get_builtin_name(size_t index) {
    size_t count = sizeof(builtins) / sizeof(builtins[0]);
    if (index >= count) {
        return NULL;
    }

    return builtins[index].name;
}

// проверяет является ли имя встроенной командой
int is_builtin(const char *name) {
    if (find_builtin(name) != NULL) {
        return 1;
    }

    return 0;
}

// выполняет встроенную команду и возвращает код встроенной команды
int run_builtin(char **arg, int previous_status, int *end_shell) {
    const BuiltinCommand *cmd = find_builtin(arg[0]);
    if (cmd == NULL) {
        return 1;
    }

    return cmd->handler(arg, previous_status, end_shell);
}