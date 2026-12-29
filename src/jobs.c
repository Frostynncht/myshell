// таблица заданий и команды jobs, fg, bg, kill, wait, disown

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <errno.h>
#include <signal.h>
#include <unistd.h>
#include <limits.h>
#include "jobs.h"
#include "signals.h"

typedef struct {
    int id;           // номер задания
    pid_t pgid;       // идентификатор группы процессов
    pid_t *pids;      // все процессы задания
    JobState *states; // состояние каждого процесса в задании
    int pid_count;
    int alive_count; // сколько процессов еще не завершилось
    int last_status; // статус последнего процесса
    JobState state;
    int notified;  // выводилось ли сообщение о новом состоянии
    int order;     // порядок актуальности
    char *command; // текст команды для вывода в jobs и fg
} Job;

static Job *jobs = NULL;
static int job_count = 0;
static int job_capacity = 0;
static int next_order = 1;
static pid_t shell_pid = -1; // pid интерактивной оболочки или -1

// подготавливает пустую таблицу заданий
void init_jobs(int interactive) {
    jobs = NULL;
    job_count = 0;
    job_capacity = 0;
    next_order = 1;

    if (interactive == 1) {
        shell_pid = getpid();
    } else {
        shell_pid = -1;
    }
}

// освобождает память всех заданий и таблицы
void free_jobs(void) {
    for (int i = 0; i < job_count; i++) {
        free(jobs[i].pids);
        free(jobs[i].command);
        free(jobs[i].states);
    }

    free(jobs);
    jobs = NULL;
    job_count = 0;
    job_capacity = 0;
    next_order = 1;
}

// ищет минимальный свободный номер задания
static int find_free_id(void) {
    int id = 1;

    while (1) {
        int used = 0;
        for (int i = 0; i < job_count; i++) {
            if (jobs[i].id == id) {
                used = 1;
                break;
            }
        }

        if (used == 0) {
            return id;
        }

        id++;
    }
}

// добавляет задание в тбалицу и возвращает его номер
int add_job(pid_t pgid, const pid_t *pids, int pid_count, JobState state, const char *command) {
    // увеличиваем массив заданий если место закончилось
    if (job_count >= job_capacity) {
        int new_capacity = 8;
        if (job_capacity > 0) {
            new_capacity = job_capacity * 2;
        }

        Job *new_jobs = realloc(jobs, (size_t)new_capacity * sizeof(*jobs));
        if (new_jobs == NULL) {
            perror("mysh: realloc");
            return -1;
        }

        jobs = new_jobs;
        job_capacity = new_capacity;
    }

    // сохраняем копию списка процессов этого задания
    pid_t *pids_copy = malloc((size_t)pid_count * sizeof(*pids_copy));
    if (pids_copy == NULL) {
        perror("mysh: malloc");
        return -1;
    }

    JobState *states_copy = malloc((size_t)pid_count * sizeof(*states_copy));
    if (states_copy == NULL) {
        perror("mysh: malloc");
        free(pids_copy);
        return -1;
    }

    for (int i = 0; i < pid_count; i++) {
        pids_copy[i] = pids[i];
        states_copy[i] = state;
    }

    // сохраняем копию текста команды для вывода в jobs, fg
    char *cmd_copy = strdup(command);
    if (cmd_copy == NULL) {
        perror("mysh: strdup");
        free(pids_copy);
        free(states_copy);
        return -1;
    }

    int id = find_free_id();

    Job *job = &jobs[job_count];
    job->id = id;
    job->pgid = pgid;
    job->pids = pids_copy;
    job->states = states_copy;
    job->pid_count = pid_count;
    job->alive_count = pid_count;
    job->last_status = 0;
    job->state = state;
    job->notified = 1; // начальное состояние уже вывели при запуске или остановке
    job->order = next_order++;
    job->command = cmd_copy;

    job_count++;
    return id;
}

// проверяет есть ли остановленные задания
int have_stopped_jobs(void) {
    for (int i = 0; i < job_count; i++) {
        if (jobs[i].state == JOB_STOPPED) {
            return 1;
        }
    }

    return 0;
}

