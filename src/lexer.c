#include "worst.h"
#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static size_t lexer_grow_capacity(size_t current, size_t initial, size_t element_size) {
    if (element_size == 0 || current > SIZE_MAX / element_size ||
        (current != 0 && current > SIZE_MAX / 2)) {
        fprintf(stderr, "error: lexer buffer capacity overflow\\n");
        exit(1);
    }
    size_t next = current == 0 ? initial : current * 2;
    if (next == 0 || next > SIZE_MAX / element_size) {
        fprintf(stderr, "error: lexer buffer capacity overflow\\n");
        exit(1);
    }
    return next;
}

static void push_tok(TokenList *list, Token tok) {
    if (list->count >= list->cap) {
        list->cap = lexer_grow_capacity(list->cap, 256, sizeof(Token));
        list->items = xrealloc(list->items, list->cap * sizeof(Token));
    }
    list->items[list->count++] = tok;
}

typedef struct {
    const char *kw;
    TokenKind kind;
} KwEntry;

static const KwEntry keywords[] = {
    {"module", TOK_KW_MODULE},
    {"import", TOK_KW_IMPORT},
    {"fn", TOK_KW_FN},
    {"struct", TOK_KW_STRUCT},
    {"own", TOK_KW_OWN},
    {"enum", TOK_KW_ENUM},
    {"impl", TOK_KW_IMPL},
    {"let", TOK_KW_LET},
    {"mut", TOK_KW_MUT},
    {"const", TOK_KW_CONST},
    {"if", TOK_KW_IF},
    {"else", TOK_KW_ELSE},
    {"while", TOK_KW_WHILE},
    {"for", TOK_KW_FOR},
    {"in", TOK_KW_IN},
    {"match", TOK_KW_MATCH},
    {"return", TOK_KW_RETURN},
    {"break", TOK_KW_BREAK},
    {"continue", TOK_KW_CONTINUE},
    {"defer", TOK_KW_DEFER},
    {"unsafe", TOK_KW_UNSAFE},
    {"extern", TOK_KW_EXTERN},
    {"as", TOK_KW_AS},
    {"sizeof", TOK_KW_SIZEOF},
    {"true", TOK_KW_TRUE},
    {"false", TOK_KW_FALSE},
    {"pub", TOK_KW_PUB},
    {"void", TOK_TY_VOID},
    {"bool", TOK_TY_BOOL},
    {"i8", TOK_TY_I8},
    {"i16", TOK_TY_I16},
    {"i32", TOK_TY_I32},
    {"i64", TOK_TY_I64},
    {"u8", TOK_TY_U8},
    {"u16", TOK_TY_U16},
    {"u32", TOK_TY_U32},
    {"u64", TOK_TY_U64},
    {"usize", TOK_TY_USIZE},
    {"f32", TOK_TY_F32},
    {"f64", TOK_TY_F64},
    {"str", TOK_TY_STR},
    {NULL, TOK_EOF}
};

static TokenKind lookup_kw(const char *s, size_t len) {
    if (len == 1 && s[0] == '_') return TOK_UNDERSCORE;
    for (int i = 0; keywords[i].kw; i++) {
        if (strlen(keywords[i].kw) == len && memcmp(s, keywords[i].kw, len) == 0) {
            return keywords[i].kind;
        }
    }
    return TOK_IDENT;
}

static bool numeric_digit_for_base(char c, int base) {
    if (base == 2) return c == '0' || c == '1';
    if (base == 10) return c >= '0' && c <= '9';
    return isxdigit((unsigned char)c) != 0;
}

static bool valid_numeric_separators(const char *s, size_t len, int base) {
    for (size_t i = 0; i < len; i++) {
        if (s[i] != '_') continue;
        if (i == 0 || i + 1 >= len ||
            !numeric_digit_for_base(s[i - 1], base) ||
            !numeric_digit_for_base(s[i + 1], base)) return false;
    }
    return true;
}

