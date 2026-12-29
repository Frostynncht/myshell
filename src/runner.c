// выполнение дерева команд, конвейеров, подоболочек и фоновых задач

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/wait.h>
#include <sys/resource.h>
#include <time.h>
#include <errno.h>
#include "runner.h"
#include "builtin.h"
#include "jobs.h"
#include "redirect.h"
#include "signals.h"

// запускает пронрамме а при неудаче возвращает номер ошибки
static int exec_program(char **arg) {
    if (arg[0][0] == '\0') {
        return ENOENT;
    }

    if (strchr(arg[0], '/') != NULL) {
        execv(arg[0], arg);
        return errno;
    }

    // получаем каталоги поиска если нету то PATH используем стандартные
    const char *path = getenv("PATH");
    if (path == NULL) {
        path = "/bin:/usr/bin";
    }

    int permission_error = 0;
    size_t name_len = strlen(arg[0]);

    while (1) {
        size_t dir_len = 0;
        // считаем символы текущего каталога до : или конца PATH
        while (path[dir_len] != ':' && path[dir_len] != '\0') {
            dir_len++;
        }

        // место для каталога, имени программы, / и нуля в конце
        char *file_name = malloc(dir_len + name_len + 2);
        if (file_name == NULL) {
            return ENOMEM;
        }

        size_t position = 0;

        if (dir_len != 0) {
            // копируем только текущий каталог, без остальной части PATH
            memcpy(file_name, path, dir_len);
            position = dir_len;
            file_name[position] = '/';
            position++;
        }

        // дописываем имя программы с нулем в конце
        strcpy(file_name + position, arg[0]);

        execv(file_name, arg);

        int saved_errno = errno;
        free(file_name);

        // продолжаем поиск только если нет файла или запрет доступа
        if (saved_errno == EACCES) {
            permission_error = 1;
        } else if (saved_errno != ENOENT && saved_errno != ENOTDIR) {
            return saved_errno;
        }

        // если текущий каталог последний, заканчиваем поиск
        if (path[dir_len] == '\0') {
            break;
        }

        path += dir_len + 1;
    }

    if (permission_error == 1) {
        return EACCES;
    }

    return ENOENT;
}

// выполняет простую команду в дочерном процессе
static void run_simple_command(const Node *node, int previous_status, int pipe_stderr) {
    if (reset_child_signal() == 0) {
        _exit(1);
    }

    if (run_redirect(node->redirects) == 0) {
        _exit(1);
    }

    // для |& направляем stderr туда же куда и stdout
    if (pipe_stderr == 1 && copy_fd(STDOUT_FILENO, STDERR_FILENO) == -1) {
        perror("mysh: dup2");
        _exit(1);
    }

    int result;

    // встроенные команды внутри конвейера выполняются в ребенке
    if (strcmp(node->simple.arg[0], "exec") == 0) {
        if (node->simple.arg[1] == NULL) {
            result = 0;
        } else {
            // arg + 1 пропускает "exec" и указывает на программу
            int saved_errno = exec_program(node->simple.arg + 1);
            result = 126;

            if (saved_errno == ENOENT) {
                result = 127;
            }

            fprintf(stderr, "mysh: %s: %s\n", node->simple.arg[1], strerror(saved_errno));
            _exit(result);
        }
    } else if (is_builtin(node->simple.arg[0]) == 1) {
        int end_shell = 0;
        result = run_builtin(node->simple.arg, previous_status, &end_shell);
    } else {
        // при успехе программа заменяет ребенка а при ошибке получаем ее номер
        int saved_errno = exec_program(node->simple.arg);

        result = 126;
        if (saved_errno == ENOENT) {
            result = 127;
        }

        fprintf(stderr, "mysh: %s: %s\n", node->simple.arg[0], strerror(saved_errno));
        _exit(result);
    }

    // перед _exit выводим оставшуюся часть встроенной команды
    if (fflush(stdout) == EOF) {
        perror("mysh: fflush");
        result = 1;
    }

    _exit(result);
}