// удаляет задание из таблицы по индексу
static void remove_job(int index) {
    free(jobs[index].pids);
    free(jobs[index].command);
    free(jobs[index].states);

    // сдвигаем оставшиеся задания влево
    for (int i = index; i < job_count - 1; i++) {
        jobs[i] = jobs[i + 1];
    }

    job_count--;
}

// ищет индекс задания которому принадлежит процесс pid
static int find_job_index_by_pid(pid_t pid) {
    for (int i = 0; i < job_count; i++) {
        for (int j = 0; j < jobs[i].pid_count; j++) {
            if (jobs[i].pids[j] == pid) {
                return i;
            }
        }
    }

    return -1;
}

// возвращает подпись для завершенного задания (Done, Killed, Terminated)
static const char *done_state_text(int last_status) {
    if (WIFSIGNALED(last_status)) {
        if (WTERMSIG(last_status) == SIGKILL) {
            return "Killed";
        }
        return "Terminated";
    }

    return "Done";
}

// обновляет состояние одного процесса и пересчитывает состояние всего задания
static void save_child_status(pid_t pid, int status) {
    int index = find_job_index_by_pid(pid);
    if (index == -1) {
        return;
    }

    Job *job = &jobs[index];

    // обновляем состояние конкретного процесса
    for (int i = 0; i < job->pid_count; i++) {
        if (job->pids[i] != pid) {
            continue;
        }

        if (WIFEXITED(status) || WIFSIGNALED(status)) {
            job->states[i] = JOB_DONE;
            // итоговый код задания берем у последнего процесса в конвейере
            if (i == job->pid_count - 1) {
                job->last_status = status;
            }
        } else if (WIFSTOPPED(status)) {
            job->states[i] = JOB_STOPPED;
        } else if (WIFCONTINUED(status)) {
            job->states[i] = JOB_RUNNING;
        }
        break;
    }

    // считаем сколько процессов работают и сколько всего еще живы
    int running = 0;
    int stopped = 0;
    for (int i = 0; i < job->pid_count; i++) {
        if (job->states[i] == JOB_RUNNING) {
            running++;
        } else if (job->states[i] == JOB_STOPPED) {
            stopped++;
        }
    }
    job->alive_count = running + stopped;

    JobState old_state = job->state;
    if (job->alive_count == 0) {
        job->state = JOB_DONE;
        job->notified = 0;
    } else if (running == 0) {
        job->state = JOB_STOPPED;
        if (old_state != JOB_STOPPED) {
            job->notified = 0;
            job->order = next_order++;
        }
    } else {
        job->state = JOB_RUNNING;
        if (old_state != JOB_RUNNING) {
            job->notified = 0;
            job->order = next_order++;
        }
    }
}

// собирает изменения статусов детей без ожидания
void update_jobs(void) {
    while (1) {
        int status;
        pid_t pid = waitpid(-1, &status, WNOHANG | WUNTRACED | WCONTINUED);

        if (pid == -1) {
            if (errno == EINTR) {
                continue;
            }

            if (errno != ECHILD) {
                perror("mysh: waitpid");
            }
            break;
        }

        if (pid == 0) {
            break;
        }

        save_child_status(pid, status);
    }
}

// печатает уведомления перед приглашением и удаляет завершиевся задания
void print_job_notifications(void) {
    int i = 0;
    while (i < job_count) {
        if (jobs[i].state == JOB_DONE) {
            const char *text = done_state_text(jobs[i].last_status);
            printf("[%d]   %-24s%s\n", jobs[i].id, text, jobs[i].command);
            fflush(stdout);
            remove_job(i);
            continue;
        }

        // выводим сообщение если задание остановилось в фоне
        if (jobs[i].state == JOB_STOPPED && jobs[i].notified == 0) {
            printf("[%d]+ %-24s%s\n", jobs[i].id, "Stopped", jobs[i].command);
            fflush(stdout);
            jobs[i].notified = 1;
        }

        i++;
    }
}

