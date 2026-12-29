// редактирование строки в raw mode через termios

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>
#include <errno.h>
#include "terminal.h"
#include <sys/stat.h>
#include "input.h"
#include "tab.h"
#include <poll.h>
#include "history.h"

typedef enum {
    KEY_ERROR = -2,
    KEY_EOF = -1, // закрыт поток ввода
    KEY_UNKNOWN = 256,
    KEY_CTRL_C,   // \x03       ctrl+c
    KEY_CTRL_D,   // \x04       ctrl+d
    KEY_CTRL_K,   // \x0b       ctrl+k
    KEY_CTRL_L,   // \x0c       ctrl+l
    KEY_CTRL_R,   // \x12       ctrl+r
    KEY_CTRL_U,   // \x15       ctrl+u
    KEY_CTRL_W,   // \x17       ctrl+w
    KEY_ESC,      // одиночный Esc
    KEY_HOME,     // Home       ctrl+a
    KEY_END,      // End        ctrl+e
    KEY_DELETE,   // \x1b[3~
    KEY_UP,       // \x1b[A
    KEY_DOWN,     // \x1b[B
    KEY_LEFT,     // \x1b[D
    KEY_RIGHT,    // \x1b[C
    KEY_BACKSPACE // \b или \x7f
} InputKey;

// читает 1 байт с повтором при EINTR (1 - норм, 0 - EOF, -1 - ошибка)
static int read_byte(unsigned char *ch) {
    while (1) {
        ssize_t byte_read = read(STDIN_FILENO, ch, 1);
        if (byte_read == -1) {
            if (errno == EINTR) {
                continue;
            }

            return -1;
        }

        if (byte_read == 0) {
            return 0;
        }

        return 1;
    }
}

// включает raw mode и сохраняет исходные настройки в old_mode
static int terminal_init(struct termios *old_mode) {
    if (tcgetattr(STDIN_FILENO, old_mode) == -1) {
        perror("mysh: tcgetattr");
        return 0;
    }

    struct termios mode = *old_mode;
    mode.c_lflag &= (tcflag_t) ~(ICANON | ECHO |
                                 ISIG); // выключаем построчный ввод, автопечать и сигналы ctrl+c/z
    mode.c_cc[VMIN] = 1;                // ждем минимум 1 байт для чтения
    mode.c_cc[VTIME] = 0;               // без времени ожидания(ждем только одно нажатие)

    // применяем новые настройки к терминалу прямо сейчас
    if (tcsetattr(STDIN_FILENO, TCSANOW, &mode) == -1) {
        perror("mysh: tcsetattr");
        return 0;
    }

    return 1;
}

// возвращает терминалу исходные настройки из old_mode
static int terminal_restore(const struct termios *old_mode) {
    if (tcsetattr(STDIN_FILENO, TCSANOW, old_mode) == -1) {
        perror("mysh: tcsetattr");
        return 0;
    }

    return 1;
}

// проверяет придет ли еще байт после Esc (1 - да)
static int wait_next_byte(int timeout_ms) {
    struct pollfd input;
    input.fd = STDIN_FILENO;
    input.events = POLLIN;
    input.revents = 0;

    int res = poll(&input, 1, timeout_ms);
    while (res == -1 && errno == EINTR) {
        res = poll(&input, 1, timeout_ms);
    }

    if (res > 0) {
        return 1;
    }

    return 0;
}

