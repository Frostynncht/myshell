// синтаксический разбор потока лексем рекурсивным спуском

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "parser.h"

typedef struct {
    const Token *tokens;
    size_t position;
} Parser;

static Node *parse_list(Parser *parser);
static int check_keyword(const Parser *parser, const char *word);

// возвращает текущий токен
static const Token *cur_token(const Parser *parser) {
    return &parser->tokens[parser->position];
}

// проверяет тип токена с ожидаемым типом
static int check_type(const Parser *parser, TokenType type) {
    const Token *token = cur_token(parser);

    if (token->type == type) {
        return 1;
    }

    return 0;
}

// возвращает текущий токен и двигается к следующему
static const Token *advance(Parser *parser) {
    const Token *token = cur_token(parser);

    if (token->type != TOKEN_END) {
        parser->position++;
    }

    return token;
}

// проверяет если тип текущего токена совпал переходит к следующему
static int match_type(Parser *parser, TokenType type) {
    if (check_type(parser, type) == 0) {
        return 0;
    }

    advance(parser);
    return 1;
}

// пропускает подряд идущие \n
static void skip_newlines(Parser *parser) {
    while (match_type(parser, TOKEN_NEWLINE)) {
    }
}

// проверяет является ли перенаправлением
static int is_redirect(TokenType type) {
    if (type == TOKEN_OUTPUT || type == TOKEN_INPUT || type == TOKEN_APPEND ||
        type == TOKEN_APPEND_ALL || type == TOKEN_OUTPUT_ALL || type == TOKEN_RDWR) {
        return 1;
    }

    return 0;
}

// добавляет перенаправление в конец списка узла команды
static void add_redirect(Node *node, TokenType type, const char *file_name) {
    Redirection *new_redirect = malloc(sizeof(Redirection));

    if (new_redirect == NULL) {
        perror("mysh: malloc");
        exit(1);
    }

    new_redirect->file_name = strdup(file_name);

    if (new_redirect->file_name == NULL) {
        perror("mysh: strdup");
        free(new_redirect);
        exit(1);
    }

    new_redirect->type = type;
    new_redirect->next = NULL;

    // если это первое перенаправление оно становится началом списка
    if (node->redirects == NULL) {
        node->redirects = new_redirect;
        return;
    }

    Redirection *last_redirect = node->redirects;

    // ищем последнее перенаправление в списке
    while (last_redirect->next != NULL) {
        last_redirect = last_redirect->next;
    }

    // добавляем перенаправление после последнего в списке
    last_redirect->next = new_redirect;
}

// обрабатывает перенаправление и добавляет его в дерево команд
static int parse_redirect(Parser *parser, Node *node) {
    const Token *op_token = advance(parser);
    TokenType type = op_token->type;

    if (check_type(parser, TOKEN_WORD) == 0) {
        fprintf(stderr, "mysh: expected file name after %s\n", op_token->text);
        return 0;
    }

    // запоминаем имя файла и переходим к следующему токену
    const Token *file_token = advance(parser);

    add_redirect(node, type, file_token->text);

    return 1;
}

// копирует слово и добавляет его в массив аргументов
static void add_arg(Node *node, const char *text) {
    char *copy_text = strdup(text);

    if (copy_text == NULL) {
        perror("mysh: strdup");
        exit(1);
    }

    // добавляем место для аргумента и для NULL в конце
    char **new_arg = realloc(node->simple.arg, (node->simple.arg_count + 2) * sizeof(char *));

    if (new_arg == NULL) {
        perror("mysh: realloc");
        free(copy_text);
        exit(1);
    }

    node->simple.arg = new_arg;

    node->simple.arg[node->simple.arg_count] = copy_text;
    node->simple.arg_count++;

    node->simple.arg[node->simple.arg_count] = NULL;
}

