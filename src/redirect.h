// работа с файловыми дескрипторами и перенаправлениями ввода-вывода

#ifndef REDIRECT_H
#define REDIRECT_H

#include "lexer.h"
#include "ast.h"

// закрывает дескриптор с проверкой ошибки
int close_fd(int fd);

// повторяет dup2 при прерывании сигналом
int copy_fd(int fd, int target);

// сохраняет копию дескриптора через dup с повтором при EINTR
int save_fd(int fd);

// открывает файл и применяет перенаправление
int set_redirect(TokenType type, const char *file_name);

// применяет весь список перенаправлений
int run_redirect(const Redirection *redirection);

#endif