// редактирование строки в raw mode через termios

#ifndef TERMINAL_H
#define TERMINAL_H

// результат чтения одной строуи в raw mode
typedef enum { EDIT_OK, EDIT_EOF, EDIT_CANCEL, EDIT_ERROR } EditStatus;

// читает строку с терминала в raw mode с поддержкой стрелок и backspace
char *terminal_getline(int new_line, EditStatus *status);

#endif