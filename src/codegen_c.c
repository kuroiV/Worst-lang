#include "worst.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <limits.h>
#include <unistd.h>

typedef struct {
    Expr *call;
    int *ids;
    Type **types;
    size_t count;
} CallTemps;

typedef struct {
    FILE *out;
    const Program *prog;
    int tmp_seq;
    Stmt **defers;
    size_t defer_count;
    CallTemps *call_tmps;
    size_t call_tmp_count;
    size_t call_tmp_cap;
    size_t defer_cap;
} CGC;

static size_t cgc_grow_capacity(size_t current, size_t initial, size_t element_size) {
    if (element_size == 0 || current > SIZE_MAX / element_size ||
        (current != 0 && current > SIZE_MAX / 2)) {
        fprintf(stderr, "fatal: C codegen buffer capacity overflow\n");
        exit(1);
    }
    size_t next = current == 0 ? initial : current * 2;
    if (next == 0 || next > SIZE_MAX / element_size) {
        fprintf(stderr, "fatal: C codegen buffer capacity overflow\n");
        exit(1);
    }
    return next;
}

static void emit_c_type(FILE *out, const Type *t, const char *name) {
    if (!t) {
        fprintf(out, "void %s", name ? name : "");
        return;
    }
    switch (t->kind) {
        case TY_VOID:  fprintf(out, "void"); break;
        case TY_BOOL:  fprintf(out, "bool"); break;
        case TY_I8:    fprintf(out, "int8_t"); break;
        case TY_I16:   fprintf(out, "int16_t"); break;
        case TY_I32:   fprintf(out, "int32_t"); break;
        case TY_I64:   fprintf(out, "int64_t"); break;
        case TY_U8:    fprintf(out, "uint8_t"); break;
        case TY_U16:   fprintf(out, "uint16_t"); break;
        case TY_U32:   fprintf(out, "uint32_t"); break;
        case TY_U64:   fprintf(out, "uint64_t"); break;
        case TY_USIZE: fprintf(out, "size_t"); break;
        case TY_F32:   fprintf(out, "float"); break;
        case TY_F64:   fprintf(out, "double"); break;
        case TY_STR:   fprintf(out, "worst_str"); break;
        case TY_PTR:
        case TY_REF:
            emit_c_type(out, t->elem, NULL);
            fprintf(out, " *");
            break;
        case TY_SLICE:
            fprintf(out, "worst_slice");
            break;
        case TY_STRUCT:
        case TY_ENUM:
            fprintf(out, "%s", t->name);
            break;
        case TY_ARRAY:
            emit_c_type(out, t->elem, NULL);
            if (name && *name) fprintf(out, " %s[%zu]", name, t->array_len);
            else fprintf(out, " (*)[%zu]", t->array_len);
            return;
        default:
            fprintf(out, "int64_t");
            break;
    }
    if (name && *name) fprintf(out, " %s", name);
}

static void emit_c_expr(CGC *c, Expr *e);
static void emit_c_stmt(CGC *c, Stmt *st, int indent);

static void register_expr_temps(CGC *c, Expr *e);

static void register_stmt_temps(CGC *c, Stmt *st) {
    if (!st) return;
    switch (st->kind) {
        case STMT_BLOCK:
            for (size_t i = 0; i < st->u.block.count; i++) register_stmt_temps(c, st->u.block.stmts[i]);
            break;
        case STMT_LET: register_expr_temps(c, st->u.let.init); break;
        case STMT_EXPR: register_expr_temps(c, st->u.expr.expr); break;
        case STMT_RETURN: register_expr_temps(c, st->u.ret.expr); break;
        case STMT_IF:
            register_expr_temps(c, st->u.ifs.cond);
            register_stmt_temps(c, st->u.ifs.then_br);
            register_stmt_temps(c, st->u.ifs.else_br);
            break;
        case STMT_WHILE:
            register_expr_temps(c, st->u.whiles.cond);
            register_stmt_temps(c, st->u.whiles.body);
            break;
        case STMT_FOR:
            register_expr_temps(c, st->u.fors.lo);
            register_expr_temps(c, st->u.fors.hi);
            register_stmt_temps(c, st->u.fors.body);
            break;
        case STMT_MATCH:
            register_expr_temps(c, st->u.match.scrutinee);
            for (size_t i = 0; i < st->u.match.arm_count; i++) register_stmt_temps(c, st->u.match.arms[i].body);
            break;
        case STMT_DEFER: register_stmt_temps(c, st->u.defer.stmt); break;
        case STMT_UNSAFE: register_stmt_temps(c, st->u.unsafe_blk.body); break;
        default: break;
    }
}