static void run_subshell_command(const Node *node, int previous_status, int pipe_stderr) {
    if (reset_child_signal() == 0) {
        _exit(1);
    }

    if (run_redirect(node->redirects) == 0) {
        _exit(1);
    }

    // для |& направляем stderr туда же куда и stdout
    if (pipe_stderr == 1 && copy_fd(STDOUT_FILENO, STDERR_FILENO) == -1) {
        perror("mysh: dup2");
        _exit(1);
    }

    int end_shell = 0;
    // внутри подоболочки управление терминалом отключено
    int result = run_tree(node->op.left, previous_status, &end_shell, 0);

    if (fflush(stdout) == EOF) {
        perror("mysh: fflush");
        result = 1;
    }

    _exit(result);
}

// запускает все команды конвейера (если & то в фоне без ожидания)
static int run_pipe(const Node *tree, const Node *job_node, int previous_status, int interactive,
                    int background) {
    if (fflush(stdout) == EOF) {
        perror("mysh: fflush");
        return 1;
    }

    // считаем команды, идем по левой ветке конвейера
    int command_count = 1;
    const Node *node = tree;

    while (node->type == NODE_PIPE || node->type == NODE_PIPE_ALL) {
        command_count++;
        node = node->op.left;
    }

    // массив указателей на команды в порядке запуска
    const Node **commands = malloc(command_count * sizeof(*commands));
    if (commands == NULL) {
        perror("mysh: malloc");
        return 1;
    }

    // запоминаем для каждой команды идет ли после нее |&
    int *pipe_stderr = calloc((size_t)command_count, sizeof(*pipe_stderr));
    if (pipe_stderr == NULL) {
        perror("mysh: calloc");
        free(commands);
        return 1;
    }

    // заполняем правые команды с конца справа налево
    node = tree;
    int position = command_count - 1;

    while (node->type == NODE_PIPE || node->type == NODE_PIPE_ALL) {
        commands[position] = node->op.right;
        if (node->type == NODE_PIPE_ALL) {
            pipe_stderr[position - 1] = 1;
        }
        position--;
        node = node->op.left;
    }

    commands[0] = node;

    pid_t *pids = malloc(command_count * sizeof(*pids));
    if (pids == NULL) {
        perror("mysh: malloc");
        free(pipe_stderr);
        free(commands);
        return 1;
    }

    int prev_read = -1;
    pid_t pgid = 0;  // общая группа процессов для всего конвейера
    int started = 0; // сколько детей успешно создалось
    int failed = 0;  // была ли ошибка запуска или ожидания

    // одна команда - один проход цикла
    for (int command = 0; command < command_count; command++) {
        int have_next;
        // есть ли еще команда
        if (command + 1 < command_count) {
            have_next = 1;
        } else {
            have_next = 0;
        }

        // два конца нового канала
        int pipefd[2] = {-1, -1};

        // если есть еще команда
        if (have_next == 1) {
            // создаем канал от текущей до следующецй команде
            if (pipe(pipefd) == -1) {
                perror("mysh: pipe");
                failed = 1;
                break;
            }
        }

        pid_t pid = fork();
        if (pid == -1) {
            perror("mysh: fork");
            // ребенка не создали - новый канал теперь не нужен
            if (have_next == 1) {
                close_fd(pipefd[0]);
                close_fd(pipefd[1]);
            }
            failed = 1;
            break;
            // настраиваем ввод и вывод в ребенке
        } else if (pid == 0) {
            // в интерактивном режиме переводим процесс в группу конвейера и даем ей терминад
            if (interactive == 1) {
                if (setpgid(0, pgid) == -1) {
                    // если первый процесс уже закончилсмя то создаем свою группу
                    if (pgid != 0 && errno == EPERM) {
                        if (setpgid(0, 0) == -1) {
                            perror("mysh: setpgid");
                            _exit(1);
                        }
                    } else {
                        perror("mysh: setpgid");
                        _exit(1);
                    }
                }

                if (background == 0 && command == 0 && tcsetpgrp(STDIN_FILENO, getpgrp()) == -1) {
                    perror("mysh: tcsetpgrp");
                }
            }
            // если есть предыдущая команда, то делаем ввод от предыдущей команды
            if (prev_read != -1 && copy_fd(prev_read, STDIN_FILENO) == -1) {
                perror("mysh: dup2");
                _exit(1);
            }

            // если есть следующая команда, то делаем вывод в новый канал
            if (have_next == 1 && copy_fd(pipefd[1], STDOUT_FILENO) == -1) {
                perror("mysh: dup2");
                _exit(1);
            }

            // после dup2 старый номер чтения ребенку больше не нужен
            if (prev_read != -1) {
                if (close_fd(prev_read) == 0) {
                    _exit(1);
                }
            }

            // закрываем неиспользуемые номера нового канала
            if (have_next == 1) {
                if (close_fd(pipefd[0]) == 0 || close_fd(pipefd[1]) == 0) {
                    _exit(1);
                }
            }

            // выполняет одну команду (подоболочка и группа в конвейере идут одинаково)
            if (commands[command]->type == NODE_SUBSHELL || commands[command]->type == NODE_GROUP) {
                run_subshell_command(commands[command], previous_status, pipe_stderr[command]);
            } else {
                run_simple_command(commands[command], previous_status, pipe_stderr[command]);
            }

            _exit(1);
        }

        // родитель записывает pid ребенка в массив(для waitpid)
        pids[started] = pid;
        started++;

        // первый процесс задает номер группы всего конвейера
        if (pgid == 0) {
            pgid = pid;
        }

        if (interactive == 1) {
            if (setpgid(pid, pgid) == -1 && errno != EACCES && errno != ESRCH) {
                perror("mysh: setpgid");
            }
            if (background == 0 && command == 0 && tcsetpgrp(STDIN_FILENO, pgid) == -1) {
                perror("mysh: tcsetpgrp");
            }
        }

        // родителю не нужен предыдущий канал чтения
        if (prev_read != -1) {
            if (close_fd(prev_read) == 0) {
                failed = 1;
            }
        }

        // родитель закрывает новый канал для записи
        if (have_next == 1) {
            if (close_fd(pipefd[1]) == 0) {
                failed = 1;
            }
            prev_read = pipefd[0];
        } else { // нового канала больше нет
            prev_read = -1;
        }
    }

    // закрываем оставшийся конец чтения после цикла
    if (prev_read != -1) {
        // получилось ли закрыть предыдущий канал
        if (close(prev_read) == -1) {
            perror("mysh: close");
            failed = 1;
        }
    }

    // фоновый конвейер не ждем, сразу кладем все процессы в jobs
    if (background == 1) {
        if (started > 0) {
            char *cmd = node_to_str(job_node);
            const char *job_text = "background";
            if (cmd != NULL) {
                job_text = cmd;
            }

            int job_id = add_job(pgid, pids, started, JOB_RUNNING, job_text);
            if (interactive == 1 && job_id != -1) {
                printf("[%d] %d\n", job_id, (int)pids[started - 1]);
                fflush(stdout);
            }
            free(cmd);
        }

        free(pids);
        free(pipe_stderr);
        free(commands);
        return failed;
    }

    int last_status = 0; // результат последней команды
    int stopped = 0;
    int stop_sig = 0;
    int alive_count = 0; // сколько процессов конвейера еще остановились и еще живы
    int options = 0;
    if (interactive == 1) {
        options = WUNTRACED;
    }

    // ждем результатов детей которых уде запустили
    for (int i = 0; i < started; i++) {
        int status;
        pid_t result;

        // первый раз ждем этого ребенка
        result = waitpid(pids[i], &status, options);
        // если ожидание прервал сигнал - повторяем вызов
        while (result == -1 && errno == EINTR) {
            result = waitpid(pids[i], &status, options);
        }

        if (result == -1) {
            perror("mysh: waitpid");
            failed = 1;
        } else if (WIFSTOPPED(status)) {
            stopped = 1;
            stop_sig = WSTOPSIG(status);
            // оставляем в массиве только остановленные процессы
            pids[alive_count] = pids[i];
            alive_count++;
        } else if (i == started - 1) { // сохраняем статус последней команды
            last_status = status;
        }
    }

    if (interactive == 1 && tcsetpgrp(STDIN_FILENO, getpgrp()) == -1) {
        perror("mysh: tcsetpgrp");
    }

    if (failed == 0 && stopped == 1) {
        char *cmd = node_to_str(tree);
        const char *job_text = "Pipe";
        if (cmd != NULL) {
            job_text = cmd;
        }

        int job_id = add_job(pgid, pids, alive_count, JOB_STOPPED, job_text);

        if (job_id != -1) {
            printf("\n[%d]+  %-24s%s\n", job_id, "Stopped", job_text);
            fflush(stdout);
        }

        free(cmd);
        free(pids);
        free(pipe_stderr);
        free(commands);

        return 128 + stop_sig;
    }

    // массив pids больше не нужен
    free(pids);
    free(pipe_stderr);
    free(commands);

    // проверка были ли ошибка
    if (failed == 1) {
        return 1;
    }

    // показывает как завершилась последняя команда
    if (WIFEXITED(last_status)) {
        return WEXITSTATUS(last_status);
    }

    // если последняя команда завершилась по сигналу
    if (WIFSIGNALED(last_status)) {
        return 128 + WTERMSIG(last_status);
    }

    return 1;
}

