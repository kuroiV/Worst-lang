#include "worst.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void emit_wasm_indent(FILE *f, int ind) {
    for (int i = 0; i < ind; i++) fputs("  ", f);
}

static bool wasm_type_is_unsigned(const Type *t) {
    if (!t) return false;
    return t->kind == TY_U8 || t->kind == TY_U16 || t->kind == TY_U32 ||
           t->kind == TY_U64 || t->kind == TY_USIZE;
}

static void emit_wasm_expr(FILE *f, const Expr *e) {
    if (!e) {
        fputs("(i64.const 0)", f);
        return;
    }
    switch (e->kind) {
        case EXPR_INT:
            fprintf(f, "(i64.const %lld)", (long long)e->u.int_val);
            break;
        case EXPR_BOOL:
            fprintf(f, "(i64.const %d)", e->u.bool_val ? 1 : 0);
            break;
        case EXPR_IDENT:
            fprintf(f, "(local.get $%s)", e->u.ident.name);
            break;
        case EXPR_CAST:
            emit_wasm_expr(f, e->u.cast.expr);
            break;
        case EXPR_UNARY:
            if (e->u.unary.op == TOK_MINUS) {
                fputs("(i64.sub (i64.const 0) ", f);
                emit_wasm_expr(f, e->u.unary.rhs);
                fputc(')', f);
            } else {
                emit_wasm_expr(f, e->u.unary.rhs);
            }
            break;
        case EXPR_BINARY: {
            TokenKind tok = e->u.binary.op;
            bool uns = wasm_type_is_unsigned(e->u.binary.lhs ? e->u.binary.lhs->type : NULL);
            if (tok == TOK_ANDAND || tok == TOK_OROR) {
                fputs("(if (result i64) ", f);
                fprintf(f, "(i64.%s ", tok == TOK_ANDAND ? "eqz" : "ne");
                emit_wasm_expr(f, e->u.binary.lhs);
                if (tok == TOK_OROR) fputs(" (i64.const 0)", f);
                fputs(") ", f);
                if (tok == TOK_ANDAND) {
                    fputs("(then (i64.const 0)) (else (i64.extend_i32_u (i64.ne ", f);
                } else {
                    fputs("(then (i64.const 1)) (else (i64.extend_i32_u (i64.ne ", f);
                }
                emit_wasm_expr(f, e->u.binary.rhs);
                fputs(" (i64.const 0))))", f);
                fputc(')', f);
                break;
            }
            const char *op = NULL;
            bool comparison = false;
            switch (tok) {
                case TOK_PLUS: op = "i64.add"; break;
                case TOK_MINUS: op = "i64.sub"; break;
                case TOK_STAR: op = "i64.mul"; break;
                case TOK_SLASH: op = uns ? "i64.div_u" : "i64.div_s"; break;
                case TOK_PERCENT: op = uns ? "i64.rem_u" : "i64.rem_s"; break;
                case TOK_AMP: op = "i64.and"; break;
                case TOK_PIPE: op = "i64.or"; break;
                case TOK_CARET: op = "i64.xor"; break;
                case TOK_SHL: op = "i64.shl"; break;
                case TOK_SHR: op = uns ? "i64.shr_u" : "i64.shr_s"; break;
                case TOK_EQEQ: op = "i64.eq"; comparison = true; break;
                case TOK_NEQ: op = "i64.ne"; comparison = true; break;
                case TOK_LT: op = uns ? "i64.lt_u" : "i64.lt_s"; comparison = true; break;
                case TOK_LE: op = uns ? "i64.le_u" : "i64.le_s"; comparison = true; break;
                case TOK_GT: op = uns ? "i64.gt_u" : "i64.gt_s"; comparison = true; break;
                case TOK_GE: op = uns ? "i64.ge_u" : "i64.ge_s"; comparison = true; break;
                default: op = "i64.add"; break;
            }
            if (comparison) fputs("(i64.extend_i32_u ", f);
            fprintf(f, "(%s ", op);
            emit_wasm_expr(f, e->u.binary.lhs);
            fputc(' ', f);
            emit_wasm_expr(f, e->u.binary.rhs);
            fputc(')', f);
            if (comparison) fputc(')', f);
            break;
        }
        case EXPR_CALL: {
            const char *cname = e->u.call.resolved_name
                                    ? e->u.call.resolved_name
                                    : (e->u.call.callee && e->u.call.callee->kind == EXPR_IDENT
                                           ? e->u.call.callee->u.ident.name
                                           : "unknown");
            fprintf(f, "(call $%s", cname);
            for (size_t i = 0; i < e->u.call.arg_count; i++) {
                fputc(' ', f);
                emit_wasm_expr(f, e->u.call.args[i]);
            }
            fputc(')', f);
            break;
        }
        case EXPR_ASSIGN: {
            if (e->u.assign.lhs && e->u.assign.lhs->kind == EXPR_IDENT) {
                fprintf(f, "(local.set $%s ", e->u.assign.lhs->u.ident.name);
                emit_wasm_expr(f, e->u.assign.rhs);
                fputc(')', f);
            } else {
                emit_wasm_expr(f, e->u.assign.rhs);
            }
            break;
        }
        default:
            fputs("(i64.const 0)", f);
            break;
    }
}

