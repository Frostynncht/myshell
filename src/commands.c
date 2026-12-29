// реализация встроенных команд cd, pwd, echo, help, exit, umask, ulimit, test

#include <stdio.h>
#include <unistd.h>
#include <string.h>
#include <stdlib.h>
#include <errno.h>
#include <sys/stat.h>
#include <sys/resource.h>
#include <limits.h>
#include "commands.h"

// выводит текущий каталог, аргументы не поддерживаются
int run_pwd(char **arg) {
    if (arg[1] != NULL) {
        fprintf(stderr, "mysh: pwd: no arguments expected\n");
        return 2;
    }

    char *dir = get_curr_dir();
    if (dir == NULL) {
        return 1;
    }

    int result = 0;

    // проверка удалось ли записать путь
    if (printf("%s\n", dir) < 0 || fflush(stdout) == EOF || ferror(stdout)) {
        perror("mysh: pwd");
        result = 1;
    }

    free(dir);
    return result;
}

char *get_curr_dir(void) {
    size_t capacity = 64;
    char *dir = malloc(capacity);

    if (dir == NULL) {
        perror("mysh: malloc");
        return NULL;
    }

    while (getcwd(dir, capacity) == NULL) {
        // если ошибка не из-за маленького буфера
        if (errno != ERANGE) {
            perror("mysh: getcwd");
            free(dir);
            return NULL;
        }

        capacity *= 2;
        char *new_dir = realloc(dir, capacity);

        if (new_dir == NULL) {
            perror("mysh: realloc");
            free(dir);
            return NULL;
        }

        dir = new_dir;
    }

    return dir;
}

int run_cd(char **arg) {
    if (arg[1] != NULL && arg[2] != NULL) {
        fprintf(stderr, "mysh: cd: too many arguments\n");
        return 1;
    }

    char *target_dir = arg[1];

    // если аргумент не указан, то переходим в домашнюю директорию
    if (target_dir == NULL) {
        target_dir = getenv("HOME");

        if (target_dir == NULL) {
            fprintf(stderr, "mysh: cd: HOME not set\n");
            return 1;
        }
    }
    // переходим в указанную директорию
    if (chdir(target_dir) != 0) {
        perror("mysh: cd");
        return 1;
    }

    return 0;
}

int run_echo(char **arg) {
    int first_arg = 1;
    int print_newline = 1;

    // если первый аргумент -n, то не печатаем перевод строки
    if (arg[1] != NULL && strcmp(arg[1], "-n") == 0) {
        first_arg = 2;
        print_newline = 0;
    }

    // печатаем все аргументы начиная с first_arg
    for (int i = first_arg; arg[i] != NULL; i++) {
        if (i > first_arg && printf(" ") < 0) {
            perror("mysh: echo");
            return 1;
        }
        if (printf("%s", arg[i]) < 0) {
            perror("mysh: echo");
            return 1;
        }
    }

    if (print_newline == 1 && printf("\n") < 0) {
        perror("mysh: echo");
        return 1;
    }

    // проверка вывелось ли все в stdout
    if (fflush(stdout) == EOF || ferror(stdout)) {
        perror("mysh: echo");
        return 1;
    }

    return 0;
}

int run_help(void) {
    printf("cd [dir] - change current directory\n");
    printf("pwd - print current directory\n");
    printf("echo [-n] [args] - print arguments\n");
    printf("help - show this help\n");
    printf("exit [code] - close the shell\n");
    printf("exec [cmd [args]] - replace shell with command\n");
    printf("umask [mask] - show or set file permission mask\n");
    printf("ulimit (-n|-t|-v) [val] - show or set resource limits\n");
    printf("test expr - evaluate conditional expression\n");
    printf("history - show command history\n");
    printf("jobs - list active jobs\n");
    printf("fg [%%n] - move job to foreground\n");
    printf("bg [%%n] - continue stopped job in background\n");
    printf("kill [-s sig | -sig] pid | %%n ... - send signal\n");
    printf("wait [pid | %%n] - wait for background jobs\n");
    printf("disown [%%n] - remove job from jobs table\n");

    if (fflush(stdout) == EOF || ferror(stdout)) {
        perror("mysh: help");
        return 1;
    }

    return 0;
}