// читает одну клавишу
static int terminal_input(void) {
    unsigned char ch = 0;
    int result = read_byte(&ch);

    if (result == -1) {
        perror("mysh: read");
        return KEY_ERROR;
    }
    if (result == 0) {
        return KEY_EOF;
    }
    if (ch == '\x01') {
        return KEY_HOME;
    }
    if (ch == '\x03') {
        return KEY_CTRL_C;
    }
    if (ch == '\x04') {
        return KEY_CTRL_D;
    }
    if (ch == '\x05') {
        return KEY_END;
    }
    if (ch == '\x0b') {
        return KEY_CTRL_K;
    }
    if (ch == '\x0c') {
        return KEY_CTRL_L;
    }
    if (ch == '\x12') {
        return KEY_CTRL_R;
    }
    if (ch == '\x15') {
        return KEY_CTRL_U;
    }
    if (ch == '\x17') {
        return KEY_CTRL_W;
    }
    if (ch == '\x7f' || ch == '\b') {
        return KEY_BACKSPACE;
    }
    if (ch != '\x1b') {
        return ch;
    }

    // если после Esc ничего нет тонажали просто Esc
    if (wait_next_byte(30) == 0) {
        return KEY_ESC;
    }
    // если пришел ESC(\x1b) то читаем еще 2 байта(чтобы распознать стрелки)
    unsigned char seq[2];
    if (read_byte(&seq[0]) != 1 || read_byte(&seq[1]) != 1) {
        return KEY_UNKNOWN;
    }

    if (seq[0] == '[') {
        if (seq[1] == 'A') {
            return KEY_UP;
        }
        if (seq[1] == 'B') {
            return KEY_DOWN;
        }
        if (seq[1] == 'D') {
            return KEY_LEFT;
        }
        if (seq[1] == 'C') {
            return KEY_RIGHT;
        }
        if (seq[1] == 'H') {
            return KEY_HOME;
        }
        if (seq[1] == 'F') {
            return KEY_END;
        }
        if (seq[1] >= '0' && seq[1] <= '9') {
            // после ESC + [ + цифра - выбрасываем последующие байты
            unsigned char tail = 0;
            while (read_byte(&tail) == 1 && tail != '~') {
            }
            if (seq[1] == '3') {
                return KEY_DELETE;
            }
            if (seq[1] == '1' || seq[1] == '7') {
                return KEY_HOME;
            }
            if (seq[1] == '4' || seq[1] == '8') {
                return KEY_END;
            }
        }
    } else if (seq[0] == 'O') {
        if (seq[1] == 'H') {
            return KEY_HOME;
        }
        if (seq[1] == 'F') {
            return KEY_END;
        }
    }

    return KEY_UNKNOWN;
}

// вставляет кусок текста в позицию курсора и обновляет экран
static int insert_text(char **buf, size_t *len, size_t *cap, size_t *pos, const char *text,
                       size_t text_len) {
    if (text_len == 0) {
        return 1;
    }

    while (*len + text_len + 1 > *cap) {
        size_t new_cap = *cap * 2;
        char *new_buf = realloc(*buf, new_cap);
        if (new_buf == NULL) {
            perror("mysh: realloc");
            return 0;
        }
        *buf = new_buf;
        *cap = new_cap;
    }

    // сдвигаем хвост вправо и вставляем текст на место курсора
    memmove(*buf + *pos + text_len, *buf + *pos, *len - *pos);
    memcpy(*buf + *pos, text, text_len);
    *pos += text_len;
    *len += text_len;

    // печатаем вставленный текст и все что было справа
    fwrite(*buf + *pos - text_len, 1, *len - *pos + text_len, stderr);
    if (*len > *pos) {
        fprintf(stderr, "\x1b[%zuD", *len - *pos);
    }

    return 1;
}

// заново печатает приглашение и строку ввода с курсором на нужном месте
static void redraw_line(int new_line, const char *buf, size_t len, size_t pos) {
    if (new_line == 0) {
        print_prompt();
    } else {
        fprintf(stderr, "> ");
    }

    fwrite(buf, 1, len, stderr);
    if (len > pos) {
        fprintf(stderr, "\x1b[%zuD", len - pos);
    }
}

// обрабатывает Tab: дописывает слово или печатает список вариантов
static int run_tab(char **buf, size_t *len, size_t *cap, size_t *pos, int new_line, int *last_tab) {
    (*buf)[*len] = '\0';

    size_t word_start = 0;
    int is_cmd = 0;
    TabList list;
    tab_find(*buf, *pos, &word_start, &is_cmd, &list);

    if (list.count == 0) {
        *last_tab = 0;
        free_tab_list(&list);
        return 1;
    }

    size_t word_len = *pos - word_start;

    // если один вариант то дописываем его и ставим / (если папка) или пробел
    if (list.count == 1) {
        const char *match = list.found[0];
        size_t match_len = strlen(match);
        int ok = insert_text(buf, len, cap, pos, match + word_len, match_len - word_len);

        char end_char = ' ';
        struct stat info;
        if (is_cmd == 0 && stat(match, &info) == 0 && S_ISDIR(info.st_mode)) {
            end_char = '/';
        }
        if (ok == 1) {
            ok = insert_text(buf, len, cap, pos, &end_char, 1);
        }

        *last_tab = 0;
        free_tab_list(&list);
        return ok;
    }

    // если вариантов несколько то ищем длину общего начала
    const char *first = list.found[0];
    const char *last = list.found[list.count - 1];
    size_t common = 0;
    while (first[common] != '\0' && first[common] == last[common]) {
        common++;
    }

    if (common > word_len) {
        if (insert_text(buf, len, cap, pos, first + word_len, common - word_len) == 0) {
            free_tab_list(&list);
            return 0;
        }
        *last_tab = 1;
    } else if (*last_tab == 1) {
        // если повторный Tab то выводим варианты и перерисовываем приглашение со строкой
        fprintf(stderr, "\n");
        for (int i = 0; i < list.count; i++) {
            const char *name = list.found[i];
            const char *slash = strrchr(name, '/');
            if (slash != NULL) {
                name = slash + 1;
            }
            if (i > 0) {
                fprintf(stderr, "  ");
            }
            fprintf(stderr, "%s", name);
        }
        fprintf(stderr, "\n");
        redraw_line(new_line, *buf, *len, *pos);
        *last_tab = 0;
    } else {
        *last_tab = 1;
    }

    free_tab_list(&list);
    return 1;
}