static void add_call_temps(CGC *c, Expr *call, bool method) {
    size_t arg_count = method ? call->u.mcall.arg_count : call->u.call.arg_count;
    if (method && arg_count == SIZE_MAX) {
        fprintf(stderr, "fatal: too many C call arguments\n");
        exit(1);
    }
    size_t count = method ? arg_count + 1 : arg_count;
    if (count == 0) return;
    if (count > (size_t)INT_MAX - (size_t)c->tmp_seq ||
        count > SIZE_MAX / sizeof(int) || count > SIZE_MAX / sizeof(Type *)) {
        fprintf(stderr, "fatal: C call temporary count overflow\n");
        exit(1);
    }
    if (c->call_tmp_count >= c->call_tmp_cap) {
        c->call_tmp_cap = cgc_grow_capacity(c->call_tmp_cap, 8, sizeof(CallTemps));
        c->call_tmps = xrealloc(c->call_tmps, c->call_tmp_cap * sizeof(CallTemps));
    }
    CallTemps *entry = &c->call_tmps[c->call_tmp_count++];
    entry->call = call;
    entry->count = count;
    entry->ids = xmalloc(count * sizeof(int));
    entry->types = xmalloc(count * sizeof(Type *));
    for (size_t i = 0; i < count; i++) {
        entry->ids[i] = c->tmp_seq++;
        if (method && i == 0) {
            Expr *recv = call->u.mcall.recv;
            entry->types[i] = call->u.mcall.auto_ref ? type_ptr(recv->type, call->u.mcall.auto_ref_mut) : recv->type;
        } else {
            Expr *arg = method ? call->u.mcall.args[i - 1] : call->u.call.args[i];
            entry->types[i] = arg->type && arg->type->kind == TY_ARRAY
                ? type_ptr(arg->type->elem, false) : arg->type;
        }
    }
}

static CallTemps *find_call_temps(CGC *c, Expr *call) {
    for (size_t i = 0; i < c->call_tmp_count; i++) {
        if (c->call_tmps[i].call == call) return &c->call_tmps[i];
    }
    return NULL;
}

static void register_expr_temps(CGC *c, Expr *e) {
    if (!e) return;
    switch (e->kind) {
        case EXPR_UNARY: register_expr_temps(c, e->u.unary.rhs); break;
        case EXPR_BINARY:
            register_expr_temps(c, e->u.binary.lhs);
            register_expr_temps(c, e->u.binary.rhs);
            break;
        case EXPR_CALL:
            add_call_temps(c, e, false);
            register_expr_temps(c, e->u.call.callee);
            for (size_t i = 0; i < e->u.call.arg_count; i++) register_expr_temps(c, e->u.call.args[i]);
            break;
        case EXPR_METHOD_CALL:
            add_call_temps(c, e, true);
            register_expr_temps(c, e->u.mcall.recv);
            for (size_t i = 0; i < e->u.mcall.arg_count; i++) register_expr_temps(c, e->u.mcall.args[i]);
            break;
        case EXPR_FIELD: register_expr_temps(c, e->u.field.obj); break;
        case EXPR_INDEX:
            register_expr_temps(c, e->u.index.arr);
            register_expr_temps(c, e->u.index.idx);
            break;
        case EXPR_SLICE:
            register_expr_temps(c, e->u.slice.arr);
            register_expr_temps(c, e->u.slice.lo);
            register_expr_temps(c, e->u.slice.hi);
            break;
        case EXPR_STRUCT_LIT:
            for (size_t i = 0; i < e->u.struct_lit.field_count; i++) register_expr_temps(c, e->u.struct_lit.fields[i].val);
            break;
        case EXPR_ARRAY_LIT:
            for (size_t i = 0; i < e->u.array_lit.elem_count; i++) register_expr_temps(c, e->u.array_lit.elems[i]);
            break;
        case EXPR_CAST: register_expr_temps(c, e->u.cast.expr); break;
        case EXPR_ENUM_INIT: register_expr_temps(c, e->u.enum_init.payload); break;
        case EXPR_ASSIGN:
            register_expr_temps(c, e->u.assign.lhs);
            register_expr_temps(c, e->u.assign.rhs);
            break;
        default: break;
    }
}