// получает код exit, но не завершает процесс
int get_exit_code(char **arg, int last_status, int *exit_status) {
    *exit_status = last_status;

    if (arg[1] == NULL) {
        return 1;
    }

    if (arg[2] != NULL) {
        fprintf(stderr, "mysh: exit: too many arguments\n");
        return 0;
    }

    const char *number_text = arg[1];
    int i = 0;
    int neg = 0;
    int valid = 1;
    int number = 0;

    // пропускаем +, запоминаем -
    if (number_text[i] == '+' || number_text[i] == '-') {
        if (number_text[i] == '-') {
            neg = 1;
        }
        i++;
    }

    // после знака должна быть хотя бы одна цифра
    if (number_text[i] == '\0') {
        valid = 0;
    }

    while (number_text[i] != '\0') {
        if (number_text[i] < '0' || number_text[i] > '9') {
            valid = 0;
            break;
        }

        // собираем число в пределах от 0 до 255
        number = (number * 10 + (number_text[i] - '0')) % 256;
        i++;
    }

    if (valid == 0) {
        fprintf(stderr, "mysh: exit: expected number argument\n");
        return 0;
    }

    if (neg == 1) {
        number = (256 - number) % 256;
    }

    *exit_status = number;
    return 1;
}

// выводит текущую маску прав или устанавливает новую
int run_umask(char **arg) {
    // без аргументов показываем текущую маску
    if (arg[1] == NULL) {
        mode_t curr = umask(0);
        umask(curr);

        // %04о выводит 4 восьмеричные цифры с нулями слева
        if (printf("%04o\n", (unsigned int)curr) < 0 || fflush(stdout) == EOF || ferror(stdout)) {
            perror("mysh: umask");
            return 1;
        }

        return 0;
    }

    if (arg[2] != NULL) {
        fprintf(stderr, "mysh: umask: too many arguments\n");
        return 1;
    }

    const char *text = arg[1];
    if (text[0] == '\0') { // например umask ""
        fprintf(stderr, "mysh: umask: empty mask\n");
        return 1;
    }

    unsigned int mask = 0;
    for (int i = 0; text[i] != '\0'; i++) {
        if (text[i] < '0' || text[i] > '7') {
            fprintf(stderr, "mysh: umask: %s: expected octal number\n", text);
            return 1;
        }

        mask = mask * 8 + (unsigned int)(text[i] - '0');
        if (mask > 0777) { // маска не может быть больше восьмеричного 0777
            fprintf(stderr, "mysh: umask: %s: expected number < 1000\n", text);
            return 1;
        }
    }

    // применяем новую маску
    umask((mode_t)mask);
    return 0;
}