static bool count_local_candidates(const Stmt *st, size_t *count) {
    if (!st) return true;
    switch (st->kind) {
        case STMT_BLOCK:
            for (size_t i = 0; i < st->u.block.count; i++) {
                if (!count_local_candidates(st->u.block.stmts[i], count)) return false;
            }
            return true;
        case STMT_LET:
            if (*count == SIZE_MAX) return false;
            (*count)++;
            return true;
        case STMT_IF:
            return count_local_candidates(st->u.ifs.then_br, count) &&
                   count_local_candidates(st->u.ifs.else_br, count);
        case STMT_WHILE:
            return count_local_candidates(st->u.whiles.body, count);
        case STMT_FOR:
            if (*count == SIZE_MAX) return false;
            (*count)++;
            return count_local_candidates(st->u.fors.body, count);
        case STMT_MATCH:
            for (size_t i = 0; i < st->u.match.arm_count; i++) {
                if (!count_local_candidates(st->u.match.arms[i].body, count)) return false;
            }
            return true;
        case STMT_DEFER:
            return count_local_candidates(st->u.defer.stmt, count);
        case STMT_UNSAFE:
            return count_local_candidates(st->u.unsafe_blk.body, count);
        default:
            return true;
    }
}

static void collect_locals(const Stmt *st, const char **names, size_t *count, size_t max_n) {
    if (!st) return;
    switch (st->kind) {
        case STMT_BLOCK:
            for (size_t i = 0; i < st->u.block.count; i++) collect_locals(st->u.block.stmts[i], names, count, max_n);
            break;
        case STMT_LET: {
            int dup = 0;
            for (size_t i = 0; i < *count; i++) {
                if (strcmp(names[i], st->u.let.name) == 0) { dup = 1; break; }
            }
            if (!dup && *count < max_n) names[(*count)++] = st->u.let.name;
            break;
        }
        case STMT_IF:
            collect_locals(st->u.ifs.then_br, names, count, max_n);
            collect_locals(st->u.ifs.else_br, names, count, max_n);
            break;
        case STMT_WHILE:
            collect_locals(st->u.whiles.body, names, count, max_n);
            break;
        case STMT_FOR: {
            int dup = 0;
            for (size_t i = 0; i < *count; i++) {
                if (strcmp(names[i], st->u.fors.var) == 0) { dup = 1; break; }
            }
            if (!dup && *count < max_n) names[(*count)++] = st->u.fors.var;
            collect_locals(st->u.fors.body, names, count, max_n);
            break;
        }
        case STMT_MATCH:
            for (size_t i = 0; i < st->u.match.arm_count; i++) {
                collect_locals(st->u.match.arms[i].body, names, count, max_n);
            }
            break;
        case STMT_DEFER:
            collect_locals(st->u.defer.stmt, names, count, max_n);
            break;
        case STMT_UNSAFE:
            collect_locals(st->u.unsafe_blk.body, names, count, max_n);
            break;
        default:
            break;
    }
}

