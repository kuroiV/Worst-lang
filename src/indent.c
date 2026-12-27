#include "worst.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * Compatibility preprocessor for indentation-delimited blocks. The parser
 * remains responsible for the language grammar; this pass only translates
 * indentation blocks into the existing brace/semicolon representation.
 */
typedef struct { char *p; size_t n, cap; } Buffer;
typedef struct { size_t header_indent, body_indent; } IndentBlock;

static void putn(Buffer *b, const char *s, size_t n) {
    if (b->n + n + 1 > b->cap) {
        size_t c = b->cap ? b->cap : 256;
        while (c < b->n + n + 1) {
            if (c > (size_t)-1 / 2) { fprintf(stderr, "out of memory\n"); exit(1); }
            c *= 2;
        }
        b->p = xrealloc(b->p, c);
        b->cap = c;
    }
    memcpy(b->p + b->n, s, n);
    b->n += n;
    b->p[b->n] = '\0';
}

static void putsb(Buffer *b, const char *s) { putn(b, s, strlen(s)); }

/*
 * Replace nested block comments with whitespace while preserving newlines.
 * This keeps source locations stable and prevents braces/indentation inside
 * comments from affecting the compatibility normalizer.
 */
static char *mask_block_comments(const char *src, int *unterminated,
                                 SrcLoc *comment_loc) {
    char *clean = xstrdup(src);
    int quote = 0, escaped = 0, line_comment = 0;
    size_t depth = 0;
    int line = 1, col = 1;
    *unterminated = 0;
    *comment_loc = (SrcLoc){NULL, 1, 1};

    for (size_t i = 0; clean[i]; i++) {
        char c = clean[i];
        char next = clean[i + 1];

        if (c == '\n') {
            line++;
            col = 1;
            line_comment = 0;
            if (depth) clean[i] = '\n';
            continue;
        }

        if (depth) {
            if (c == '/' && next == '*') {
                clean[i] = clean[i + 1] = '\1';
                depth++;
                i++;
                col += 2;
                continue;
            }
            if (c == '*' && next == '/') {
                clean[i] = clean[i + 1] = '\1';
                depth--;
                i++;
                col += 2;
                continue;
            }
            clean[i] = '\1';
            col++;
            continue;
        }

        if (line_comment) { col++; continue; }
        if (quote) {
            if (escaped) escaped = 0;
            else if (c == '\\') escaped = 1;
            else if (c == quote) quote = 0;
            col++;
            continue;
        }
        if (c == '"' || c == '\'') {
            quote = c;
            col++;
            continue;
        }
        if (c == '/' && next == '/') {
            line_comment = 1;
            col += 2;
            i++;
            continue;
        }
        if (c == '/' && next == '*') {
            *comment_loc = (SrcLoc){NULL, line, col};
            clean[i] = clean[i + 1] = '\1';
            depth = 1;
            i++;
            col += 2;
            continue;
        }
        col++;
    }

    if (depth) *unterminated = 1;
    return clean;
}

/* Remove masked block-comment bytes without letting a leading comment
 * inflate indentation. Keep one separator when a comment splits code tokens. */
static void compact_masked_comments(char *src) {
    size_t r = 0, w = 0;
    int line_has_code = 0;
    while (src[r]) {
        if (src[r] == '\n') {
            src[w++] = src[r++];
            line_has_code = 0;
            continue;
        }
        if ((unsigned char)src[r] == 1) {
            while ((unsigned char)src[r] == 1) r++;
            if (line_has_code) {
                if (w && src[w - 1] != ' ' && src[w - 1] != '\t')
                    src[w++] = ' ';
            } else {
                /* A comment at the start of a statement line is not part
                 * of its indentation. Discard the separator after it too. */
                while (src[r] == ' ' || src[r] == '\t') r++;
            }
            continue;
        }
        src[w] = src[r];
        if (src[r] != ' ' && src[r] != '\t' && src[r] != '\r')
            line_has_code = 1;
        w++;
        r++;
    }
    src[w] = '\0';
}

/* Return the end of code before a // comment, ignoring strings. */
static size_t code_length(const char *s, size_t n) {
    int quote = 0, escaped = 0;
    for (size_t i = 0; i + 1 < n; i++) {
        char c = s[i];
        if (quote) {
            if (escaped) escaped = 0;
            else if (c == '\\') escaped = 1;
            else if (c == quote) quote = 0;
        } else if (c == '"' || c == '\'') {
            quote = c;
        } else if (c == '/' && s[i + 1] == '/') {
            return i;
        }
    }
    return n;
}

static int block_header(const char *s, size_t n) {
    while (n && isspace((unsigned char)s[n - 1])) n--;
    if (!n || s[n - 1] != ':') return 0;
    while (n && isspace((unsigned char)*s)) { s++; n--; }
    static const char *kw[] = {
        "fn ", "pub fn ", "if ", "else:", "else if ",
        "while ", "for ", "unsafe:", NULL
    };
    for (size_t i = 0; kw[i]; i++) {
        size_t k = strlen(kw[i]);
        if (n >= k && !memcmp(s, kw[i], k)) return 1;
    }
    return 0;
}

static int has_explicit_brace(const char *s, size_t n) {
    int quote = 0, escaped = 0;
    for (size_t i = 0; i < n; i++) {
        char c = s[i];
        if (quote) {
            if (escaped) escaped = 0;
            else if (c == '\\') escaped = 1;
            else if (c == quote) quote = 0;
            continue;
        }
        if (c == '"' || c == '\'') { quote = c; continue; }
        if (c == '{' || c == '}') return 1;
    }
    return 0;
}