// запускает конвейер на переднем плане
int run_pipe_node(const Node *tree, int previous_status, int interactive) {
    return run_pipe(tree, tree, previous_status, interactive, 0);
}

// выполняет встроенные команды с перенаправлениями
int run_my_command_node(const Node *node, int previous_status, int *end_shell) {
    // по умолчанию после команды продолжаем работу оболочки
    *end_shell = 0;

    // без перенаправлений не трогаем дескрипторы
    if (node->redirects == NULL) {
        return run_builtin(node->simple.arg, previous_status, end_shell);
    }

    if (fflush(stdout) == EOF) {
        perror("mysh: fflush");
        return 1;
    }

    int saved_input = save_fd(STDIN_FILENO);
    if (saved_input == -1) {
        perror("mysh: dup");
        return 1;
    }

    // сохраняем stdout чтобы вернуть его после перенаправления
    int saved_output = save_fd(STDOUT_FILENO);
    if (saved_output == -1) {
        perror("mysh: dup");
        close(saved_input);

        return 1;
    }

    // сохраняем stderr на случай &> или &>>
    int saved_error = save_fd(STDERR_FILENO);
    if (saved_error == -1) {
        perror("mysh: dup");
        close(saved_input);
        close(saved_output);

        return 1;
    }

    int result = 1;
    int redirects_ok = run_redirect(node->redirects);

    // выполняем нужную встроенную команду
    if (redirects_ok == 1) {
        result = run_builtin(node->simple.arg, previous_status, end_shell);
    }

    if (fflush(stdout) == EOF) {
        perror("mysh: fflush");
        result = 1;
    }

    // возвращаем оболочке прежние ввод и вывод и поток ошибок
    if (copy_fd(saved_input, STDIN_FILENO) == -1) {
        perror("mysh: dup2");
        result = 1;
    }

    if (copy_fd(saved_output, STDOUT_FILENO) == -1) {
        perror("mysh: dup2");
        result = 1;
    }

    if (copy_fd(saved_error, STDERR_FILENO) == -1) {
        perror("mysh: dup2");
        result = 1;
    }

    // сбрасываем возможный флаг ошибки после возврата stdout
    clearerr(stdout);

    // закрываем дополнительные дескрипторы после восстановления
    if (close_fd(saved_input) == 0 || close_fd(saved_output) == 0 || close_fd(saved_error) == 0) {
        result = 1;
    }

    return result;
}