// находит индексы текущего(+) и предыдущего(-) заданий по order
static void find_job_marker(int *current_id, int *prev_id) {
    int curr = -1;
    int prev = -1;

    for (int i = 0; i < job_count; i++) {
        // если нашли более свежее задание, сдвигаем лидера на предыдущий
        if (curr == -1 || jobs[i].order > jobs[curr].order) {
            prev = curr;
            curr = i;
            // иначк проверяем подходит ли задание на второе место
        } else if (prev == -1 || jobs[i].order > jobs[prev].order) {
            prev = i;
        }
    }

    *current_id = curr;
    *prev_id = prev;
}

int run_jobs(char **arg) {
    if (arg[1] != NULL) {
        fprintf(stderr, "mysh: jobs: no argument expected\n");
        return 2;
    }

    update_jobs();

    int curr = -1;
    int prev = -1;
    find_job_marker(&curr, &prev);

    for (int i = 0; i < job_count; i++) {
        char marker = ' ';
        if (i == curr) {
            marker = '+';
        } else if (i == prev) {
            marker = '-';
        }

        const char *state_text = done_state_text(jobs[i].last_status);
        if (jobs[i].state == JOB_RUNNING) {
            state_text = "Running";
        } else if (jobs[i].state == JOB_STOPPED) {
            state_text = "Stopped";
        }

        if (printf("[%d]%c  %-24s%s\n", jobs[i].id, marker, state_text, jobs[i].command) < 0) {
            perror("mysh: jobs");
            return 1;
        }
    }

    if (fflush(stdout) == EOF || ferror(stdout)) {
        perror("mysh: jobs");
        return 1;
    }

    // убираем завершенные задания и помечаем показанные, чтобы не дублировать вывод
    int i = 0;
    while (i < job_count) {
        if (jobs[i].state == JOB_DONE) {
            remove_job(i);
            continue;
        }
        jobs[i].notified = 1;
        i++;
    }

    return 0;
}

// переводит строку из положительных цифр в число
static int read_positive_int(const char *text, int *value) {
    if (text == NULL || text[0] == '\0') {
        return 0;
    }

    int result = 0;
    for (int i = 0; text[i] != '\0'; i++) {
        if (text[i] < '0' || text[i] > '9') {
            return 0;
        }

        int digit = text[i] - '0';
        if (result > (INT_MAX - digit) / 10) {
            return 0;
        }

        result = result * 10 + digit;
    }

    if (result <= 0) {
        return 0;
    }

    *value = result;
    return 1;
}

// ищет индекс задания по спецификатору(%n, %+, %-)
static int find_job_index_by_spec(const char *spec) {
    int curr = -1;
    int prev = -1;
    find_job_marker(&curr, &prev);

    if (spec == NULL || strcmp(spec, "%+") == 0) {
        return curr;
    }

    if (strcmp(spec, "%-") == 0) {
        return prev;
    }

    if (spec[0] == '%') {
        int id = 0;
        if (read_positive_int(spec + 1, &id) == 0) {
            return -1;
        }

        for (int i = 0; i < job_count; i++) {
            if (jobs[i].id == id) {
                return i;
            }
        }
    }

    return -1;
}

// извлекает код возврата из статуса waitpid
static int get_job_exit_code(int status) {
    if (WIFEXITED(status)) {
        return WEXITSTATUS(status);
    }

    if (WIFSIGNALED(status)) {
        return 128 + WTERMSIG(status);
    }

    return 1;
}

// проверяет есть ли работающие задания
static int have_running_jobs(void) {
    for (int i = 0; i < job_count; i++) {
        if (jobs[i].state == JOB_RUNNING) {
            return 1;
        }
    }

    return 0;
}