static void free_call_temps(CGC *c) {
    for (size_t i = 0; i < c->call_tmp_count; i++) {
        free(c->call_tmps[i].ids);
        free(c->call_tmps[i].types);
    }
    free(c->call_tmps);
    c->call_tmps = NULL;
    c->call_tmp_count = 0;
    c->call_tmp_cap = 0;
}

static void pad(FILE *out, int indent) {
    for (int i = 0; i < indent; i++) fputs("    ", out);
}

static void emit_c_str_lit(FILE *out, const char *s) {
    fputc('"', out);
    for (const char *p = s; *p; p++) {
        if (*p == '\n') fputs("\n", out);
        else if (*p == '\t') fputs("\\t", out);
        else if (*p == '"') fputs("\\\"", out);
        else if (*p == '\\') fputs("\\\\", out);
        else fputc(*p, out);
    }
    fputc('"', out);
}

static void emit_c_expr(CGC *c, Expr *e) {
    if (!e) return;
    FILE *out = c->out;
    switch (e->kind) {
        case EXPR_INT:
            fprintf(out, "%lldLL", (long long)e->u.int_val);
            break;
        case EXPR_FLOAT:
            fprintf(out, "%.17g", e->u.float_val);
            break;
        case EXPR_BOOL:
            fprintf(out, "%s", e->u.bool_val ? "true" : "false");
            break;
        case EXPR_STR:
            fprintf(out, "((worst_str){ .ptr = (const uint8_t *)");
            emit_c_str_lit(out, e->u.str_val);
            fprintf(out, ", .len = %zu })", strlen(e->u.str_val));
            break;
        case EXPR_IDENT:
            fprintf(out, "%s", e->u.ident.name);
            break;
        case EXPR_UNARY:
            if (e->u.unary.op == TOK_AMP || e->u.unary.op == TOK_KW_MUT) {
                fprintf(out, "(&(");
                emit_c_expr(c, e->u.unary.rhs);
                fprintf(out, "))");
            } else if (e->u.unary.op == TOK_STAR) {
                fprintf(out, "(*(");
                emit_c_expr(c, e->u.unary.rhs);
                fprintf(out, "))");
            } else {
                const char *op = "-";
                if (e->u.unary.op == TOK_BANG) op = "!";
                else if (e->u.unary.op == TOK_TILDE) op = "~";
                fprintf(out, "(%s(", op);
                emit_c_expr(c, e->u.unary.rhs);
                fprintf(out, "))");
            }
            break;
        case EXPR_BINARY: {
            const char *op = "+";
            switch (e->u.binary.op) {
                case TOK_PLUS: op = "+"; break;
                case TOK_MINUS: op = "-"; break;
                case TOK_STAR: op = "*"; break;
                case TOK_SLASH: op = "/"; break;
                case TOK_PERCENT: op = "%"; break;
                case TOK_AMP: op = "&"; break;
                case TOK_PIPE: op = "|"; break;
                case TOK_CARET: op = "^"; break;
                case TOK_SHL: op = "<<"; break;
                case TOK_SHR: op = ">>"; break;
                case TOK_EQEQ: op = "=="; break;
                case TOK_NEQ: op = "!="; break;
                case TOK_LT: op = "<"; break;
                case TOK_LE: op = "<="; break;
                case TOK_GT: op = ">"; break;
                case TOK_GE: op = ">="; break;
                case TOK_ANDAND: op = "&&"; break;
                case TOK_OROR: op = "||"; break;
                default: break;
            }
            fprintf(out, "(");
            emit_c_expr(c, e->u.binary.lhs);
            fprintf(out, " %s ", op);
            emit_c_expr(c, e->u.binary.rhs);
            fprintf(out, ")");
            break;
        }
        case EXPR_ASSIGN: {
            if (e->type && e->type->kind == TY_ARRAY && e->u.assign.op == TOK_EQ) {
                fprintf(out, "memcpy(&(");
                emit_c_expr(c, e->u.assign.lhs);
                fprintf(out, "), &(");
                emit_c_expr(c, e->u.assign.rhs);
                fprintf(out, "), sizeof(");
                emit_c_expr(c, e->u.assign.lhs);
                fprintf(out, "))");
                break;
            }
            const char *op = "=";
            if (e->u.assign.op == TOK_PLUSEQ) op = "+=";
            else if (e->u.assign.op == TOK_MINUSEQ) op = "-=";
            else if (e->u.assign.op == TOK_STAREQ) op = "*=";
            else if (e->u.assign.op == TOK_SLASHEQ) op = "/=";
            fprintf(out, "(");
            emit_c_expr(c, e->u.assign.lhs);
            fprintf(out, " %s ", op);
            emit_c_expr(c, e->u.assign.rhs);
            fprintf(out, ")");
            break;
        }
        case EXPR_CALL: {
            const char *cname = e->u.call.resolved_name ? e->u.call.resolved_name : e->u.call.callee->u.ident.name;
            if (strcmp(cname, "print_str") == 0) cname = "worst_print_str";
            else if (strcmp(cname, "println_str") == 0) cname = "worst_println_str";
            else if (strcmp(cname, "print_i64") == 0) cname = "worst_print_i64";
            else if (strcmp(cname, "println_i64") == 0) cname = "worst_println_i64";
            else if (strcmp(cname, "print_f64") == 0) cname = "worst_print_f64";
            else if (strcmp(cname, "println_f64") == 0) cname = "worst_println_f64";
            else if (strcmp(cname, "alloc_bytes") == 0) cname = "worst_alloc_bytes";
            else if (strcmp(cname, "free_bytes") == 0) cname = "worst_free_bytes";
            else if (strcmp(cname, "panic") == 0) cname = "worst_panic";
            else if (strcmp(cname, "clock_ns") == 0) cname = "worst_clock_ns";
            else if (strcmp(cname, "fs_exists") == 0) cname = "worst_fs_exists";
            else if (strcmp(cname, "fs_size") == 0) cname = "worst_fs_size";
            else if (strcmp(cname, "fs_write_bytes") == 0) cname = "worst_fs_write_bytes";
            else if (strcmp(cname, "fs_read_bytes") == 0) cname = "worst_fs_read_bytes";
            else if (strcmp(cname, "fs_remove") == 0) cname = "worst_fs_remove";
            else if (strcmp(cname, "num_cpus") == 0) cname = "worst_num_cpus";
            else if (strcmp(cname, "atomic_load_i64") == 0) cname = "worst_atomic_load_i64";
            else if (strcmp(cname, "atomic_store_i64") == 0) cname = "worst_atomic_store_i64";
            else if (strcmp(cname, "atomic_add_i64") == 0) cname = "worst_atomic_add_i64";
            else if (strcmp(cname, "atomic_cas_i64") == 0) cname = "worst_atomic_cas_i64";
            else if (strcmp(cname, "thread_id") == 0) cname = "worst_thread_id";
            else if (strcmp(cname, "par_sum_i64") == 0) cname = "worst_par_sum_i64";
            else if (strcmp(cname, "par_matmul_f64") == 0) cname = "worst_par_matmul_f64";
            else if (strcmp(cname, "tcp_listen") == 0) cname = "worst_tcp_listen";
            else if (strcmp(cname, "tcp_accept") == 0) cname = "worst_tcp_accept";
            else if (strcmp(cname, "tcp_connect_loopback") == 0) cname = "worst_tcp_connect_loopback";
            else if (strcmp(cname, "net_send") == 0) cname = "worst_net_send";
            else if (strcmp(cname, "net_recv") == 0) cname = "worst_net_recv";
            else if (strcmp(cname, "net_close") == 0) cname = "worst_net_close";
            CallTemps *temps = find_call_temps(c, e);
            if (temps) {
                fputc('(', out);
                for (size_t i = 0; i < temps->count; i++) {
                    fprintf(out, "(_worst_arg_tmp_%d = ", temps->ids[i]);
                    emit_c_expr(c, e->u.call.args[i]);
                    fputs("), ", out);
                }
            }
            fprintf(out, "%s(", cname);
            for (size_t i = 0; i < e->u.call.arg_count; i++) {
                if (i > 0) fputs(", ", out);
                if (temps) fprintf(out, "_worst_arg_tmp_%d", temps->ids[i]);
                else emit_c_expr(c, e->u.call.args[i]);
            }
            fputc(')', out);
            if (temps) fputc(')', out);
            break;
        }
        case EXPR_METHOD_CALL: {
            CallTemps *temps = find_call_temps(c, e);
            if (temps) {
                fputc('(', out);
                fprintf(out, "(_worst_arg_tmp_%d = ", temps->ids[0]);
                if (e->u.mcall.auto_ref) fputc('&', out);
                emit_c_expr(c, e->u.mcall.recv);
                fputs("), ", out);
                for (size_t i = 0; i < e->u.mcall.arg_count; i++) {
                    fprintf(out, "(_worst_arg_tmp_%d = ", temps->ids[i + 1]);
                    emit_c_expr(c, e->u.mcall.args[i]);
                    fputs("), ", out);
                }
            }
            fprintf(out, "%s(", e->u.mcall.resolved_name);
            if (temps) fprintf(out, "_worst_arg_tmp_%d", temps->ids[0]);
            else {
                if (e->u.mcall.auto_ref) fputc('&', out);
                emit_c_expr(c, e->u.mcall.recv);
            }
            for (size_t i = 0; i < e->u.mcall.arg_count; i++) {
                fputs(", ", out);
                if (temps) fprintf(out, "_worst_arg_tmp_%d", temps->ids[i + 1]);
                else emit_c_expr(c, e->u.mcall.args[i]);
            }
            fputc(')', out);
            if (temps) fputc(')', out);
            break;
        }
        case EXPR_FIELD: {
            Type *ot = e->u.field.obj->type;
            if (ot && ot->kind == TY_REF) ot = ot->elem;
            if (ot && ot->kind == TY_ARRAY && strcmp(e->u.field.field, "len") == 0) {
                fprintf(out, "%zuULL", ot->array_len);
                break;
            }
            emit_c_expr(c, e->u.field.obj);
            fprintf(out, "%s%s", e->u.field.is_deref ? "->" : ".", e->u.field.field);
            break;
        }
        case EXPR_INDEX: {
            Type *at = e->u.index.arr->type;
            if (at->kind == TY_ARRAY) {
                emit_c_expr(c, e->u.index.arr);
                fprintf(out, "[worst_bounds_check((size_t)(");
                emit_c_expr(c, e->u.index.idx);
                fprintf(out, "), %zu)]", at->array_len);
            } else if (at->kind == TY_SLICE) {
                fprintf(out, "((");
                emit_c_type(out, at->elem, NULL);
                fprintf(out, " *)(");
                emit_c_expr(c, e->u.index.arr);
                fprintf(out, ".ptr))[worst_bounds_check((size_t)(");
                emit_c_expr(c, e->u.index.idx);
                fprintf(out, "), ");
                emit_c_expr(c, e->u.index.arr);
                fprintf(out, ".len)]");
            } else if (at->kind == TY_STR) {
                emit_c_expr(c, e->u.index.arr);
                fprintf(out, ".ptr[worst_bounds_check((size_t)(");
                emit_c_expr(c, e->u.index.idx);
                fprintf(out, "), ");
                emit_c_expr(c, e->u.index.arr);
                fprintf(out, ".len)]");
            } else {
                emit_c_expr(c, e->u.index.arr);
                fputc('[', out);
                emit_c_expr(c, e->u.index.idx);
                fputc(']', out);
            }
            break;
        }
        case EXPR_SLICE: {
            Type *at = e->u.slice.arr->type;
            fputs("worst_slice_make((void *)(", out);
            emit_c_expr(c, e->u.slice.arr);
            if (at->kind == TY_SLICE || at->kind == TY_STR) fputs(".ptr", out);
            fputs("), (size_t)(", out);
            emit_c_expr(c, e->u.slice.lo);
            fputs("), (size_t)(", out);
            emit_c_expr(c, e->u.slice.hi);
            if (at->kind == TY_ARRAY) fprintf(out, "), %zu, ", at->array_len);
            else {
                fputs("), ", out);
                emit_c_expr(c, e->u.slice.arr);
                fputs(".len, ", out);
            }
            fprintf(out, "%zu)", at->kind == TY_STR ? (size_t)1 : (at->elem ? at->elem->size : (size_t)0));
            break;
        }
        case EXPR_STRUCT_LIT:
            fprintf(out, "((%s){ ", e->u.struct_lit.name);
            for (size_t i = 0; i < e->u.struct_lit.field_count; i++) {
                if (i > 0) fputs(", ", out);
                fprintf(out, ".%s = ", e->u.struct_lit.fields[i].name);
                emit_c_expr(c, e->u.struct_lit.fields[i].val);
            }
            fputs(" })", out);
            break;
        case EXPR_ARRAY_LIT:
            fputs("{ ", out);
            for (size_t i = 0; i < e->u.array_lit.elem_count; i++) {
                if (i > 0) fputs(", ", out);
                emit_c_expr(c, e->u.array_lit.elems[i]);
            }
            fputs(" }", out);
            break;
        case EXPR_CAST:
            fputs("((", out);
            emit_c_type(out, e->type, NULL);
            fputs(")(", out);
            emit_c_expr(c, e->u.cast.expr);
            fputs("))", out);
            break;
        case EXPR_SIZEOF:
            fprintf(out, "sizeof(");
            emit_c_type(out, e->u.size_of.resolved_type, NULL);
            fputc(')', out);
            break;
        case EXPR_ENUM_INIT:
            fprintf(out, "((%s){ .tag = %d", e->u.enum_init.enum_name, e->u.enum_init.tag_val);
            if (e->u.enum_init.payload) {
                fprintf(out, ", .payload.%s = ", e->u.enum_init.variant_name);
                emit_c_expr(c, e->u.enum_init.payload);
            }
            fputs(" })", out);
            break;
    }
}