// выполняет группу команд { список; } в текущем процессе оболочки
static int run_group_node(const Node *node, int previous_status, int *end_shell, int interactive) {
    // без перенаправлений просто выполняем список внутри группы
    if (node->redirects == NULL) {
        return run_tree(node->op.left, previous_status, end_shell, interactive);
    }

    if (fflush(stdout) == EOF) {
        perror("mysh: fflush");
        return 1;
    }

    // сохраняем потоки, чтобы вернуть после группы
    int saved_input = save_fd(STDIN_FILENO);
    if (saved_input == -1) {
        perror("mysh: dup");
        return 1;
    }

    int saved_output = save_fd(STDOUT_FILENO);
    if (saved_output == -1) {
        perror("mysh: dup");
        close_fd(saved_input);
        return 1;
    }

    int saved_error = save_fd(STDERR_FILENO);
    if (saved_error == -1) {
        perror("mysh: dup");
        close_fd(saved_input);
        close_fd(saved_output);
        return 1;
    }

    int result = 1;
    if (run_redirect(node->redirects) == 1) {
        result = run_tree(node->op.left, previous_status, end_shell, interactive);
    }

    if (fflush(stdout) == EOF) {
        perror("mysh: fflush");
        result = 1;
    }

    //  возвращаем потоки
    if (copy_fd(saved_input, STDIN_FILENO) == -1) {
        perror("mysh: dup2");
        result = 1;
    }

    if (copy_fd(saved_output, STDOUT_FILENO) == -1) {
        perror("mysh: dup2");
        result = 1;
    }

    if (copy_fd(saved_error, STDERR_FILENO) == -1) {
        perror("mysh: dup2");
        result = 1;
    }

    clearerr(stdout);

    // закрываем сохраненные копии
    if (close_fd(saved_input) == 0 || close_fd(saved_output) == 0 || close_fd(saved_error) == 0) {
        result = 1;
    }

    return result;
}