int run_wait(char **arg) {
    if (arg[1] != NULL && arg[2] != NULL) {
        fprintf(stderr, "mysh: wait: too many arguments\n");
        return 2;
    }

    update_jobs();

    // без аргументов ждем завершения всех фоновых заданий(остановленные не ждем)
    if (arg[1] == NULL) {
        while (have_running_jobs() == 1) {
            int status;
            pid_t pid =
                waitpid(-1, &status, 0); // 0 вместо WNOHANG т.к. ждем завершения любого ребенка

            if (pid == -1) {
                if (errno == EINTR) {
                    continue;
                }

                if (errno != ECHILD) {
                    perror("mysh: waitpid");
                    return 1;
                }
                break;
            }

            save_child_status(pid, status);
        }

        return 0;
    }

    // ищем указанное задание по %n или по pid
    int index = -1;
    if (arg[1][0] == '%') {
        index = find_job_index_by_spec(arg[1]);
        if (index == -1) {
            fprintf(stderr, "mysh: wait: %s: no such job\n", arg[1]);
            return 127;
        }
    } else {
        int target_pid = 0;
        if (read_positive_int(arg[1], &target_pid) == 0) {
            fprintf(stderr, "mysh: wait: %s: invalid pid\n", arg[1]);
            return 2;
        }

        index = find_job_index_by_pid((pid_t)target_pid);
        if (index == -1) {
            fprintf(stderr, "mysh: wait: pid %d no such a child in this shell\n", target_pid);
            return 127;
        }
    }

    // запоминаем pgid чтобы не потерять в таблице после обновлений и собираем статусы
    // завершивсшихся фоновых детей
    pid_t watched_pgid = jobs[index].pgid;

    // ждем выбранное задание пока оно не перестанет быть JOB_RUNNING
    while (index != -1 && jobs[index].state == JOB_RUNNING) {
        int status;
        pid_t pid = waitpid(-1, &status, 0);

        if (pid == -1) {
            if (errno == EINTR) {
                continue;
            }

            if (errno != ECHILD) {
                perror("mysh: waitpid");
                return 1;
            }
            break;
        }

        save_child_status(pid, status);

        // заново находим индекс нужного задания по его рgid
        index = -1;
        for (int i = 0; i < job_count; i++) {
            if (jobs[i].pgid == watched_pgid) {
                index = i;
                break;
            }
        }
    }

    if (index == -1) {
        return 127;
    }

    // возвращаем код завершение и убираем из табллицы
    int exit_code = get_job_exit_code(jobs[index].last_status);
    if (jobs[index].state == JOB_DONE) {
        remove_job(index);
    }

    return exit_code;
}

// продолжает остановленное задание в фоне без передачи терминала
int run_bg(char **arg) {
    // управление заданиями работает только в интерактивной оболочке
    if (shell_pid == -1 || getpid() != shell_pid) {
        fprintf(stderr, "mysh: bg: can only run in interactive shell\n");
        return 1;
    }

    if (arg[1] != NULL && arg[2] != NULL) {
        fprintf(stderr, "mysh: bg: too many arguments\n");
        return 1;
    }

    update_jobs();

    // ищем задание по спецификатору или текущее если нет спецификатора
    int index = find_job_index_by_spec(arg[1]);
    if (index == -1 || jobs[index].state == JOB_DONE) {
        if (arg[1] == NULL) {
            fprintf(stderr, "mysh: bg: no current job\n");
        } else {
            fprintf(stderr, "mysh: bg: %s: no such job\n", arg[1]);
        }

        return 1;
    }

    if (jobs[index].state == JOB_RUNNING) {
        fprintf(stderr, "mysh: bg: job %d already in background\n", jobs[index].id);
        return 0;
    }

    // - перед jobs[index].pgid отправляет SIGCONT всей группе процессов
    if (kill(-jobs[index].pgid, SIGCONT) == -1) {
        perror("mysh: bg");
        return 1;
    }

    for (int i = 0; i < jobs[index].pid_count; i++) {
        if (jobs[index].states[i] == JOB_STOPPED) {
            jobs[index].states[i] = JOB_RUNNING;
        }
    }
    jobs[index].state = JOB_RUNNING;
    jobs[index].notified = 0;
    jobs[index].order = next_order++;

    if (printf("[%d]+ %s\n", jobs[index].id, jobs[index].command) < 0 || fflush(stdout) == EOF ||
        ferror(stdout)) {
        perror("mysh: bg");
        return 1;
    }

    return 0;
}

