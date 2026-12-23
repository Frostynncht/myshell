// структуры и функции работы с деревом команд (AST)

#ifndef AST_H
#define AST_H

#include <stddef.h>
#include "lexer.h"

typedef enum {
    NODE_SIMPLE,     // простая команда
    NODE_SUBSHELL,   // команда внутри скобок ()
    NODE_PIPE,       // |
    NODE_PIPE_ALL,   // |&
    NODE_AND,        // &&
    NODE_OR,         // ||
    NODE_SEQUENCE,   // ; (последовательное выполние)
    NODE_BACKGROUND, // & (выполнение левой части в фоне)
    NODE_TIME,       // time конвейер
    NODE_NOT,        // ! конвейер
    NODE_GROUP       // группа команд { список; }
} NodeType;

// перенаправление и указатель на следующее
typedef struct Redirection {
    TokenType type;
    char *file_name;
    struct Redirection *next;
} Redirection;

// узел дерева команд
typedef struct Node {
    NodeType type;
    Redirection *redirects;

    union {
        struct {
            char **arg;
            size_t arg_count;
        } simple;

        struct {
            struct Node *left;
            struct Node *right;
        } op;
    };
} Node;

// выделяет память и создает пустой узел выбранного типа
Node *create_node(NodeType type);

// освобождает узел и его поддерево
void free_tree(Node *node);

// выводит дерево(для проверки парсера)
void print_tree(const Node *node, int level);

// собирает текст команды из узла дерева
char *node_to_str(const Node *node);

#endif