// ждет завершения или остановки дочернего процесса и возвращает код его выхода
static int wait_child_status(pid_t pid, int interactive, const Node *node) {
    int options = 0;
    if (interactive == 1) {
        // WUNTRACED ловит остановку по ctrl+z
        options = WUNTRACED;
    }

    int status;
    pid_t result = waitpid(pid, &status, options);

    // если сигнал прервал ожидание то ждем еще раз
    while (result == -1 && errno == EINTR) {
        result = waitpid(pid, &status, options);
    }

    // возвращаемс терминал оболочке после работы команды
    if (interactive == 1 && tcsetpgrp(STDIN_FILENO, getpgrp()) == -1) {
        perror("mysh: tcsetpgrp");
    }

    if (result == -1) {
        perror("mysh: waitpid");
        return 1;
    }

    if (WIFEXITED(status)) {
        return WEXITSTATUS(status);
    }

    if (WIFSIGNALED(status)) {
        return 128 + WTERMSIG(status);
    }

    if (WIFSTOPPED(status)) {
        char *cmd = node_to_str(node);
        const char *job_text = "command";
        if (cmd != NULL) {
            job_text = cmd;
        }

        int job_id = add_job(pid, &pid, 1, JOB_STOPPED, job_text);
        if (job_id != -1) {
            printf("\n[%d]+  %-24s%s\n", job_id, "Stopped", job_text);
            fflush(stdout);
        }
        free(cmd);

        return 128 + WSTOPSIG(status);
    }

    return 1;
}

// запускает отдельную программу по данным из узла дерева
int run_simple_node(const Node *node, int interactive) {
    if (fflush(stdout) == EOF) {
        perror("mysh: fflush");
        return 1;
    }

    pid_t pid = fork();
    if (pid == -1) {
        perror("mysh: fork");
        return 1;
    } else if (pid == 0) {
        if (interactive == 1) {
            if (setpgid(0, 0) == -1) {
                perror("mysh: setpgid");
                _exit(1);
            }

            if (tcsetpgrp(STDIN_FILENO, getpgrp()) == -1) {
                perror("mysh: tcsetpgrp");
            }
        }

        run_simple_command(node, 0, 0);
    }

    if (interactive == 1) {
        if (setpgid(pid, pid) == -1 && errno != EACCES && errno != ESRCH) {
            perror("mysh: setpgid");
        }
        if (tcsetpgrp(STDIN_FILENO, pid) == -1) {
            perror("mysh: tcsetpgrp");
        }
    }

    return wait_child_status(pid, interactive, node);
}

// создает отдельный процесс для команды в скобках
static int run_subshell_node(const Node *node, int previous_result, int interactive) {
    if (fflush(stdout) == EOF) {
        perror("mysh: fflush");
        return 1;
    }

    pid_t pid = fork();
    if (pid == -1) {
        perror("mysh: fork");
        return 1;
    } else if (pid == 0) {
        // переводим подоболочку в отдельную группу процессов и даем ей терминал
        if (interactive == 1) {
            if (setpgid(0, 0) == -1) {
                perror("mysh: setpgid");
                _exit(1);
            }

            if (tcsetpgrp(STDIN_FILENO, getpgrp()) == -1) {
                perror("mysh: tcsetpgrp");
            }
        }

        run_subshell_command(node, previous_result, 0);
    }

    if (interactive == 1) {
        // группу ставим и в родителе а терминал отдаем подоболочке
        if (setpgid(pid, pid) == -1 && errno != EACCES && errno != ESRCH) {
            perror("mysh: setpgid");
        }
        if (tcsetpgrp(STDIN_FILENO, pid) == -1) {
            perror("mysh: tcsetpgrp");
        }
    }

    return wait_child_status(pid, interactive, node);
}