static void emit_c_stmt(CGC *c, Stmt *st, int indent) {
    if (!st) return;
    FILE *out = c->out;
    switch (st->kind) {
        case STMT_BLOCK: {
            pad(out, indent);
            fputs("{\n", out);
            if (indent == 0) {
                for (size_t i = 0; i < c->call_tmp_count; i++) {
                    for (size_t j = 0; j < c->call_tmps[i].count; j++) {
                        pad(out, indent + 1);
                        emit_c_type(out, c->call_tmps[i].types[j], NULL);
                        fprintf(out, " _worst_arg_tmp_%d;\n", c->call_tmps[i].ids[j]);
                    }
                }
            }
            size_t saved = c->defer_count;
            for (size_t i = 0; i < st->u.block.count; i++) {
                emit_c_stmt(c, st->u.block.stmts[i], indent + 1);
            }
            while (c->defer_count > saved) {
                emit_c_stmt(c, c->defers[--c->defer_count], indent + 1);
            }
            pad(out, indent);
            fputs("}\n", out);
            break;
        }
        case STMT_LET:
            pad(out, indent);
            emit_c_type(out, st->u.let.resolved_type, st->u.let.name);
            if (st->u.let.init) {
                fputs(" = ", out);
                emit_c_expr(c, st->u.let.init);
            }
            fputs(";\n", out);
            break;
        case STMT_EXPR:
            pad(out, indent);
            emit_c_expr(c, st->u.expr.expr);
            fputs(";\n", out);
            break;
        case STMT_RETURN:
            if (c->defer_count > 0 && st->u.ret.expr) {
                int tid = c->tmp_seq++;
                pad(out, indent);
                emit_c_type(out, st->u.ret.expr->type, NULL);
                fprintf(out, " _ret_%d = ", tid);
                emit_c_expr(c, st->u.ret.expr);
                fputs(";\n", out);
                for (size_t i = c->defer_count; i > 0; i--) {
                    emit_c_stmt(c, c->defers[i - 1], indent);
                }
                pad(out, indent);
                fprintf(out, "return _ret_%d;\n", tid);
            } else {
                for (size_t i = c->defer_count; i > 0; i--) {
                    emit_c_stmt(c, c->defers[i - 1], indent);
                }
                pad(out, indent);
                fputs("return", out);
                if (st->u.ret.expr) {
                    fputc(' ', out);
                    emit_c_expr(c, st->u.ret.expr);
                }
                fputs(";\n", out);
            }
            break;
        case STMT_IF:
            pad(out, indent);
            fputs("if (", out);
            emit_c_expr(c, st->u.ifs.cond);
            fputs(")\n", out);
            emit_c_stmt(c, st->u.ifs.then_br, indent);
            if (st->u.ifs.else_br) {
                pad(out, indent);
                fputs("else\n", out);
                emit_c_stmt(c, st->u.ifs.else_br, indent);
            }
            break;
        case STMT_WHILE:
            pad(out, indent);
            fputs("while (", out);
            emit_c_expr(c, st->u.whiles.cond);
            fputs(")\n", out);
            emit_c_stmt(c, st->u.whiles.body, indent);
            break;
        case STMT_FOR:
            pad(out, indent);
            fprintf(out, "for (int64_t %s = ", st->u.fors.var);
            emit_c_expr(c, st->u.fors.lo);
            fprintf(out, ", _end_%s = ", st->u.fors.var);
            emit_c_expr(c, st->u.fors.hi);
            fprintf(out, "; %s < _end_%s; %s++)\n", st->u.fors.var, st->u.fors.var, st->u.fors.var);
            emit_c_stmt(c, st->u.fors.body, indent);
            break;
        case STMT_MATCH: {
            int tid = c->tmp_seq++;
            pad(out, indent);
            emit_c_type(out, st->u.match.scrutinee->type, NULL);
            fprintf(out, " _m_%d = ", tid);
            emit_c_expr(c, st->u.match.scrutinee);
            fputs(";\n", out);
            for (size_t i = 0; i < st->u.match.arm_count; i++) {
                MatchArm *arm = &st->u.match.arms[i];
                pad(out, indent);
                if (i > 0) fputs("else ", out);
                if (arm->is_wildcard) {
                    fputs("{\n", out);
                } else {
                    fprintf(out, "if (_m_%d.tag == %d) {\n", tid, arm->tag_val);
                    if (arm->bind_name) {
                        pad(out, indent + 1);
                        Type *et = st->u.match.scrutinee->type;
                        Type *pt = type_prim(TY_I64);
                        for (size_t v = 0; v < et->variant_count; v++) {
                            if (strcmp(et->variants[v].name, arm->variant_name) == 0 && et->variants[v].payload) {
                                pt = et->variants[v].payload;
                                break;
                            }
                        }
                        emit_c_type(out, pt, arm->bind_name);
                        fprintf(out, " = _m_%d.payload.%s;\n", tid, arm->variant_name);
                    }
                }
                emit_c_stmt(c, arm->body, indent + 1);
                pad(out, indent);
                fputs("}\n", out);
            }
            break;
        }
        case STMT_BREAK:
            pad(out, indent);
            fputs("break;\n", out);
            break;
        case STMT_CONTINUE:
            pad(out, indent);
            fputs("continue;\n", out);
            break;
        case STMT_DEFER:
            if (c->defer_count == SIZE_MAX / sizeof(Stmt *)) {
                fprintf(stderr, "fatal: too many deferred statements\n");
                exit(1);
            }
            if (c->defer_count >= c->defer_cap) {
                c->defer_cap = cgc_grow_capacity(c->defer_cap, 8, sizeof(Stmt *));
                c->defers = xrealloc(c->defers, c->defer_cap * sizeof(Stmt *));
            }
            c->defers[c->defer_count++] = st->u.defer.stmt;
            break;
        case STMT_UNSAFE:
            emit_c_stmt(c, st->u.unsafe_blk.body, indent);
            break;
    }
}