static void emit_wasm_stmt(FILE *f, const Stmt *st, int ind) {
    if (!st) return;
    switch (st->kind) {
        case STMT_BLOCK:
            for (size_t i = 0; i < st->u.block.count; i++) {
                emit_wasm_stmt(f, st->u.block.stmts[i], ind);
            }
            break;
        case STMT_LET:
            if (st->u.let.init) {
                emit_wasm_indent(f, ind);
                fprintf(f, "(local.set $%s ", st->u.let.name);
                emit_wasm_expr(f, st->u.let.init);
                fputs(")\n", f);
            }
            break;
        case STMT_EXPR:
            emit_wasm_indent(f, ind);
            emit_wasm_expr(f, st->u.expr.expr);
            fputc('\n', f);
            break;
        case STMT_RETURN:
            emit_wasm_indent(f, ind);
            if (st->u.ret.expr) {
                fputs("(return ", f);
                emit_wasm_expr(f, st->u.ret.expr);
                fputs(")\n", f);
            } else {
                fputs("(return)\n", f);
            }
            break;
        case STMT_IF:
            emit_wasm_indent(f, ind);
            fputs("(if (i64.ne ", f);
            emit_wasm_expr(f, st->u.ifs.cond);
            fputs(" (i64.const 0))\n", f);
            emit_wasm_indent(f, ind + 1);
            fputs("(then\n", f);
            emit_wasm_stmt(f, st->u.ifs.then_br, ind + 2);
            emit_wasm_indent(f, ind + 1);
            fputs(")\n", f);
            if (st->u.ifs.else_br) {
                emit_wasm_indent(f, ind + 1);
                fputs("(else\n", f);
                emit_wasm_stmt(f, st->u.ifs.else_br, ind + 2);
                emit_wasm_indent(f, ind + 1);
                fputs(")\n", f);
            }
            emit_wasm_indent(f, ind);
            fputs(")\n", f);
            break;
        case STMT_FOR:
            emit_wasm_indent(f, ind);
            fprintf(f, "(local.set $%s ", st->u.fors.var);
            emit_wasm_expr(f, st->u.fors.lo);
            fputs(")\n", f);
            emit_wasm_indent(f, ind);
            fputs("(block $exit\n", f);
            emit_wasm_indent(f, ind + 1);
            fputs("(loop $hdr\n", f);
            emit_wasm_indent(f, ind + 2);
            fprintf(f, "(br_if $exit (i64.%s (local.get $%s) ",
                    wasm_type_is_unsigned(st->u.fors.lo ? st->u.fors.lo->type : NULL)
                        ? "ge_u" : "ge_s", st->u.fors.var);
            emit_wasm_expr(f, st->u.fors.hi);
            fputs("))\n", f);
            emit_wasm_stmt(f, st->u.fors.body, ind + 2);
            emit_wasm_indent(f, ind + 2);
            fprintf(f, "(local.set $%s (i64.add (local.get $%s) (i64.const 1)))\n", st->u.fors.var, st->u.fors.var);
            emit_wasm_indent(f, ind + 2);
            fputs("(br $hdr)\n", f);
            emit_wasm_indent(f, ind + 1);
            fputs(")\n", f);
            emit_wasm_indent(f, ind);
            fputs(")\n", f);
            break;
        case STMT_WHILE:
            emit_wasm_indent(f, ind);
            fputs("(block $wexit\n", f);
            emit_wasm_indent(f, ind + 1);
            fputs("(loop $whdr\n", f);
            emit_wasm_indent(f, ind + 2);
            fputs("(br_if $wexit (i64.eqz ", f);
            emit_wasm_expr(f, st->u.whiles.cond);
            fputs("))\n", f);
            emit_wasm_stmt(f, st->u.whiles.body, ind + 2);
            emit_wasm_indent(f, ind + 2);
            fputs("(br $whdr)\n", f);
            emit_wasm_indent(f, ind + 1);
            fputs(")\n", f);
            emit_wasm_indent(f, ind);
            fputs(")\n", f);
            break;
        case STMT_UNSAFE:
            emit_wasm_stmt(f, st->u.unsafe_blk.body, ind);
            break;
        default:
            break;
    }
}