TokenList lex_source(const char *filename, const char *src) {
    TokenList list = {0};
    const char *p = src;
    int line = 1;
    int col = 1;

    while (*p) {
        char c = *p;

        /* Whitespace */
        if (c == ' ' || c == '\t' || c == '\r') {
            p++;
            col++;
            continue;
        }
        if (c == '\n') {
            p++;
            line++;
            col = 1;
            continue;
        }

        /* Line comment */
        if (c == '/' && p[1] == '/') {
            p += 2;
            col += 2;
            while (*p && *p != '\n') {
                p++;
                col++;
            }
            continue;
        }

        /* Block comment (supports nesting) */
        if (c == '/' && p[1] == '*') {
            SrcLoc cloc = {filename, line, col};
            int depth = 1;
            p += 2;
            col += 2;
            while (*p && depth > 0) {
                if (*p == '/' && p[1] == '*') {
                    depth++;
                    p += 2;
                    col += 2;
                } else if (*p == '*' && p[1] == '/') {
                    depth--;
                    p += 2;
                    col += 2;
                } else if (*p == '\n') {
                    p++;
                    line++;
                    col = 1;
                } else {
                    p++;
                    col++;
                }
            }
            if (depth > 0) {
                worst_error(cloc, "unterminated block comment");
            }
            continue;
        }

        SrcLoc loc = {filename, line, col};

        /* Identifiers & Keywords */
        if (isalpha((unsigned char)c) || c == '_') {
            const char *start = p;
            while (isalnum((unsigned char)*p) || *p == '_') {
                p++;
                col++;
            }
            size_t len = (size_t)(p - start);
            Token tok = {0};
            tok.kind = lookup_kw(start, len);
            tok.loc = loc;
            tok.text = start;
            tok.len = len;
            push_tok(&list, tok);
            continue;
        }

        /* Numbers */
        if (isdigit((unsigned char)c)) {
            const char *start = p;
            bool is_float = false;
            int literal_base = 10;
            if (c == '0' && (p[1] == 'x' || p[1] == 'X')) {
                literal_base = 16;
                p += 2;
                col += 2;
                if (!isxdigit((unsigned char)*p)) {
                    worst_error(loc, "invalid hexadecimal literal");
                }
                while (isxdigit((unsigned char)*p) || *p == '_') {
                    p++;
                    col++;
                }
            } else if (c == '0' && (p[1] == 'b' || p[1] == 'B')) {
                literal_base = 2;
                p += 2;
                col += 2;
                if (*p != '0' && *p != '1') {
                    worst_error(loc, "invalid binary literal");
                }
                while (*p == '0' || *p == '1' || *p == '_') {
                    p++;
                    col++;
                }
            } else {
                while (isdigit((unsigned char)*p) || *p == '_') {
                    p++;
                    col++;
                }
                if (*p == '.' && isdigit((unsigned char)p[1])) {
                    is_float = true;
                    p++;
                    col++;
                    while (isdigit((unsigned char)*p) || *p == '_') {
                        p++;
                        col++;
                    }
                }
                if (*p == 'e' || *p == 'E') {
                    is_float = true;
                    p++;
                    col++;
                    if (*p == '+' || *p == '-') {
                        p++;
                        col++;
                    }
                    if (!isdigit((unsigned char)*p)) {
                        worst_error(loc, "invalid float exponent");
                    }
                    while (isdigit((unsigned char)*p) || *p == '_') {
                        p++;
                        col++;
                    }
                }
            }
            size_t len = (size_t)(p - start);
            if (!valid_numeric_separators(start, len, literal_base)) {
                worst_error(loc, "numeric separators must appear between valid digits");
            }
            if (isalnum((unsigned char)*p) || *p == '_') {
                worst_error(loc, "invalid character following numeric literal");
                while (isalnum((unsigned char)*p) || *p == '_') {
                    p++;
                    col++;
                }
            }
            char *clean = xmalloc(len + 1);
            size_t ci = 0;
            for (size_t i = 0; i < len; i++) {
                if (start[i] != '_') clean[ci++] = start[i];
            }
            clean[ci] = '\0';

            Token tok = {0};
            tok.loc = loc;
            tok.text = start;
            tok.len = len;
            if (is_float) {
                tok.kind = TOK_FLOAT_LIT;
                errno = 0;
                char *end = NULL;
                tok.float_val = strtod(clean, &end);
                if (errno == ERANGE || end == clean || *end != '\0' || !isfinite(tok.float_val)) {
                    worst_error(loc, "floating-point literal is out of range or malformed");
                    tok.float_val = 0.0;
                }
            } else {
                tok.kind = TOK_INT_LIT;
                errno = 0;
                char *end = NULL;
                unsigned long long value;
                int parse_base = 10;
                const char *digits = clean;
                if (ci > 2 && clean[0] == '0' && (clean[1] == 'b' || clean[1] == 'B')) {
                    parse_base = 2;
                    digits = clean + 2;
                } else if (ci > 2 && clean[0] == '0' && (clean[1] == 'x' || clean[1] == 'X')) {
                    parse_base = 16;
                }
                value = strtoull(digits, &end, parse_base);
                /* Keep the full u64 bit-pattern: the language uses these values
                 * for hashes, masks and RNG constants even though the AST field
                 * is signed. Copy the representation instead of relying on an
                 * implementation-defined unsigned-to-signed conversion. */
                if (end == digits || *end != '\0') {
                    worst_error(loc, "malformed integer literal");
                    tok.int_val = 0;
                } else if (errno == ERANGE) {
                    worst_error(loc, "integer literal exceeds the supported u64 range");
                    tok.int_val = 0;
                } else {
                    uint64_t bits = (uint64_t)value;
                    memcpy(&tok.int_val, &bits, sizeof(bits));
                }
            }
            free(clean);
            push_tok(&list, tok);
            continue;
        }

        /* String literals */
        if (c == '"') {
            const char *start = p;
            p++;
            col++;
            size_t cap = 64, slen = 0;
            char *buf = xmalloc(cap);
            while (*p && *p != '"') {
                if (*p == '\n') {
                    worst_error(loc, "unterminated string literal");
                    break;
                }
                char ch = *p;
                if (ch == '\\') {
                    p++;
                    col++;
                    if (!*p) break;
                    switch (*p) {
                        case 'n': ch = '\n'; break;
                        case 'r': ch = '\r'; break;
                        case 't': ch = '\t'; break;
                        case '\\': ch = '\\'; break;
                        case '"': ch = '"'; break;
                        case '0': ch = '\0'; break;
                        default:
                            worst_error((SrcLoc){filename, line, col}, "unknown escape '\\%c'", *p);
                            ch = *p;
                            break;
                    }
                }
                if (slen >= cap - 1) {
                    cap = lexer_grow_capacity(cap, 64, 1);
                    buf = xrealloc(buf, cap);
                }
                buf[slen++] = ch;
                p++;
                col++;
            }
            if (*p == '"') {
                p++;
                col++;
            } else {
                worst_error(loc, "unterminated string literal");
            }
            buf[slen] = '\0';
            Token tok = {0};
            tok.kind = TOK_STR_LIT;
            tok.loc = loc;
            tok.text = start;
            tok.len = (size_t)(p - start);
            tok.str_val = buf;
            push_tok(&list, tok);
            continue;
        }

        /* Character literals */
        if (c == '\'') {
            const char *start = p;
            p++;
            col++;
            char ch = 0;
            int malformed = 0;
            if (*p == '\'') {
                worst_error(loc, "empty character literal");
                malformed = 1;
            } else if (*p == '\n' || *p == '\r') {
                worst_error(loc, "newline in character literal");
                malformed = 1;
            } else if (*p == '\\') {
                p++;
                col++;
                if (!*p || *p == '\n' || *p == '\r') {
                    worst_error(loc, "incomplete character escape");
                    malformed = 1;
                }
                if (!malformed) {
                    switch (*p) {
                        case 'n': ch = '\n'; break;
                        case 'r': ch = '\r'; break;
                        case 't': ch = '\t'; break;
                        case '\\': ch = '\\'; break;
                        case '\'': ch = '\''; break;
                        case '0': ch = '\0'; break;
                        default:
                            worst_error((SrcLoc){filename, line, col},
                                        "unknown character escape '\\%c'", *p);
                            ch = *p;
                            break;
                    }
                    p++;
                    col++;
                }
            } else if (*p && *p != '\'') {
                ch = *p++;
                col++;
            }
            if (*p == '\'') {
                p++;
                col++;
            } else if (!malformed && *p && *p != '\n' && *p != '\r') {
                worst_error(loc, "character literal must contain exactly one byte");
                while (*p && *p != '\'' && *p != '\n' && *p != '\r') {
                    p++;
                    col++;
                }
                if (*p == '\'') {
                    p++;
                    col++;
                }
            } else if (!malformed) {
                worst_error(loc, "unterminated character literal");
            }
            Token tok = {0};
            tok.kind = TOK_INT_LIT;
            tok.loc = loc;
            tok.text = start;
            tok.len = (size_t)(p - start);
            tok.int_val = (unsigned char)ch;
            push_tok(&list, tok);
            continue;
        }

        /* Multi-char operators */
        TokenKind kind = TOK_EOF;
        size_t adv = 1;
        switch (c) {
            case '+':
                if (p[1] == '=') { kind = TOK_PLUSEQ; adv = 2; }
                else kind = TOK_PLUS;
                break;
            case '-':
                if (p[1] == '>') { kind = TOK_ARROW; adv = 2; }
                else if (p[1] == '=') { kind = TOK_MINUSEQ; adv = 2; }
                else kind = TOK_MINUS;
                break;
            case '*':
                if (p[1] == '=') { kind = TOK_STAREQ; adv = 2; }
                else kind = TOK_STAR;
                break;
            case '/':
                if (p[1] == '=') { kind = TOK_SLASHEQ; adv = 2; }
                else kind = TOK_SLASH;
                break;
            case '%': kind = TOK_PERCENT; break;
            case '&':
                if (p[1] == '&') { kind = TOK_ANDAND; adv = 2; }
                else kind = TOK_AMP;
                break;
            case '|':
                if (p[1] == '|') { kind = TOK_OROR; adv = 2; }
                else kind = TOK_PIPE;
                break;
            case '^': kind = TOK_CARET; break;
            case '~': kind = TOK_TILDE; break;
            case '!':
                if (p[1] == '=') { kind = TOK_NEQ; adv = 2; }
                else kind = TOK_BANG;
                break;
            case '=':
                if (p[1] == '=') { kind = TOK_EQEQ; adv = 2; }
                else if (p[1] == '>') { kind = TOK_FATARROW; adv = 2; }
                else kind = TOK_EQ;
                break;
            case '<':
                if (p[1] == '<') { kind = TOK_SHL; adv = 2; }
                else if (p[1] == '=') { kind = TOK_LE; adv = 2; }
                else kind = TOK_LT;
                break;
            case '>':
                if (p[1] == '>') { kind = TOK_SHR; adv = 2; }
                else if (p[1] == '=') { kind = TOK_GE; adv = 2; }
                else kind = TOK_GT;
                break;
            case '.':
                if (p[1] == '.') { kind = TOK_DOTDOT; adv = 2; }
                else kind = TOK_DOT;
                break;
            case ':':
                if (p[1] == ':') { kind = TOK_COLONCOLON; adv = 2; }
                else kind = TOK_COLON;
                break;
            case ';': kind = TOK_SEMI; break;
            case ',': kind = TOK_COMMA; break;
            case '(': kind = TOK_LPAREN; break;
            case ')': kind = TOK_RPAREN; break;
            case '{': kind = TOK_LBRACE; break;
            case '}': kind = TOK_RBRACE; break;
            case '[': kind = TOK_LBRACKET; break;
            case ']': kind = TOK_RBRACKET; break;
            default:
                worst_error(loc, "unexpected character '%c' (0x%02x)",
                            isprint((unsigned char)c) ? c : '?', (unsigned char)c);
                p++;
                col++;
                continue;
        }
        Token tok = {0};
        tok.kind = kind;
        tok.loc = loc;
        tok.text = p;
        tok.len = adv;
        push_tok(&list, tok);
        p += adv;
        col += (int)adv;
    }

    Token eof = {0};
    eof.kind = TOK_EOF;
    eof.loc = (SrcLoc){filename, line, col};
    push_tok(&list, eof);
    return list;
}
