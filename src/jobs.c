#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <errno.h>
#include "jobs.h"

typedef struct {
    int id; // номер задания
    pid_t pgid; // идентификатор группы процессов
    pid_t *pids; // все процессы задания
    int pid_count;
    int alive_count; // сколько процессов еще не завершилось
    int last_status; // статус последнего процесса
    JobState state;
    int notified; // выводилось ли сообщение о новом состоянии
    int order; // порядок актуальности
    char *command; // текст команды для вывода в jobs и fg
} Job;

static Job *jobs = NULL;
static int job_count = 0;
static int job_capacity = 0;
static int next_order = 1;

// подготавливает пустую таблицу заданий
void init_jobs(void) {
    jobs = NULL;
    job_count = 0;
    job_capacity = 0;
    next_order = 1;
}

// освобождает память всех заданий и таблицы
void free_jobs(void) {
    for (int i = 0; i < job_count; i++) {
        free(jobs[i].pids);
        free(jobs[i].command);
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
                used =  1;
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

    for (int i = 0; i < pid_count; i++) {
        pids_copy[i] = pids[i];
    }

    // сохраняем копию текста команды для вывода в jobs, fg
    char *cmd_copy = strdup(command);
    if (cmd_copy == NULL) {
        perror("mysh: strdup");
        free(pids_copy);
        return -1;
    }

    int id = find_free_id();

    Job *job = &jobs[job_count];
    job->id = id;
    job->pgid = pgid;
    job->pids = pids_copy;
    job->pid_count = pid_count;
    job->alive_count = pid_count;
    job->last_status = 0;
    job->state = state;
    job->notified = 0;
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

        int index = find_job_index_by_pid(pid);
        if (index == -1) {
            continue;
        }

        Job *job = &jobs[index];

        if (WIFEXITED(status) || WIFSIGNALED(status)) {
            // итоговый код задания берем у последнего процесса  в конвейере
            if (job->pid_count > 0 && job->pids[job->pid_count - 1] == pid) {
                job->last_status = status;
            }

            if (job->alive_count > 0) {
                job->alive_count--;
            }

            // задание завершено если завершены его процессы
            if (job->alive_count == 0) {
                job->state = JOB_DONE;
                job->notified = 0;
            }
        } else if (WIFSTOPPED(status)) {
            job->state = JOB_STOPPED;
            job->notified = 0;
            job->order = next_order++;
        } else if (WIFCONTINUED(status)) {
            // процесс продолжится в фоне(для bg
            job->state = JOB_RUNNING;
            job->notified = 0;
            job->order = next_order++;
        }
    }
}

// печатает уведомления перед приглашением и удаляет завершиевся задания
void print_job_notifications(void) {
    int i = 0;
    while (i < job_count) {
        if (jobs[i].state == JOB_DONE) {
            printf("[%d]   %-24s%s\n", jobs[i].id, "Done", jobs[i].command);
            fflush(stdout);
            remove_job(i);
            continue;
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

        const char *state_text = "Done";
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

    return 0;
}