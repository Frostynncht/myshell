// работа с файловыми дескрипторами и перенаправлениями ввода-вывода

#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include "redirect.h"

// закрывает дескриптор и сообщает об ошибке
int close_fd(int fd) {
    if (close(fd) == -1) {
        perror("mysh: close");
        return 0;
    }

    return 1;
}

// повторяем dup2 если вызов прервал сигнал
int copy_fd(int fd, int target) {
    int result = dup2(fd, target);

    while (result == -1 && errno == EINTR) {
        result = dup2(fd, target);
    }

    return result;
}

// сохраняем дескриптор при прерывании сигналом
int save_fd(int fd) {
    int result = dup(fd);

    while (result == -1 && errno == EINTR) {
        result = dup(fd);
    }

    return result;
}

// открывает файл и перенаправляет потоки
int set_redirect(TokenType type, const char *file_name) {
    int flags;
    int target;
    int redirect_stderr = 0;

    if (type == TOKEN_INPUT) {
        flags = O_RDONLY;
        target = STDIN_FILENO;
    } else if (type == TOKEN_RDWR) { // <> не обрезает
        flags = O_RDWR | O_CREAT;
        target = STDIN_FILENO;
    } else if (type == TOKEN_OUTPUT) {
        flags = O_WRONLY | O_CREAT | O_TRUNC;
        target = STDOUT_FILENO;
    } else if (type == TOKEN_APPEND) {
        flags = O_WRONLY | O_CREAT | O_APPEND;
        target = STDOUT_FILENO;
    } else if (type == TOKEN_OUTPUT_ALL) {
        flags = O_WRONLY | O_CREAT | O_TRUNC;
        target = STDOUT_FILENO;
        redirect_stderr = 1;
    } else {
        flags = O_WRONLY | O_CREAT | O_APPEND;
        target = STDOUT_FILENO;
        redirect_stderr = 1;
    }

    int fd = open(file_name, flags, 0666);

    // если открытие файла прервал сигнал то повторяем
    while (fd == -1 && errno == EINTR) {
        fd = open(file_name, flags, 0666);
    }

    if (fd == -1) {
        fprintf(stderr, "mysh: %s: %s\n", file_name, strerror(errno));
        return 0;
    }

    if (copy_fd(fd, target) == -1) {
        perror("mysh: dup2");
        close_fd(fd);
        return 0;
    }

    // для &> и &>> направляем в тот же открытый файл stderr
    if (redirect_stderr == 1 && copy_fd(fd, STDERR_FILENO) == -1) {
        perror("mysh: dup2");
        close_fd(fd);
        return 0;
    }

    // закрываем лишний номер fd если не совпал с целевым потоком
    if (fd != target && (redirect_stderr == 0 || fd != STDERR_FILENO)) {
        if (close_fd(fd) == 0) {
            return 0;
        }
    }

    return 1;
}

// применяет список перенаправлений(слева направао)
int run_redirect(const Redirection *redirection) {
    while (redirection != NULL) {
        if (set_redirect(redirection->type, redirection->file_name) == 0) {
            return 0;
        }

        redirection = redirection->next;
    }

    return 1;
}