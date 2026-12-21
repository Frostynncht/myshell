// лексический разбор строки с учетом кавычек и переносов

#ifndef LEXER_H
#define LEXER_H

#include <stddef.h>

typedef enum {
    TOKEN_WORD,       // слово
    TOKEN_PIPE,       // |
    TOKEN_PIPE_ALL,   // |&
    TOKEN_OR,         // ||
    TOKEN_AMPERSAND,  // &
    TOKEN_AND,        // &&
    TOKEN_SEMICOLON,  // ;
    TOKEN_NEWLINE,    // \n
    TOKEN_LPAREN,     // (
    TOKEN_RPAREN,     // )
    TOKEN_RDWR,       // <>
    TOKEN_INPUT,      // <
    TOKEN_OUTPUT,     // >
    TOKEN_APPEND,     // >>
    TOKEN_OUTPUT_ALL, // &>
    TOKEN_APPEND_ALL, // &>>
    TOKEN_END         // конец массива
} TokenType;

typedef struct {
    TokenType type;
    char *text;
    int quoted; // 1 если в слове были кавычки или '\'
} Token;

// состояние строки перед чтением продолжения
typedef enum {
    LINE_READY,   // закончить чтение
    LINE_SLASH,   // продолжить чтение после '\'
    LINE_QUOTE,   // незакрытая кавычка(продолжить чтение)
    LINE_CONTINUE // незакрытая скобка или оператор |, |&, &&, ||
} LineState;

// получает состояние строки перед чтением продолжения
LineState get_line_state(const char *line);

// возвращает массив токенов
Token *split_line(const char *line);

// освобождает память(массив токенов)
void free_tokens(Token *tokens);

// выводит токены для проверки лексера
void print_tokens(const Token *tokens);

#endif