// разбирает простую команду с аргументами и перенаправлениями
static Node *parse_simple(Parser *parser) {
    Node *node = create_node(NODE_SIMPLE);
    int have_word = 0; // простая команда содержит хотя бы одно слово

    // обработка токенов пока они относятся к простой команде
    while (1) {
        TokenType type = cur_token(parser)->type;

        // обычное слово добавляем в аргументы команды
        if (type == TOKEN_WORD) {
            const Token *word_token = advance(parser);

            add_arg(node, word_token->text);
            have_word = 1;
            continue;
        }

        // перенаправление сохраняем отдельно от аргументов
        if (is_redirect(type)) {
            if (parse_redirect(parser, node) == 0) {
                free_tree(node);
                return NULL;
            }

            continue;
        }

        // если встретили другой оператор или TOKEN_END
        break;
    }

    if (have_word == 0) {
        if (parser->position > 0 && parser->tokens[parser->position - 1].type != TOKEN_WORD) {
            fprintf(stderr, "mysh: expected command after %s\n",
                    parser->tokens[parser->position - 1].text);
        } else if (cur_token(parser)->type != TOKEN_END) {
            fprintf(stderr, "mysh: unexpected token '%s'\n", cur_token(parser)->text);
        } else {
            fprintf(stderr, "mysh: expected command\n");
        }

        free_tree(node);
        return NULL;
    }

    return node;
}

// разбирает команды с ()
static Node *parse_subshell(Parser *parser) {
    // пропускаем ( и возможные \n  посде нее
    advance(parser);
    skip_newlines(parser);

    Node *body = parse_list(parser);
    if (body == NULL) {
        return NULL;
    }

    if (match_type(parser, TOKEN_RPAREN) == 0) {
        fprintf(stderr, "mysh: unclosed (\n");
        free_tree(body);
        return NULL;
    }

    Node *node = create_node(NODE_SUBSHELL);
    node->op.left = body;

    // после ) перенаправления охватывают все внутри ()
    while (is_redirect(cur_token(parser)->type)) {
        if (parse_redirect(parser, node) == 0) {
            free_tree(node);
            return NULL;
        }
    }

    return node;
}

// разбирает группу команд { список; }
static Node *parse_group(Parser *parser) {
    // пропускаем { и возможные \n после
    advance(parser);
    skip_newlines(parser);

    Node *body = parse_list(parser);
    if (body == NULL) {
        return NULL;
    }

    if (check_keyword(parser, "}") == 0) {
        fprintf(stderr, "mysh: unclosed {\n");
        free_tree(body);
        return NULL;
    }

    // пропускаем }
    advance(parser);

    Node *node = create_node(NODE_GROUP);
    node->op.left = body;

    // после } перенаправления действуют на всю группу
    while (is_redirect(cur_token(parser)->type)) {
        if (parse_redirect(parser, node) == 0) {
            free_tree(node);
            return NULL;
        }
    }

    return node;
}
// выбярает простую команду или команду в () или группу {}
static Node *parse_command(Parser *parser) {
    if (check_type(parser, TOKEN_LPAREN)) {
        return parse_subshell(parser);
    }

    if (check_keyword(parser, "{")) {
        return parse_group(parser);
    }

    // лишняя } без {
    if (check_keyword(parser, "}")) {
        fprintf(stderr, "mysh: unexpected token '}'\n");
        return NULL;
    }

    return parse_simple(parser);
}

// проверяет является ли текущий токен зарезервированным словом без кавычек
static int check_keyword(const Parser *parser, const char *word) {
    const Token *token = cur_token(parser);

    if (token->type == TOKEN_WORD && token->quoted == 0 && strcmp(token->text, word) == 0) {
        return 1;
    }

    return 0;
}