// переводит задание на передний план и ждет его завершения или остановки
int run_fg(char **arg) {
    // управление заданиями работает только в интерактивной оболочке
    if (shell_pid == -1 || getpid() != shell_pid) {
        fprintf(stderr, "mysh: fg: can only run in interactive shell\n");
        return 1;
    }

    if (arg[1] != NULL && arg[2] != NULL) {
        fprintf(stderr, "mysh: fg: too many arguments\n");
        return 1;
    }

    update_jobs();

    // ищем задание по спецификатору или текущее если нет спецификатора
    int index = find_job_index_by_spec(arg[1]);
    if (index == -1 || jobs[index].state == JOB_DONE) {
        if (arg[1] == NULL) {
            fprintf(stderr, "mysh: fg: no current job\n");
        } else {
            fprintf(stderr, "mysh: fg: %s: no such job\n", arg[1]);
        }

        return 1;
    }

    // перед ожиданием выводим текст запускаемого задания
    if (printf("%s\n", jobs[index].command) < 0 || fflush(stdout) == EOF || ferror(stdout)) {
        perror("mysh: fg");
        return 1;
    }

    pid_t target_pgid = jobs[index].pgid;

    // передаем терминал группе процессов задания
    if (tcsetpgrp(STDIN_FILENO, target_pgid) == -1) {
        perror("mysh: tcsetpgrp");
        return 1;
    }

    // продолжаем работу группы процессов
    if (kill(-target_pgid, SIGCONT) == -1) {
        perror("mysh: fg");
        if (tcsetpgrp(STDIN_FILENO, shell_pid) == -1) { // передаем терминал группе процессов
            perror("mysh: tcsetpgrp");
        }

        return 1;
    }

    for (int i = 0; i < jobs[index].pid_count; i++) {
        if (jobs[index].states[i] == JOB_STOPPED) {
            jobs[index].states[i] = JOB_RUNNING;
        }
    }
    jobs[index].state = JOB_RUNNING;
    jobs[index].notified = 0;
    jobs[index].order = next_order++;

    int stop_sig = SIGTSTP;

    // ждем пока задание не завершится или остановится
    while (index != -1 && jobs[index].state == JOB_RUNNING) {
        int status;
        pid_t pid = waitpid(-1, &status, WUNTRACED);

        if (pid == -1) {
            if (errno == EINTR) {
                continue;
            }
            if (errno != ECHILD) {
                perror("mysh: waitpid");
            }
            break;
        }

        save_child_status(pid, status);

        if (WIFSTOPPED(status) && find_job_index_by_pid(pid) == index) {
            stop_sig = WSTOPSIG(status);
        }

        // ищем актуальную позицию задания в массиве по его pgid
        index = -1;
        for (int i = 0; i < job_count; i++) {
            if (jobs[i].pgid == target_pgid) {
                index = i;
                break;
            }
        }
    }

    // возвращаем терминал оболочке
    if (tcsetpgrp(STDIN_FILENO, shell_pid) == -1) {
        perror("mysh: tcsetpgrp");
    }

    if (index == -1) {
        return 1;
    }

    if (jobs[index].state == JOB_STOPPED) {
        printf("\n[%d]+  %-24s%s\n", jobs[index].id, "Stopped", jobs[index].command);
        fflush(stdout);
        jobs[index].notified = 1;
        return 128 + stop_sig;
    }

    int exit_code = get_job_exit_code(jobs[index].last_status);
    if (jobs[index].state == JOB_DONE) {
        remove_job(index);
    }

    return exit_code;
}