// запускает узел дерева в фоне и не ждет его завершения
static int run_background_node(const Node *node, int previous_result, int interactive) {
    // фоновый конвейер запускаем напрямую, чтобы jobs видел все его процессы
    if (node->op.left != NULL &&
        (node->op.left->type == NODE_PIPE || node->op.left->type == NODE_PIPE_ALL)) {
        return run_pipe(node->op.left, node, previous_result, interactive, 1);
    }

    if (fflush(stdout) == EOF) {
        perror("mysh: fflush");
        return 1;
    }

    pid_t pid = fork();
    if (pid == -1) {
        perror("mysh: fork");
        return 1;
    } else if (pid == 0) {
        // в интерактивном режиме отделяем фоновый процесс от группы терминала
        if (interactive == 1 && setpgid(0, 0) == -1) {
            perror("mysh: setpgid");
            _exit(1);
        }

        // возвращаем обычные сигналы
        if (reset_child_signal() == 0) {
            _exit(1);
        }

        int end_shell = 0;
        int status = run_tree(node->op.left, previous_result, &end_shell, 0);

        if (fflush(stdout) == EOF) {
            perror("mysh: fflush");
            status = 1;
        }
        _exit(status);
    }

    if (interactive == 1 && setpgid(pid, pid) == -1 && errno != EACCES && errno != ESRCH) {
        perror("mysh: setpgid");
    }

    char *cmd = node_to_str(node);
    const char *job_text = "background";
    if (cmd != NULL) {
        job_text = cmd;
    }

    int job_id = add_job(pid, &pid, 1, JOB_RUNNING, job_text);
    if (interactive == 1 && job_id != -1) {
        printf("[%d] %d\n", job_id, (int)pid);
        fflush(stdout);
    }
    free(cmd);

    return 0;
}

// выполняет exec в оболочке
static int run_exec_node(const Node *node, int *end_shell, int interactive) {
    if (fflush(stdout) == EOF) {
        perror("mysh: fflush");
        return 1;
    }

    // перенаправления exec применяются навсегда и не восстанавливаются
    if (run_redirect(node->redirects) == 0) {
        if (interactive == 0) {
            *end_shell = 1;
        }
        return 1;
    }

    // если после exec нет команды просто оставляем новые потоки у оболочки
    if (node->simple.arg[1] == NULL) {
        return 0;
    }

    // перед заменой образа процесса возвращаем обработку сигналов
    if (reset_child_signal() == 0) {
        return 1;
    }

    // arg + 1 массив аргументов без слова "exec"
    int saved_errno = exec_program(node->simple.arg + 1);

    // если exec не удался то в интерактивном режиме возвращаем сигналы оболочки
    if (interactive == 1) {
        set_shell_signals(1);
    } else {
        *end_shell = 1;
    }

    int result = 126;
    if (saved_errno == ENOENT) {
        result = 127;
    }

    fprintf(stderr, "mysh: %s: %s\n", node->simple.arg[1], strerror(saved_errno));
    return result;
}

// считает разницу реального времени в секундах
static double get_real_time(struct timespec start, struct timespec end) {
    double sec = (double)(end.tv_sec - start.tv_sec);
    double nsec = (double)(end.tv_nsec - start.tv_nsec) / 1000000000.0;
    double total = sec + nsec;

    if (total < 0.0) {
        return 0.0;
    }

    return total;
}

// считает разницу времени процессора в секундах
static double get_cpu_time(struct timeval start, struct timeval end) {
    double sec = (double)(end.tv_sec - start.tv_sec);
    double usec = (double)(end.tv_usec - start.tv_usec) / 1000000.0;
    double total = sec + usec;

    if (total < 0.0) {
        return 0.0;
    }

    return total;
}