// разбирает команды с оператором |
static Node *parse_pipe(Parser *parser) {
    int have_time = 0;
    if (check_keyword(parser, "time")) {
        advance(parser);
        have_time = 1;
    }

    int have_not = 0;
    if (check_keyword(parser, "!")) {
        advance(parser);
        have_not = 1;
    }

    Node *left = parse_command(parser);

    if (left == NULL) {
        return NULL;
    }

    // после пайпа должна быть вторая команда
    while (check_type(parser, TOKEN_PIPE) || check_type(parser, TOKEN_PIPE_ALL)) {
        TokenType operation = advance(parser)->type;
        skip_newlines(parser);

        Node *right = parse_command(parser);

        if (right == NULL) {
            free_tree(left);
            return NULL;
        }

        NodeType node_type = NODE_PIPE;
        if (operation == TOKEN_PIPE_ALL) {
            node_type = NODE_PIPE_ALL;
        }

        Node *pipe_node = create_node(node_type);

        pipe_node->op.left = left;
        pipe_node->op.right = right;

        // теперь слева все дерево вершиной которого новый пайп
        left = pipe_node;
    }

    // если было ! делаем узел NOT для конвейера
    if (have_not == 1) {
        Node *not_node = create_node(NODE_NOT);
        not_node->op.left = left;
        left = not_node;
    }

    // если было time делаем узел time для конвейера
    if (have_time == 1) {
        Node *time_node = create_node(NODE_TIME);
        time_node->op.left = left;
        return time_node;
    }

    return left;
}

// разбирает команды с && и ||
static Node *parse_and_or(Parser *parser) {
    Node *left = parse_pipe(parser);

    if (left == NULL) {
        return NULL;
    }

    // пока следующий && или || - добавляет узел
    while (check_type(parser, TOKEN_AND) || check_type(parser, TOKEN_OR)) {
        TokenType operation = advance(parser)->type;
        skip_newlines(parser);

        Node *right = parse_pipe(parser);

        if (right == NULL) {
            free_tree(left);
            return NULL;
        }

        NodeType node_type;
        if (operation == TOKEN_AND) {
            node_type = NODE_AND;
        } else {
            node_type = NODE_OR;
        }

        Node *node = create_node(node_type);
        node->op.left = left;
        node->op.right = right;

        // новый оператор становится вершиной собранного дерева
        left = node;
    }

    return left;
}

// разбирает команды с ; и &
static Node *parse_list(Parser *parser) {
    Node *left = parse_and_or(parser);

    if (left == NULL) {
        return NULL;
    }

    TokenType separator = cur_token(parser)->type;

    if (separator != TOKEN_SEMICOLON && separator != TOKEN_AMPERSAND &&
        separator != TOKEN_NEWLINE) {
        return left;
    }

    // пропускаем separator и лишние \n после него
    advance(parser);
    skip_newlines(parser);

    // допускается если есть только левая часть(a ; или b &)
    Node *right = NULL;

    // например если (echo hello ;) или { echo hello; }
    if (check_type(parser, TOKEN_END) == 0 && check_type(parser, TOKEN_RPAREN) == 0 &&
        check_keyword(parser, "}") == 0) {
        right = parse_list(parser);

        if (right == NULL) {
            free_tree(left);
            return NULL;
        }
    }

    NodeType node_type;
    if (separator == TOKEN_SEMICOLON || separator == TOKEN_NEWLINE) {
        node_type = NODE_SEQUENCE;
    } else {
        node_type = NODE_BACKGROUND;
    }

    Node *node = create_node(node_type);
    node->op.left = left;
    node->op.right = right;

    return node;
}

// строит дерево команд из массива токенов
Node *parse_tokens(const Token *tokens) {
    Parser parser;
    parser.tokens = tokens;
    parser.position = 0;
    skip_newlines(&parser);

    if (check_type(&parser, TOKEN_END)) {
        return NULL;
    }

    Node *tree = parse_list(&parser);

    if (tree == NULL) {
        return NULL;
    }

    // проверяем все ли токены были прочитаны
    if (check_type(&parser, TOKEN_END) == 0) {
        fprintf(stderr, "mysh: unexpected token %s\n", cur_token(&parser)->text);
        free_tree(tree);
        return NULL;
    }

    return tree;
}