// выводит или устанавливает лимит ресурсов: ulimit -n/-t/-v значение
int run_ulimit(char **arg) {
    if (arg[1] == NULL) {
        fprintf(stderr, "mysh: ulimit: expected -n/-t/-v\n");
        return 1;
    }

    int resource = 0;
    unsigned long long scale = 1; // равен 1(1 сек или 1 файл) для -n/-t и равен 1024(1 кб) для -v

    if (strcmp(arg[1], "-n") == 0) {
        resource = RLIMIT_NOFILE;
    } else if (strcmp(arg[1], "-t") == 0) {
        resource = RLIMIT_CPU;
    } else if (strcmp(arg[1], "-v") == 0) {
        resource = RLIMIT_AS;
        scale = 1024; // 1 кб
    } else {
        fprintf(stderr, "mysh: ulimit: %s: invalid option\n", arg[1]);
        return 1;
    }

    if (arg[2] != NULL && arg[3] != NULL) {
        fprintf(stderr, "mysh: ulimit: too many arguments\n");
        return 1;
    }

    struct rlimit limit;
    // без значения выводим текущее "soft" ограничение
    if (arg[2] == NULL) {
        // берем у ядра текущие значения soft и  hard лимитов
        if (getrlimit(resource, &limit) == -1) {
            perror("mysh: ulimit");
            return 1;
        }

        if (limit.rlim_cur == RLIM_INFINITY) {
            if (printf("unlimited\n") < 0) {
                perror("mysh: ulimit");
                return 1;
            }
        } else { // если лимит конечный печатаем его значение
            unsigned long long value = (unsigned long long)limit.rlim_cur / scale;
            if (printf("%llu\n", value) < 0) {
                perror("mysh: ulimit");
                return 1;
            }
        }

        if (fflush(stdout) == EOF || ferror(stdout)) {
            perror("mysh: ulimit");
            return 1;
        }

        return 0;
    }

    if (strcmp(arg[2], "unlimited") == 0) {
        limit.rlim_cur = RLIM_INFINITY;
        limit.rlim_max = RLIM_INFINITY;
    } else {
        const char *text = arg[2];
        if (text[0] == '\0') {
            fprintf(stderr, "mysh: ulimit: invalid limit\n");
            return 1;
        }

        // переводим строку цифр в число
        unsigned long long value = 0;
        for (int i = 0; text[i] != '\0'; i++) {
            if (text[i] < '0' || text[i] > '9') {
                fprintf(stderr, "mysh: ulimit: %s: invalid number\n", text);
                return 1;
            }

            unsigned long long digit = (unsigned long long)(text[i] - '0');
            if (value > (ULLONG_MAX - digit) / 10) {
                fprintf(stderr, "mysh: ulimit: %s: number too large\n", text);
                return 1;
            }

            value = value * 10 + digit;
        }

        if (value > (unsigned long long)RLIM_INFINITY / scale) {
            fprintf(stderr, "mysh: ulimit: %s: limit out of range\n", text);
            return 1;
        }

        // переводим число в единицы ядра(для в -v байты) и проверяем если совпало с unlimited
        rlim_t new_limit = (rlim_t)(value * scale);
        if (new_limit == RLIM_INFINITY) {
            fprintf(stderr, "mysh: ulimit: %s: limit out of range\n", text);
            return 1;
        }

        limit.rlim_cur = new_limit;
        limit.rlim_max = new_limit;
    }

    // применяем новые ограничение в ядре(на оболочу и детей)
    if (setrlimit(resource, &limit) == -1) {
        perror("mysh: ulimit");
        return 1;
    }

    return 0;
}

// проверяет флаг tеst (строки -z/-n файлы -e/-f/-d/-r/-w/-x)
static int test_flag(const char *op, const char *arg) {
    // пустая ли строкаа
    if (strcmp(op, "-z") == 0) {
        if (arg[0] == '\0') {
            return 0;
        }

        return 1;
    }

    // непустая ли строка
    if (strcmp(op, "-n") == 0) {
        if (arg[0] != '\0') {
            return 0;
        }

        return 1;
    }

    struct stat info;
    // существует ли файл или папка
    if (strcmp(op, "-e") == 0) {
        if (stat(arg, &info) == 0) {
            return 0;
        }

        return 1;
    }

    // обычный ли файл
    if (strcmp(op, "-f") == 0) {
        if (stat(arg, &info) == 0 && S_ISREG(info.st_mode)) {
            return 0;
        }

        return 1;
    }

    // папка ли
    if (strcmp(op, "-d") == 0) {
        if (stat(arg, &info) == 0 && S_ISDIR(info.st_mode)) {
            return 0;
        }

        return 1;
    }

    // модно ли читать
    if (strcmp(op, "-r") == 0) {
        if (access(arg, R_OK) == 0) {
            return 0;
        }

        return 1;
    }

    // можно ли писать
    if (strcmp(op, "-w") == 0) {
        if (access(arg, W_OK) == 0) {
            return 0;
        }

        return 1;
    }

    // можно ли запускать
    if (strcmp(op, "-x") == 0) {
        if (access(arg, X_OK) == 0) {
            return 0;
        }

        return 1;
    }

    fprintf(stderr, "mysh: test: %s: unknown operator\n", op);
    return 2;
}