// заменяет текущую строку ввода на text и обновляет экран
static int replace_line(char **buf, size_t *len, size_t *cap, size_t *pos, const char *text) {
    size_t new_len = strlen(text);
    while (new_len + 1 > *cap) {
        size_t new_cap = *cap * 2;
        char *new_buf = realloc(*buf, new_cap);
        if (new_buf == NULL) {
            perror("mysh: realloc");
            return 0;
        }
        *buf = new_buf;
        *cap = new_cap;
    }

    // сдвигаем курсор в начало строки ввода
    if (*pos > 0) {
        fprintf(stderr, "\x1b[%zuD", *pos);
    }

    memcpy(*buf, text, new_len);
    *len = new_len;
    *pos = new_len;

    // печатаем новую строку и стираем старый хвост справа
    fwrite(*buf, 1, *len, stderr);
    fprintf(stderr, "\x1b[K");
    return 1;
}

// копирует строку text в буфер buf без вывода на экран
static int copy_to_buf(char **buf, size_t *len, size_t *cap, size_t *pos, const char *text) {
    size_t new_len = strlen(text);
    while (new_len + 1 > *cap) {
        size_t new_cap = *cap * 2;
        char *new_buf = realloc(*buf, new_cap);
        if (new_buf == NULL) {
            perror("mysh: realloc");
            return 0;
        }
        *buf = new_buf;
        *cap = new_cap;
    }

    memcpy(*buf, text, new_len);
    *len = new_len;
    *pos = new_len;
    return 1;
}

// ищет text в истории от индекса start вниз до 0
static int find_in_history(const char *text, int start) {
    if (start >= history_size()) {
        start = history_size() - 1;
    }

    for (int i = start; i >= 0; i--) {
        const char *entry = history_get(i);
        if (entry != NULL && strstr(entry, text) != NULL) {
            return i;
        }
    }

    return -1;
}

// поиск по истории (ctrl+r): 2 - выполнить 1 - редактировать 0 - ошибка
static int run_search(char **buf, size_t *len, size_t *cap, size_t *pos, int new_line) {
    char text[128];
    size_t text_len = 0;
    text[0] = '\0';

    int match = history_size() - 1;
    if (match < 0) {
        match = -1;
    }

    while (1) {
        const char *found = "";
        if (match != -1) {
            found = history_get(match);
        }

        // стираем текущую строку и рисуем строку поиска
        fprintf(stderr, "\r\x1b[K(reverse-i-search)'%s': %s", text, found);
        if (fflush(stderr) == EOF) {
            perror("mysh: fflush");
            return 0;
        }

        int key = terminal_input();
        if (key == KEY_ERROR || key == KEY_EOF) {
            fprintf(stderr, "\r\x1b[K");
            redraw_line(new_line, *buf, *len, *pos);
            return 0;
        }

        // ctrl+c отменяет поиск и возвращает старую строку
        if (key == KEY_CTRL_C) {
            fprintf(stderr, "\r\x1b[K");
            redraw_line(new_line, *buf, *len, *pos);
            return 1;
        }

        // enter, esc и стрелки завершают поиск и берут найденную строку
        if (key == '\n' || key == '\r' || key == KEY_ESC || key == KEY_LEFT || key == KEY_RIGHT ||
            key == KEY_UP || key == KEY_DOWN) {
            if (match != -1) {
                if (copy_to_buf(buf, len, cap, pos, history_get(match)) == 0) {
                    return 0;
                }
            } else if (text_len > 0) {
                *len = 0;
                *pos = 0;
            }

            fprintf(stderr, "\r\x1b[K");
            redraw_line(new_line, *buf, *len, *pos);
            if (key == '\n' || key == '\r') {
                fprintf(stderr, "\n");
                return 2;
            }
            return 1;
        }

        // еще один ctrl+r ищет более раннее совпадение
        if (key == KEY_CTRL_R) {
            if (match > 0) {
                int next = find_in_history(text, match - 1);
                if (next != -1) {
                    match = next;
                }
            }
            continue;
        }

        // backspace удаляет последнюю букву запроса и ищет заново с конца
        if (key == KEY_BACKSPACE) {
            if (text_len > 0) {
                text_len--;
                text[text_len] = '\0';
                match = find_in_history(text, history_size() - 1);
            }
            continue;
        }

        // обычная буква дописывается в запрос
        if (key >= 32 && key <= 126 && text_len + 1 < sizeof(text)) {
            text[text_len] = (char)key;
            text_len++;
            text[text_len] = '\0';

            int start = match;
            if (start == -1) {
                start = history_size() - 1;
            }
            match = find_in_history(text, start);
        }
    }
}