static bool wasm_call_is_supported(const Program *prog, const Expr *e) {
    const char *name = e->u.call.resolved_name
                           ? e->u.call.resolved_name
                           : e->u.call.callee->u.ident.name;
    /* The only runtime import currently emitted by this backend. */
    if (strcmp(name, "println_i64") == 0) return true;
    for (size_t i = 0; i < prog->fn_count; i++) {
        const FnDecl *fn = &prog->fns[i];
        char method_name[512];
        const char *decl_name = fn->name;
        if (fn->impl_type) {
            int n = snprintf(method_name, sizeof(method_name), "%s__%s",
                             fn->impl_type, fn->name);
            if (n < 0 || (size_t)n >= sizeof(method_name)) continue;
            decl_name = method_name;
        }
        if (strcmp(name, decl_name) == 0)
            return !fn->is_extern && fn->body != NULL;
    }
    return false;
}

static bool wasm_validate_expr(const Program *prog, const Expr *e) {
    if (!e) return true;
    switch (e->kind) {
        case EXPR_INT: case EXPR_BOOL: case EXPR_IDENT:
            return true;
        case EXPR_UNARY:
            return e->u.unary.op == TOK_MINUS && wasm_validate_expr(prog, e->u.unary.rhs);
        case EXPR_BINARY:
            switch (e->u.binary.op) {
                case TOK_PLUS: case TOK_MINUS: case TOK_STAR: case TOK_SLASH:
                case TOK_PERCENT: case TOK_AMP: case TOK_PIPE: case TOK_CARET:
                case TOK_SHL: case TOK_SHR: case TOK_EQEQ: case TOK_NEQ:
                case TOK_LT: case TOK_LE: case TOK_GT: case TOK_GE:
                case TOK_ANDAND: case TOK_OROR: break;
                default: return false;
            }
            return wasm_validate_expr(prog, e->u.binary.lhs) && wasm_validate_expr(prog, e->u.binary.rhs);
        case EXPR_CALL:
            if (!e->u.call.callee || e->u.call.callee->kind != EXPR_IDENT ||
                !wasm_call_is_supported(prog, e)) return false;
            for (size_t i = 0; i < e->u.call.arg_count; i++)
                if (!wasm_validate_expr(prog, e->u.call.args[i])) return false;
            return true;
        case EXPR_ASSIGN:
            return e->u.assign.op == TOK_EQ && e->u.assign.lhs &&
                   e->u.assign.lhs->kind == EXPR_IDENT &&
                   wasm_validate_expr(prog, e->u.assign.rhs);
        default: return false;
    }
}

static bool wasm_validate_stmt(const Program *prog, const Stmt *st) {
    if (!st) return true;
    switch (st->kind) {
        case STMT_BLOCK:
            for (size_t i = 0; i < st->u.block.count; i++)
                if (!wasm_validate_stmt(prog, st->u.block.stmts[i])) return false;
            return true;
        case STMT_LET: return wasm_validate_expr(prog, st->u.let.init);
        case STMT_EXPR: return wasm_validate_expr(prog, st->u.expr.expr);
        case STMT_RETURN: return wasm_validate_expr(prog, st->u.ret.expr);
        case STMT_IF:
            return wasm_validate_expr(prog, st->u.ifs.cond) &&
                   wasm_validate_stmt(prog, st->u.ifs.then_br) &&
                   wasm_validate_stmt(prog, st->u.ifs.else_br);
        case STMT_WHILE:
            return wasm_validate_expr(prog, st->u.whiles.cond) &&
                   wasm_validate_stmt(prog, st->u.whiles.body);
        case STMT_FOR:
            return wasm_validate_expr(prog, st->u.fors.lo) &&
                   wasm_validate_expr(prog, st->u.fors.hi) &&
                   wasm_validate_stmt(prog, st->u.fors.body);
        case STMT_UNSAFE: return wasm_validate_stmt(prog, st->u.unsafe_blk.body);
        default: return false;
    }
}