// проверяет оператор сравнения
static int is_compare_op(const char *op) {
    if (strcmp(op, "=") == 0 || strcmp(op, "!=") == 0 || strcmp(op, "-eq") == 0 ||
        strcmp(op, "-ne") == 0 || strcmp(op, "-lt") == 0 || strcmp(op, "-le") == 0 ||
        strcmp(op, "-gt") == 0 || strcmp(op, "-ge") == 0) {
        return 1;
    }

    return 0;
}

// переводит строку в целое число
static int read_test_num(const char *text, long long *num) {
    if (text[0] == '\0') {
        return 0;
    }

    errno = 0;
    char *end = NULL;
    long long value = strtoll(text, &end, 10); // переводит строку в число (10 - десятичная система)

    // проверяем переполнения, и что вся строка была числом
    if (errno == ERANGE || end == text || *end != '\0') {
        return 0;
    }

    *num = value;
    return 1;
}

// сравнивает две строки или два числа
static int test_compare(const char *left, const char *op, const char *right) {
    if (is_compare_op(op) == 0) {
        fprintf(stderr, "mysh: test: %s: unknown operator\n", op);
        return 2;
    }

    // равны ли строки
    if (strcmp(op, "=") == 0) {
        if (strcmp(left, right) == 0) {
            return 0;
        }

        return 1;
    }

    // не равны ли строки
    if (strcmp(op, "!=") == 0) {
        if (strcmp(left, right) != 0) {
            return 0;
        }

        return 1;
    }

    // оба аргумента должны быть числами
    long long a = 0;
    long long b = 0;
    if (read_test_num(left, &a) == 0) {
        fprintf(stderr, "mysh: test: %s: integer expected\n", left);
        return 2;
    }

    if (read_test_num(right, &b) == 0) {
        fprintf(stderr, "mysh: test: %s: integer expected\n", right);
        return 2;
    }

    // проверка на числовые операторы
    int is_true = 0;
    if (strcmp(op, "-eq") == 0) {
        is_true = (a == b);
    } else if (strcmp(op, "-ne") == 0) {
        is_true = (a != b);
    } else if (strcmp(op, "-lt") == 0) {
        is_true = (a < b);
    } else if (strcmp(op, "-le") == 0) {
        is_true = (a <= b);
    } else if (strcmp(op, "-gt") == 0) {
        is_true = (a > b);
    } else if (strcmp(op, "-ge") == 0) {
        is_true = (a >= b);
    }

    if (is_true == 1) {
        return 0;
    }

    return 1;
}

// выполняет test(0 - истина, 1 - ложь, 2 - ошибка)
int run_test(char **arg) {
    // пропускаем "test"
    char **args = arg + 1;
    int count = 0;

    while (args[count] != NULL) {
        count++;
    }

    // пустой test всегда возвращает 1
    if (count == 0) {
        return 1;
    }

    // снимаем ! в начале выражения
    int invertion = 0;
    while (count > 1 && strcmp(args[0], "!") == 0) {
        // если написано "test ! = !" то это сравнение строк
        if (count == 3 && is_compare_op(args[1]) == 1) {
            break;
        }
        if (invertion == 0) {
            invertion = 1;
        } else {
            invertion = 0;
        }

        args++;
        count--;
    }

    int result = 2;
    if (count == 1) {
        if (args[0][0] != '\0') {
            result = 0;
        } else {
            result = 1;
        }
    } else if (count == 2) {
        result = test_flag(args[0], args[1]);
    } else if (count == 3) {
        result = test_compare(args[0], args[1], args[2]);
    } else {
        fprintf(stderr, "mysh: test: too many arguments\n");
        return 2;
    }

    // код 2 не переворачиваем при !
    if (result == 2) {
        return 2;
    }

    if (invertion == 1) {
        if (result == 0) {
            return 1;
        }

        return 0;
    }

    return result;
}