// читает одну строку в raw mode с поддержкой стрелок и backspace
char *terminal_getline(int new_line, EditStatus *status) {
    *status = EDIT_ERROR;

    // сохраняем старые настройки и включаем raw mode
    struct termios old_mode;
    if (terminal_init(&old_mode) == 0) {
        return NULL;
    }

    size_t capacity = 64;
    size_t len = 0;      // cколько символов сейчас в строке
    size_t position = 0; // позиция где сейчас стоит курсор
    char *buf = malloc(capacity);
    if (buf == NULL) {
        perror("mysh: malloc");
        terminal_restore(&old_mode);
        return NULL;
    }

    int running = 1;
    int last_tab = 0;              // было ли нажатие Tab предыдущим
    int hist_pos = history_size(); // текущая позиция в истории
    char *old_line = NULL;         // то что вводили до стрелки вверх
    while (running == 1) {
        // читаем 1 клавишу
        int key = terminal_input();
        if (key != '\t') {
            last_tab = 0;
        }

        switch (key) {
        case KEY_ERROR:
            *status = EDIT_ERROR;
            running = 0;
            break;

        case KEY_EOF:
            if (len > 0) {
                *status = EDIT_OK;
            } else {
                *status = EDIT_EOF;
            }

            running = 0;
            break;

        case KEY_CTRL_D:
            // ctrl+d завершает ввод если строка пустая
            if (len == 0) {
                *status = EDIT_EOF;
                running = 0;
            }

            break;

        case KEY_CTRL_C:
            fprintf(stderr, "^C\n");
            *status = EDIT_CANCEL;
            running = 0;
            break;

        case '\n':
        case '\r':
            fprintf(stderr, "\n");
            *status = EDIT_OK;
            running = 0;
            break;

        case '\t':
            if (run_tab(&buf, &len, &capacity, &position, new_line, &last_tab) == 0) {
                *status = EDIT_ERROR;
                running = 0;
            }
            break;

        case KEY_UP:
            if (hist_pos > 0) {
                // запоминаем то что вводили перед первым уходом в историю
                if (hist_pos == history_size()) {
                    free(old_line);
                    old_line = strndup(buf, len);
                    if (old_line == NULL) {
                        perror("mysh: strndup");
                        *status = EDIT_ERROR;
                        running = 0;
                        break;
                    }
                }

                hist_pos--;
                const char *entry = history_get(hist_pos);
                if (entry != NULL && replace_line(&buf, &len, &capacity, &position, entry) == 0) {
                    *status = EDIT_ERROR;
                    running = 0;
                }
            }
            break;

        case KEY_DOWN:
            if (hist_pos < history_size()) {
                hist_pos++;
                const char *next = "";
                if (hist_pos < history_size()) {
                    next = history_get(hist_pos);
                } else if (old_line != NULL) {
                    next = old_line;
                }

                if (next != NULL && replace_line(&buf, &len, &capacity, &position, next) == 0) {
                    *status = EDIT_ERROR;
                    running = 0;
                }
            }
            break;

        case KEY_LEFT:
            if (position > 0) {
                position--;
                fprintf(stderr, "\x1b[D"); // двигаем курсор влево на 1
            }

            break;

        case KEY_RIGHT:
            if (position < len) {
                position++;
                fprintf(stderr, "\x1b[C"); // двигаем курсор вправо на 1
            }

            break;

        case KEY_BACKSPACE:
            if (position > 0) {
                // сдвигаем хвост влево на 1 перекрывая удаляемый символ
                memmove(buf + position - 1, buf + position, len - position);
                position--;
                len--;

                fprintf(stderr, "\x1b[D");
                // печатаем на экран len - position элементов с позиции buf + position размером 1
                // потоком stderr
                fwrite(buf + position, 1, len - position, stderr);
                fprintf(stderr, "\x1b[K"); // стираем лишний старый символ в конце

                if (len > position) {
                    fprintf(stderr, "\x1b[%zuD", len - position);
                }
            }

            break;

        case KEY_HOME:
            // двигаем курсор в начало строки
            if (position > 0) {
                fprintf(stderr, "\x1b[%zuD", position);
                position = 0;
            }
            break;

        case KEY_END:
            // двигаем курсор в конец строки
            if (position < len) {
                fprintf(stderr, "\x1b[%zuC", len - position);
                position = len;
            }
            break;

        case KEY_DELETE:
            // удаляем символ под курсором
            if (position < len) {
                memmove(buf + position, buf + position + 1, len - position - 1);
                len--;

                fwrite(buf + position, 1, len - position, stderr);
                fprintf(stderr, "\x1b[K"); // стираем лишний старый символ в конце
                if (len > position) {
                    fprintf(stderr, "\x1b[%zuD", len - position);
                }
            }
            break;

        case KEY_CTRL_K:
            // удаляем все справа от курсора
            if (position < len) {
                len = position;
                fprintf(stderr, "\x1b[K");
            }
            break;

        case KEY_CTRL_U:
            // удаляем все слева от курсора
            if (position > 0) {
                fprintf(stderr, "\x1b[%zuD", position);
                memmove(buf, buf + position, len - position);
                len -= position;
                position = 0;

                fwrite(buf, 1, len, stderr);
                fprintf(stderr, "\x1b[K");
                if (len > 0) {
                    fprintf(stderr, "\x1b[%zuD", len);
                }
            }
            break;

        case KEY_CTRL_W:
            // удаляем слово слева от курсора
            if (position > 0) {
                size_t old_pos = position;
                // пропускаем пробелы перед курсором
                while (position > 0 && buf[position - 1] == ' ') {
                    position--;
                }
                // идем до начала слова
                while (position > 0 && buf[position - 1] != ' ') {
                    position--;
                }

                size_t deleted = old_pos - position;
                fprintf(stderr, "\x1b[%zuD", deleted);
                memmove(buf + position, buf + old_pos, len - old_pos);
                len -= deleted;

                fwrite(buf + position, 1, len - position, stderr);
                fprintf(stderr, "\x1b[K");
                if (len > position) {
                    fprintf(stderr, "\x1b[%zuD", len - position);
                }
            }
            break;

        case KEY_CTRL_L:
            // очищаем экран и печатаем строку заново
            fprintf(stderr, "\x1b[2J\x1b[H");
            redraw_line(new_line, buf, len, position);
            break;

        case KEY_CTRL_R: {
            int search_res = run_search(&buf, &len, &capacity, &position, new_line);
            if (search_res == 0) {
                *status = EDIT_ERROR;
                running = 0;
            } else if (search_res == 2) {
                *status = EDIT_OK;
                running = 0;
            } else {
                hist_pos = history_size();
            }
            break;
        }
        default:
            // принимаем только обычные символы
            if (key >= 32 && key <= 126) {
                if (len + 1 >= capacity) {
                    capacity *= 2;
                    char *new_buf = realloc(buf, capacity);
                    if (new_buf == NULL) {
                        perror("mysh: realloc");
                        *status = EDIT_ERROR;
                        running = 0;
                        break;
                    }

                    buf = new_buf;
                }

                // сдвигаем хвост право и ставим новый символ на освободившуюся позицию
                memmove(buf + position + 1, buf + position, len - position);
                buf[position] = (char)key;
                position++;
                len++;

                // печатаем новую букву и все что было справо от нее
                fwrite(buf + position - 1, 1, len - position + 1, stderr);

                // возвращаем курсор на место после fwrite
                if (len > position) {
                    fprintf(stderr, "\x1b[%zuD", len - position);
                }
            }

            break;
        }

        // сразу выводим изменения на экран
        if (*status != EDIT_ERROR && fflush(stderr) == EOF) {
            perror("mysh: fflush");
            *status = EDIT_ERROR;
            running = 0;
        }
    }

    free(old_line);

    // возвращаем терминал в базовым настройкам
    if (terminal_restore(&old_mode) == 0) {
        *status = EDIT_ERROR;
    }

    // если было ctrl+c или EOF или ошибка то очищаем буфер и возвращем NULL
    if (*status != EDIT_OK) {
        free(buf);
        return NULL;
    }

    buf[len] = '\0';

    return buf;
}