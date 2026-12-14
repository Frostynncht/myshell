#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>
#include <errno.h>
#include "terminal.h"

typedef enum {
    KEY_ERROR = -2,
    KEY_EOF = -1, // закрыт поток ввода
    KEY_UNKNOWN = 256,
    KEY_CTRL_C, // \x03       ctrl+c     
    KEY_CTRL_D, // \x04       ctrl+d     
    KEY_LEFT, // \x1b[D
    KEY_RIGHT, // \x1b[C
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
    if (tcgetattr(STDIN_FILENO, old_mode) ==  -1) {
        perror("mysh: tcgetattr");
        return 0;
    }

    struct termios mode = *old_mode;
    mode.c_lflag &= (tcflag_t)~(ICANON | ECHO | ISIG); // выключаем построчный ввод, автопечать и сигналы ctrl+c/z
    mode.c_cc[VMIN] = 1; // ждем минимум 1 байт для чтения
    mode.c_cc[VTIME] = 0; // без времени ожидания(ждем только одно нажатие)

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
    if (ch == '\x03') {
        return KEY_CTRL_C;
    }
    if (ch == '\x04') {
        return KEY_CTRL_D;
    }
    if (ch == '\x7f' || ch == '\b') {
        return KEY_BACKSPACE;
    }
    if (ch != '\x1b') {
        return ch;
    }

    // если пришел ESC(\x1b) то читаем еще 2 байта(чтобы распознать стрелки)
    unsigned char seq[2];
    if (read_byte(&seq[0]) != 1 || read_byte(&seq[1]) != 1) {
        return KEY_UNKNOWN;
    }

    if (seq[0] == '[') {
        if (seq[1] == 'D') {
            return KEY_LEFT;
        }
        if (seq[1] == 'C') {
            return KEY_RIGHT;
        }
        if (seq[1] >= '0' && seq[1] <= '9') {
            // после ESC + [ + цифра - выбрасываем последующие байты
            unsigned char tail = 0;
            while(read_byte(&tail) == 1 && tail != '~') {}
        }
    }

    return KEY_UNKNOWN;
}

// читает одну строку в raw mode с поддержкой стрелок и backspace
char *terminal_getline(EditStatus *status) {
    *status = EDIT_ERROR;

    // сохраняем старые настройки и включаем raw mode
    struct termios old_mode;
    if (terminal_init(&old_mode) == 0) {
        return NULL;
    }

    size_t capacity = 64;
    size_t len = 0; // cколько символов сейчас в строке
    size_t position = 0; // позиция где сейчас стоит курсор
    char *buf = malloc(capacity);
    if (buf == NULL) {
        perror("mysh: malloc");
        terminal_restore(&old_mode);
        return NULL;
    }

    int running = 1;
    while (running == 1) {
        // читаем 1 клавишу
        int key = terminal_input();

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
                    // печатаем на экран len - position элементов с позиции buf + position размером 1 потоком stderr
                    fwrite(buf + position, 1, len - position, stderr);
                    fprintf(stderr, "\x1b[K"); // стираем лишний старый символ в конце

                    if (len > position) {
                        fprintf(stderr, "\x1b[%zuD", len - position);
                    }
                }

                break;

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