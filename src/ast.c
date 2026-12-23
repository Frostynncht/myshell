// структуры и функции работы с деревом команд (AST)

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ast.h"

Node *create_node(NodeType type) {
    Node *node = malloc(sizeof(Node));

    if (node == NULL) {
        perror("mysh: malloc");
        exit(1);
    }

    node->type = type;
    node->redirects = NULL;

    if (type == NODE_SIMPLE) {
        node->simple.arg = NULL;
        node->simple.arg_count = 0;
    } else {
        node->op.left = NULL;
        node->op.right = NULL;
    }

    return node;
}

static const char *node_type_name(NodeType type) {
    switch (type) {
    case NODE_SIMPLE:
        return "SIMPLE";

    case NODE_SUBSHELL:
        return "SUBSHELL";

    case NODE_PIPE:
        return "PIPE";

    case NODE_PIPE_ALL:
        return "PIPE_ALL";

    case NODE_AND:
        return "AND";

    case NODE_OR:
        return "OR";

    case NODE_SEQUENCE:
        return "SEQUENCE";

    case NODE_BACKGROUND:
        return "BACKGROUND";

    case NODE_TIME:
        return "TIME";

    case NODE_NOT:
        return "NOT";

    case NODE_GROUP:
        return "GROUP";
    }

    return "UNKNOWN";
}

static void print_space(int level) {
    for (int i = 0; i < level; i++) {
        printf("  ");
    }
}

static void free_redirects(Redirection *redirect) {
    while (redirect != NULL) {
        Redirection *next_redirect = redirect->next;

        free(redirect->file_name);
        free(redirect);

        redirect = next_redirect;
    }
}

void free_tree(Node *node) {
    if (node == NULL) {
        return;
    }

    if (node->type == NODE_SIMPLE) {
        for (size_t i = 0; i < node->simple.arg_count; i++) {
            free(node->simple.arg[i]);
        }
        free(node->simple.arg);
    } else {
        free_tree(node->op.left);
        free_tree(node->op.right);
    }

    free_redirects(node->redirects);
    free(node);
}

// переводит тип перенаправления в строку
static const char *redirect_op_text(TokenType type) {
    switch (type) {
    case TOKEN_INPUT:
        return "<";

    case TOKEN_RDWR:
        return "<>";

    case TOKEN_OUTPUT:
        return ">";

    case TOKEN_APPEND:
        return ">>";

    case TOKEN_OUTPUT_ALL:
        return "&>";

    case TOKEN_APPEND_ALL:
        return "&>>";

    default:
        return ">";
    }
}

void print_tree(const Node *node, int level) {
    if (node == NULL) {
        return;
    }

    print_space(level);
    printf("%s", node_type_name(node->type));

    if (node->type == NODE_SIMPLE) {
        for (size_t i = 0; i < node->simple.arg_count; i++) {
            printf(" %s", node->simple.arg[i]);

            if (i + 1 < node->simple.arg_count) {
                printf(",");
            }
        }
    }

    const Redirection *redirect = node->redirects;
    while (redirect != NULL) {
        printf(" %s %s", redirect_op_text(redirect->type), redirect->file_name);
        redirect = redirect->next;
    }

    printf("\n");

    if (node->type != NODE_SIMPLE) {
        print_tree(node->op.left, level + 1);
        print_tree(node->op.right, level + 1);
    }
}

// дописывает строку text в конец динамического буфера line
static int add_text(char **line, size_t *len, size_t *cap, const char *text) {
    size_t add_len = strlen(text);

    // старая длина + новый текст + 1 для '\0'
    while (*len + add_len + 1 > *cap) {
        size_t new_cap = *cap * 2;
        char *new_line = realloc(*line, new_cap);
        if (new_line == NULL) {
            return 0;
        }
        *line = new_line;
        *cap = new_cap;
    }

    // копируем text вместе с '\0' поверх старого конца строки
    memcpy(*line + *len, text, add_len + 1);
    *len += add_len;
    return 1;
}

// переводит узел дерева и его перенаправления в текст
static int write_node_text(const Node *node, char **line, size_t *len, size_t *cap) {
    if (node == NULL) {
        return 1;
    }

    // склевиаем аргументы через пробел
    if (node->type == NODE_SIMPLE) {
        for (size_t i = 0; i < node->simple.arg_count; i++) {
            if (i > 0 && add_text(line, len, cap, " ") == 0) {
                return 0;
            }
            if (add_text(line, len, cap, node->simple.arg[i]) == 0) {
                return 0;
            }
        }
        // берем в скобки все что лежит в левой ветке
    } else if (node->type == NODE_SUBSHELL) {
        if (add_text(line, len, cap, "(") == 0 ||
            write_node_text(node->op.left, line, len, cap) == 0 ||
            add_text(line, len, cap, ")") == 0) {
            return 0;
        }
        // берем в {} все что лежит в левой ветке
    } else if (node->type == NODE_GROUP) {
        if (add_text(line, len, cap, "{ ") == 0 ||
            write_node_text(node->op.left, line, len, cap) == 0 ||
            add_text(line, len, cap, " }") == 0) {
            return 0;
        }
        // левая ветка потом знак оператора потом правая ветка
    } else if (node->type == NODE_PIPE || node->type == NODE_PIPE_ALL || node->type == NODE_AND ||
               node->type == NODE_OR || node->type == NODE_SEQUENCE) {
        const char *op = " | ";
        if (node->type == NODE_PIPE_ALL) {
            op = " |& ";
        } else if (node->type == NODE_AND) {
            op = " && ";
        } else if (node->type == NODE_OR) {
            op = " || ";
        } else if (node->type == NODE_SEQUENCE) {
            op = "; ";
        }

        if (write_node_text(node->op.left, line, len, cap) == 0) {
            return 0;
        }
        if (node->op.right != NULL) {
            if (add_text(line, len, cap, op) == 0 ||
                write_node_text(node->op.right, line, len, cap) == 0) {
                return 0;
            }
            // для ; без правой команды
        } else if (node->type == NODE_SEQUENCE) {
            if (add_text(line, len, cap, ";") == 0) {
                return 0;
            }
        }
        // сначала левая часть потом " &" в конце
    } else if (node->type == NODE_BACKGROUND) {
        if (write_node_text(node->op.left, line, len, cap) == 0 ||
            add_text(line, len, cap, " &") == 0) {
            return 0;
        }
    } else if (node->type == NODE_TIME) {
        if (add_text(line, len, cap, "time ") == 0 ||
            write_node_text(node->op.left, line, len, cap) == 0) {
            return 0;
        }
    } else if (node->type == NODE_NOT) {
        if (add_text(line, len, cap, "! ") == 0 ||
            write_node_text(node->op.left, line, len, cap) == 0) {
            return 0;
        }
    }

    // дописываем перенаправления этого узла
    const Redirection *redirection = node->redirects;
    while (redirection != NULL) {
        if (add_text(line, len, cap, " ") == 0 ||
            add_text(line, len, cap, redirect_op_text(redirection->type)) == 0 ||
            add_text(line, len, cap, " ") == 0 ||
            add_text(line, len, cap, redirection->file_name) == 0) {
            return 0;
        }
        redirection = redirection->next;
    }

    return 1;
}

// собирает строку команды из узла дерева
char *node_to_str(const Node *node) {
    size_t cap = 64;
    size_t len = 0;
    char *line = malloc(cap);
    if (line == NULL) {
        return NULL;
    }

    line[0] = '\0';
    if (write_node_text(node, &line, &len, &cap) == 0) {
        free(line);
        return NULL;
    }

    return line;
}