char *normalize_indentation_source(const char *filename, const char *src) {
    int unterminated_comment = 0;
    SrcLoc comment_loc;
    char *clean = mask_block_comments(src, &unterminated_comment, &comment_loc);
    comment_loc.filename = filename;
    compact_masked_comments(clean);

    int enabled = 0;
    for (const char *p = clean; *p;) {
        const char *e = strchr(p, '\n');
        size_t n = e ? (size_t)(e - p) : strlen(p);
        size_t i = 0;
        while (i < n && (p[i] == ' ' || p[i] == '\t')) i++;
        size_t code_n = code_length(p + i, n - i);
        if (i < n && block_header(p + i, code_n)) { enabled = 1; break; }
        p = e ? e + 1 : p + n;
    }
    if (!enabled) { free(clean); return xstrdup(src); }
    if (unterminated_comment) {
        worst_error(comment_loc, "unterminated block comment");
        free(clean);
        return xstrdup(src);
    }

    Buffer out = {0};
    IndentBlock *stack = NULL;
    size_t depth = 0, stack_cap = 0;
    const char *p = clean;
    int line_no = 0, brace_depth = 0, errors_before = g_error_count;

    while (*p) {
        const char *e = strchr(p, '\n');
        size_t n = e ? (size_t)(e - p) : strlen(p);
        line_no++;
        size_t ind = 0;
        while (ind < n && p[ind] == ' ') ind++;

        if (ind < n && p[ind] == '\t') {
            SrcLoc loc = {filename, line_no, (int)ind + 1};
            worst_error(loc, "tabs are not allowed for indentation; use spaces");
            goto invalid;
        }

        const char *s = p + ind;
        size_t len = n - ind;
        size_t code_n = code_length(s, len);
        size_t code_end = code_n;
        while (code_end && (s[code_end - 1] == ' ' || s[code_end - 1] == '\r')) code_end--;

        if (code_end == 0) {
            putn(&out, p, n);
            putsb(&out, "\n");
            p = e ? e + 1 : p + n;
            continue;
        }

        if (brace_depth == 0) {
            while (depth && ind <= stack[depth - 1].header_indent) {
                if (stack[depth - 1].body_indent == (size_t)-1) {
                    SrcLoc loc = {filename, line_no, (int)stack[depth - 1].header_indent + 1};
                    worst_error(loc, "expected an indented block body before block closes");
                    goto invalid;
                }
                putsb(&out, "}\n");
                depth--;
            }

            if (depth) {
                IndentBlock *parent = &stack[depth - 1];
                if (parent->body_indent == (size_t)-1) {
                    if (ind <= parent->header_indent) {
                        SrcLoc loc = {filename, line_no, 1};
                        worst_error(loc, "expected an indented block body");
                        goto invalid;
                    }
                    parent->body_indent = ind;
                } else if (ind != parent->body_indent) {
                    SrcLoc loc = {filename, line_no, 1};
                    worst_error(loc, "inconsistent indentation; align statements within the block");
                    goto invalid;
                }
            }

            if (block_header(s, code_end)) {
                putn(&out, s, code_end - 1);
                putsb(&out, " {");
                if (code_n > code_end) putn(&out, s + code_end, code_n - code_end);
                if (code_n < len) putn(&out, s + code_n, len - code_n);
                putsb(&out, "\n");

                if (depth == stack_cap) {
                    size_t next = stack_cap ? stack_cap * 2 : 16;
                    if (next < stack_cap || next > (size_t)-1 / sizeof(*stack)) {
                        fprintf(stderr, "error: indentation nesting allocation overflow\n");
                        goto invalid;
                    }
                    stack = xrealloc(stack, next * sizeof(*stack));
                    stack_cap = next;
                }
                stack[depth++] = (IndentBlock){ind, (size_t)-1};
                p = e ? e + 1 : p + n;
                continue;
            }
        }

        putn(&out, s, code_n);
        if (code_n < len) putn(&out, s + code_n, len - code_n);

        if (has_explicit_brace(s, code_n)) {
            int quote = 0, escaped = 0;
            for (size_t j = 0; j < code_n; j++) {
                char c = s[j];
                if (quote) {
                    if (escaped) escaped = 0;
                    else if (c == '\\') escaped = 1;
                    else if (c == quote) quote = 0;
                } else if (c == '"' || c == '\'') quote = c;
                else if (c == '{') brace_depth++;
                else if (c == '}' && brace_depth > 0) brace_depth--;
            }
        } else if (depth && code_end && s[code_end - 1] != ';' &&
                   s[code_end - 1] != ',' && s[code_end - 1] != ':') {
            /* Insert before an inline comment, never after it. */
            if (code_n < len) {
                /* The comment was already emitted; move it behind the semicolon. */
                out.n -= len - code_n;
                out.p[out.n] = '\0';
                putsb(&out, ";");
                putn(&out, s + code_n, len - code_n);
            } else {
                putsb(&out, ";");
            }
        }
        putsb(&out, "\n");
        p = e ? e + 1 : p + n;
    }

    for (size_t i = 0; i < depth; i++) {
        if (stack[i].body_indent == (size_t)-1) {
            SrcLoc loc = {filename, line_no + 1, (int)stack[i].header_indent + 1};
            worst_error(loc, "expected an indented block body before end of file");
            goto invalid;
        }
    }
    while (depth) { putsb(&out, "}\n"); depth--; }
    free(stack);
    free(clean);
    if (g_error_count != errors_before) { free(out.p); return xstrdup(src); }
    return out.p ? out.p : xstrdup(src);

invalid:
    free(stack);
    free(clean);
    free(out.p);
    return xstrdup(src);
}
