#include "worst.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

char *format_source(const char *filename, const char *src) {
    (void)filename;
    /* Clean token-aware/line-normalizing formatter: 4-space indentation, trimmed trailing spaces */
    size_t cap = strlen(src) * 2 + 64;
    char *out = xmalloc(cap);
    size_t olen = 0;
    int indent = 0;
    const char *p = src;

    while (*p) {
        /* Skip leading spaces on line */
        while (*p == ' ' || *p == '\t') p++;
        if (*p == '\n') {
            if (olen > 0 && out[olen - 1] == '\n') {
                /* Collapse multiple blank lines to 1 */
                if (olen < 2 || out[olen - 2] != '\n') out[olen++] = '\n';
            } else {
                out[olen++] = '\n';
            }
            p++;
            continue;
        }
        if (!*p) break;

        /* Find end of line */
        const char *eol = p;
        while (*eol && *eol != '\n') eol++;
        const char *trim_end = eol;
        while (trim_end > p && (trim_end[-1] == ' ' || trim_end[-1] == '\t' || trim_end[-1] == '\r')) {
            trim_end--;
        }

        if (*p == '}' && indent > 0) indent--;

        size_t line_len = (size_t)(trim_end - p);
        size_t need = olen + (size_t)(indent * 4) + line_len + 4;
        if (need >= cap) {
            cap = need * 2;
            out = xrealloc(out, cap);
        }
        for (int i = 0; i < indent * 4; i++) out[olen++] = ' ';
        memcpy(out + olen, p, line_len);
        olen += line_len;
        out[olen++] = '\n';

        if (line_len > 0 && trim_end[-1] == '{') indent++;
        p = (*eol == '\n') ? eol + 1 : eol;
    }
    out[olen] = '\0';
    return out;
}

static int count_unsafe_stmts(const Stmt *st) {
    if (!st) return 0;
    int c = 0;
    if (st->kind == STMT_UNSAFE) c++;
    if (st->kind == STMT_BLOCK) {
        for (size_t i = 0; i < st->u.block.count; i++) c += count_unsafe_stmts(st->u.block.stmts[i]);
    } else if (st->kind == STMT_IF) {
        c += count_unsafe_stmts(st->u.ifs.then_br);
        c += count_unsafe_stmts(st->u.ifs.else_br);
    } else if (st->kind == STMT_WHILE) {
        c += count_unsafe_stmts(st->u.whiles.body);
    } else if (st->kind == STMT_FOR) {
        c += count_unsafe_stmts(st->u.fors.body);
    } else if (st->kind == STMT_UNSAFE) {
        c += count_unsafe_stmts(st->u.unsafe_blk.body);
    }
    return c;
}

int lint_program(const Program *prog) {
    int warnings = 0;
    if (!prog->module_name) {
        worst_warn((SrcLoc){"<module>", 1, 1}, "missing 'module <name>;' declaration");
        warnings++;
    }
    for (size_t i = 0; i < prog->fn_count; i++) {
        const FnDecl *fn = &prog->fns[i];
        int uc = count_unsafe_stmts(fn->body);
        if (uc > 0) {
            worst_warn(fn->loc, "function '%s' contains %d unsafe block(s); audit pointer invariants", fn->name, uc);
            warnings++;
        }
    }
    return warnings;
}