bool codegen_c(const Program *prog, const char *out_c_path) {
    FILE *f = fopen(out_c_path, "w");
    if (!f) return false;
    CGC c = {0};
    c.out = f;
    c.prog = prog;

    fputs("/* Generated by WORST Stage 0 C11 Backend */\n", f);
    fputs("#include \"worst_rt.h\"\n#include <string.h>\n\n", f);

    /* Forward declarations for structs */
    for (size_t i = 0; i < prog->struct_count; i++) {
        fprintf(f, "typedef struct %s %s;\n", prog->structs[i].name, prog->structs[i].name);
    }
    fputc('\n', f);

    /* Struct definitions */
    for (size_t i = 0; i < prog->struct_count; i++) {
        const StructDecl *sd = &prog->structs[i];
        fprintf(f, "struct %s {\n", sd->name);
        for (size_t j = 0; j < sd->field_count; j++) {
            fputs("    ", f);
            emit_c_type(f, sd->resolved_type->fields[j].type, sd->resolved_type->fields[j].name);
            fputs(";\n", f);
        }
        fputs("};\n\n", f);
    }

    /* Enum / tagged union definitions */
    for (size_t i = 0; i < prog->enum_count; i++) {
        const EnumDecl *ed = &prog->enums[i];
        fprintf(f, "typedef struct {\n    int tag;\n    union {\n");
        bool has_payload = false;
        for (size_t v = 0; v < ed->variant_count; v++) {
            if (ed->resolved_type->variants[v].payload) {
                has_payload = true;
                fputs("        ", f);
                emit_c_type(f, ed->resolved_type->variants[v].payload, ed->resolved_type->variants[v].name);
                fputs(";\n", f);
            }
        }
        if (!has_payload) fputs("        int _dummy;\n", f);
        fprintf(f, "    } payload;\n} %s;\n\n", ed->name);
    }

    /* Constants */
    for (size_t i = 0; i < prog->const_count; i++) {
        const ConstDecl *cd = &prog->consts[i];
        fputs("static const ", f);
        emit_c_type(f, cd->resolved_type, cd->name);
        fputs(" = ", f);
        emit_c_expr(&c, cd->init);
        fputs(";\n", f);
    }
    fputc('\n', f);

    /* Function prototypes */
    for (size_t i = 0; i < prog->fn_count; i++) {
        const FnDecl *fn = &prog->fns[i];
        char fname[256];
        if (fn->impl_type) snprintf(fname, sizeof(fname), "%s__%s", fn->impl_type, fn->name);
        else snprintf(fname, sizeof(fname), "%s", fn->name);
        if (strcmp(fname, "main") == 0) {
            fputs("int main(void);\n", f);
            continue;
        }
        if (fn->is_extern) fputs("extern ", f);
        emit_c_type(f, fn->ret_type, fname);
        fputc('(', f);
        if (fn->param_count == 0) fputs("void", f);
        for (size_t p = 0; p < fn->param_count; p++) {
            if (p > 0) fputs(", ", f);
            emit_c_type(f, fn->params[p].resolved_type, fn->params[p].name);
        }
        fputs(");\n", f);
    }
    fputc('\n', f);

    /* Function bodies */
    for (size_t i = 0; i < prog->fn_count; i++) {
        const FnDecl *fn = &prog->fns[i];
        if (fn->is_extern || !fn->body) continue;
        c.defer_count = 0;
        c.tmp_seq = 0;
        free_call_temps(&c);
        register_stmt_temps(&c, fn->body);
        char fname[256];
        if (fn->impl_type) snprintf(fname, sizeof(fname), "%s__%s", fn->impl_type, fn->name);
        else snprintf(fname, sizeof(fname), "%s", fn->name);
        if (strcmp(fname, "main") == 0) {
            fputs("int main(void)\n", f);
        } else {
            emit_c_type(f, fn->ret_type, fname);
            fputc('(', f);
            if (fn->param_count == 0) fputs("void", f);
            for (size_t p = 0; p < fn->param_count; p++) {
                if (p > 0) fputs(", ", f);
                emit_c_type(f, fn->params[p].resolved_type, fn->params[p].name);
            }
            fputs(")\n", f);
        }
        char *ssa_body = ir_codegen_c_body(prog, fn);
        if (ssa_body) {
            fputs(ssa_body, f);
            free(ssa_body);
        } else {
            const char *require_ssa = getenv("WORST_SSA_C_REQUIRED");
            if (require_ssa && strcmp(require_ssa, "1") == 0) {
                fprintf(stderr, "error: function '%s' is outside the SSA C backend subset\n", fname);
                free_call_temps(&c);
                fclose(f);
                unlink(out_c_path);
                return false;
            }
            emit_c_stmt(&c, fn->body, 0);
        }
        fputc('\n', f);
    }
    free_call_temps(&c);

    fclose(f);
    return true;
}