bool codegen_wasm(const Program *prog, const char *out_wat_path) {
    for (size_t i = 0; i < prog->fn_count; i++) {
        const FnDecl *fn = &prog->fns[i];
        if (fn->impl_type) {
            fprintf(stderr, "WORST WASM backend: method '%s' is not supported yet\\n", fn->name);
            remove(out_wat_path);
            return false;
        }
        if (!fn->is_extern && fn->body && !wasm_validate_stmt(prog, fn->body)) {
            fprintf(stderr, "WORST WASM backend: function '%s' uses an unsupported construct\n", fn->name);
            remove(out_wat_path);
            return false;
        }
    }
    FILE *f = fopen(out_wat_path, "w");
    if (!f) return false;

    fprintf(f, ";; Generated by WORST %s WebAssembly Text (WAT) backend\n", WORST_VERSION);
    fprintf(f, "(module\n");
    fprintf(f, "  (import \"worst_env\" \"println_i64\" (func $println_i64 (param i64)))\n");
    fprintf(f, "  (memory (export \"memory\") 1)\n");

    for (size_t i = 0; i < prog->fn_count; i++) {
        const FnDecl *fn = &prog->fns[i];
        if (fn->is_extern || !fn->body) continue;
        fprintf(f, "  (func $%s (export \"%s\")", fn->name, fn->name);
        for (size_t p = 0; p < fn->param_count; p++) {
            fprintf(f, " (param $%s i64)", fn->params[p].name);
        }
        bool is_void = (fn->ret_type && fn->ret_type->kind == TY_VOID);
        if (!is_void) fputs(" (result i64)", f);
        fputc('\n', f);

        size_t local_cap = 0;
        if (!count_local_candidates(fn->body, &local_cap) ||
            local_cap > SIZE_MAX / sizeof(const char *)) {
            fprintf(stderr, "error: too many locals for WASM code generation\n");
            fclose(f);
            return false;
        }
        const char **locals = calloc(local_cap ? local_cap : 1, sizeof(const char *));
        if (!locals) {
            fprintf(stderr, "error: out of memory collecting WASM locals\n");
            fclose(f);
            return false;
        }
        size_t lcount = 0;
        collect_locals(fn->body, locals, &lcount, local_cap);

        /* WAT identifiers are function-wide. WORST permits lexical shadowing,
         * but this backend currently addresses locals by source name. Reject
         * collisions rather than silently aliasing distinct variables. */
        bool local_name_collision = (lcount != local_cap);
        for (size_t l = 0; l < lcount && !local_name_collision; l++) {
            for (size_t p = 0; p < fn->param_count; p++) {
                if (strcmp(locals[l], fn->params[p].name) == 0) {
                    local_name_collision = true;
                    break;
                }
            }
        }
        if (local_name_collision) {
            fprintf(stderr, "WORST WASM backend: function '%s' has shadowed local names unsupported by this backend\\n", fn->name);
            free(locals);
            fclose(f);
            remove(out_wat_path);
            return false;
        }
        for (size_t l = 0; l < lcount; l++) {
            fprintf(f, "    (local $%s i64)\n", locals[l]);
        }
        free(locals);
        emit_wasm_stmt(f, fn->body, 2);
        if (!is_void) fputs("    (i64.const 0)\n", f);
        fputs("  )\n", f);
    }

    fprintf(f, ")\n");
    fclose(f);
    return true;
}