// выводит одну строку времени в формате баша
static void print_time(const char *name, double total) {
    int min = (int)(total / 60.0);
    double sec = total - min * 60.0;

    fprintf(stderr, "%s\t%dm%.3fs\n", name, min, sec);
}

// выполняте команду с time и печатает время работы
static int run_time_node(const Node *node, int previous_result, int *end_shell, int interactive) {
    // забираем старых фоновых детей(чтобы их время не попало в наш замер)
    update_jobs();

    struct timespec real_start;
    struct timespec real_end;
    struct rusage self_start;
    struct rusage self_end;
    struct rusage child_start;
    struct rusage child_end;

    // берем время до запуска команды
    if (clock_gettime(CLOCK_MONOTONIC, &real_start) == -1 ||
        getrusage(RUSAGE_SELF, &self_start) == -1 ||
        getrusage(RUSAGE_CHILDREN, &child_start) == -1) {
        perror("mysh: time");

        return run_tree(node->op.left, previous_result, end_shell, interactive);
    }

    // выполняем команду и запоминаем код
    int status = run_tree(node->op.left, previous_result, end_shell, interactive);

    // берем время после команды
    if (clock_gettime(CLOCK_MONOTONIC, &real_end) == -1 ||
        getrusage(RUSAGE_SELF, &self_end) == -1 || getrusage(RUSAGE_CHILDREN, &child_end) == -1) {
        perror("mysh: time");
        return status;
    }

    double real = get_real_time(real_start, real_end);
    double user = get_cpu_time(child_start.ru_utime, child_end.ru_utime) +
                  get_cpu_time(self_start.ru_utime, self_end.ru_utime);
    double sys = get_cpu_time(child_start.ru_stime, child_end.ru_stime) +
                 get_cpu_time(self_start.ru_stime, self_end.ru_stime);

    fprintf(stderr, "\n");
    print_time("real", real);
    print_time("user", user);
    print_time("sys", sys);
    fflush(stderr);

    return status;
}

// выполняет узел дерева и возвращает код последней команды
int run_tree(const Node *node, int previous_result, int *end_shell, int interactive) {
    if (node == NULL || *end_shell == 1) {
        return previous_result;
    }

    switch (node->type) {
    case NODE_SIMPLE:
        if (strcmp(node->simple.arg[0], "exec") == 0) {
            return run_exec_node(node, end_shell, interactive);
        }

        if (is_builtin(node->simple.arg[0]) == 1) {
            return run_my_command_node(node, previous_result, end_shell);
        }

        return run_simple_node(node, interactive);

    case NODE_SUBSHELL:
        return run_subshell_node(node, previous_result, interactive);

    case NODE_GROUP:
        return run_group_node(node, previous_result, end_shell, interactive);

    case NODE_PIPE:
    case NODE_PIPE_ALL:
        return run_pipe_node(node, previous_result, interactive);

    case NODE_AND:
    case NODE_OR:
    case NODE_SEQUENCE: {
        // сначал левую часть выполняем
        int status = run_tree(node->op.left, previous_result, end_shell, interactive);

        // после exit остальные команды не запускаем
        if (*end_shell == 1) {
            return status;
        }

        // для && правая часть только после успеха
        if (node->type == NODE_AND && status != 0) {
            return status;
        }

        // для || правая часть только после ошибки
        if (node->type == NODE_OR && status == 0) {
            return status;
        }

        // для ; правая часть независимо от левой
        return run_tree(node->op.right, status, end_shell, interactive);
    }

    case NODE_BACKGROUND: {
        int status = run_background_node(node, previous_result, interactive);
        if (node->op.right != NULL) {
            return run_tree(node->op.right, status, end_shell, interactive);
        }

        return status;
    }

    case NODE_TIME:
        return run_time_node(node, previous_result, end_shell, interactive);

    case NODE_NOT:
        int status = run_tree(node->op.left, previous_result, end_shell, interactive);
        if (*end_shell == 1) {
            return status;
        }

        if (status == 0) {
            return 1;
        }

        return 0;

    default:
        fprintf(stderr, "mysh: not ready\n");
        return 2;
    }
}