// отправляет сигнал процессам или заданиям
int run_kill(char **arg) {
    if (arg[1] == NULL) {
        fprintf(stderr, "mysh: kill: missing arguments\n");
        return 1;
    }

    int sig = SIGTERM;
    int first_target = 1;

    // при -s: сигнал в arg[2], цели с arg[3]
    if (strcmp(arg[1], "-s") == 0) {
        if (arg[2] == NULL) {
            fprintf(stderr, "mysh: kill: missing signal after '-s'\n");
            return 1;
        }
        if (get_signal_number(arg[2], &sig) == 0) {
            fprintf(stderr, "mysh: kill: %s: invalid signal\n", arg[2]);
            return 1;
        }
        first_target = 3;

        // при -СИГНАЛ: сигнал в arg[1], цели с arg[2]
    } else if (arg[1][0] == '-' && arg[1][1] != '\0') {
        if (get_signal_number(arg[1] + 1, &sig) == 0) { // arg[1] + 1 пропускаем "-"
            fprintf(stderr, "mysh: kill: %s: invalid signal\n", arg[1]);
            return 1;
        }
        first_target = 2;
    }

    if (arg[first_target] == NULL) {
        fprintf(stderr, "mysh: kill: missing target\n");
        return 1;
    }

    // обновляем статусы фоновых задач
    update_jobs();

    // идем по целям и отправляем им сигнал
    int status = 0;
    for (int i = first_target; arg[i] != NULL; i++) {
        if (arg[i][0] == '%') {
            int index = find_job_index_by_spec(arg[i]);

            if (index == -1 || jobs[index].state == JOB_DONE) {
                fprintf(stderr, "mysh: kill: %s: no such job\n", arg[i]);
                status = 1;

                continue;
            }

            if (shell_pid != -1 && getpid() == shell_pid) {
                // в интерактивном режиме отправляем сигнал всей группе
                if (kill(-jobs[index].pgid, sig) == -1) {
                    perror("mysh: kill");
                    status = 1;
                }
                // в неинтерактивном отдельной группы нет, отправляем по pid процессов
            } else {
                for (int j = 0; j < jobs[index].pid_count; j++) {
                    if (kill(jobs[index].pids[j], sig) == -1) {
                        perror("mysh: kill");
                        status = 1;
                    }
                }
            }

            // цель без % считаем pid-ом процесса
        } else {
            int pid = 0;

            if (read_positive_int(arg[i], &pid) == 0) {
                fprintf(stderr, "mysh: kill: %s: invalid pid\n", arg[i]);
                status = 1;

                continue;
            }

            if (kill((pid_t)pid, sig) == -1) {
                perror("mysh: kill");
                status = 1;
            }
        }
    }

    return status;
}

// удаляет задание и таблицы, но оставляет его работать
int run_disown(char **arg) {
    if (arg[1] != NULL && arg[2] != NULL) {
        fprintf(stderr, "mysh: disown: too many arguments\n");
        return 1;
    }

    update_jobs();

    // ищем задание по спецификатору или текущее если аргумента нет
    int index = find_job_index_by_spec(arg[1]);
    if (index == -1 || jobs[index].state == JOB_DONE) {
        if (arg[1] == NULL) {
            fprintf(stderr, "mysh: disown: no current job\n");
        } else {
            fprintf(stderr, "mysh: disown: %s: no such job\n", arg[1]);
        }

        return 1;
    }

    // убираем запис из таблицы
    remove_job(index);

    return 0;
}

// при выходе из интерактивной оболочки посылает SIGHUP всем заданиям которые != DONE
void send_sighup(void) {
    update_jobs();

    for (int i = 0; i < job_count; i++) {
        if (jobs[i].state == JOB_DONE) {
            continue;
        }

        // отправляем SIGHUP всем заданиям которые != DONE
        if (kill(-jobs[i].pgid, SIGHUP) == -1 && errno != ESRCH) {
            perror("mysh: kill");
        }

        // будим остановленные задания(которые уже получили SIGHUP)
        if (jobs[i].state == JOB_STOPPED) {
            if (kill(-jobs[i].pgid, SIGCONT) == -1 && errno != ESRCH) {
                perror("mysh: kill");
            }
        }
    }
}