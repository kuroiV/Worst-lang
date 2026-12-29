#include "worst.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    const char *name;
    int offset; /* positive offset from sp */
} ArmSlot;

typedef struct {
    FILE *out;
    ArmSlot slots[64];
    int slot_count;
    int lbl;
    bool failed;
} ArmCG;

static int arm_slot(ArmCG *c, const char *name) {
    for (int i = 0; i < c->slot_count; i++) {
        if (strcmp(c->slots[i].name, name) == 0) return c->slots[i].offset;
    }
    if (c->slot_count >= (int)(sizeof(c->slots) / sizeof(c->slots[0]))) {
        if (!c->failed) {
            fprintf(stderr, "WORST ARM64 backend: function exceeds the 64-slot local limit\\n");
        }
        c->failed = true;
        return -1;
    }
    int off = 16 + c->slot_count * 8;
    c->slots[c->slot_count].name = name;
    c->slots[c->slot_count].offset = off;
    c->slot_count++;
    return off;
}

static void emit_arm_imm64(ArmCG *c, int64_t value) {
    uint64_t bits = (uint64_t)value;
    int first = -1;
    for (int i = 0; i < 4; i++) {
        if (((bits >> (i * 16)) & UINT64_C(0xffff)) != 0) {
            first = i;
            break;
        }
    }
    if (first < 0) {
        fprintf(c->out, "    movz x0, #0\n");
        return;
    }
    fprintf(c->out, "    movz x0, #0x%04llx",
            (unsigned long long)((bits >> (first * 16)) & UINT64_C(0xffff)));
    if (first) fprintf(c->out, ", lsl #%d", first * 16);
    fputc('\n', c->out);
    for (int i = first + 1; i < 4; i++) {
        uint64_t part = (bits >> (i * 16)) & UINT64_C(0xffff);
        if (part == 0) continue;
        fprintf(c->out, "    movk x0, #0x%04llx, lsl #%d\n",
                (unsigned long long)part, i * 16);
    }
}

static bool arm_type_is_unsigned(const Type *t) {
    if (!t) return false;
    return t->kind == TY_U8 || t->kind == TY_U16 || t->kind == TY_U32 ||
           t->kind == TY_U64 || t->kind == TY_USIZE;
}

static void emit_arm_expr(ArmCG *c, const Expr *e) {
    if (!e) {
        fprintf(c->out, "    mov x0, #0\n");
        return;
    }
    switch (e->kind) {
        case EXPR_INT:
            emit_arm_imm64(c, e->u.int_val);
            break;
        case EXPR_BOOL:
            fprintf(c->out, "    mov x0, #%d\n", e->u.bool_val ? 1 : 0);
            break;
        case EXPR_IDENT: {
            int off = arm_slot(c, e->u.ident.name);
            fprintf(c->out, "    ldr x0, [x29, #%d]\n", off);
            break;
        }
        case EXPR_CAST:
            emit_arm_expr(c, e->u.cast.expr);
            break;
        case EXPR_UNARY:
            emit_arm_expr(c, e->u.unary.rhs);
            if (e->u.unary.op == TOK_MINUS) fprintf(c->out, "    neg x0, x0\n");
            break;
        case EXPR_BINARY: {
            TokenKind op = e->u.binary.op;
            bool uns = arm_type_is_unsigned(e->u.binary.lhs ? e->u.binary.lhs->type : NULL);
            if (op == TOK_ANDAND || op == TOK_OROR) {
                int short_lbl = c->lbl++;
                int done_lbl = c->lbl++;
                emit_arm_expr(c, e->u.binary.lhs);
                fprintf(c->out, "    cmp x0, #0\n    %s .Larm%d\n",
                        op == TOK_ANDAND ? "b.eq" : "b.ne", short_lbl);
                emit_arm_expr(c, e->u.binary.rhs);
                fprintf(c->out, "    cmp x0, #0\n    cset x0, ne\n    b .Larm%d\n.Larm%d:\n    mov x0, #%d\n.Larm%d:\n",
                        done_lbl, short_lbl, op == TOK_OROR ? 1 : 0, done_lbl);
                break;
            }
            emit_arm_expr(c, e->u.binary.lhs);
            fprintf(c->out, "    str x0, [sp, #-16]!\n");
            emit_arm_expr(c, e->u.binary.rhs);
            fprintf(c->out, "    mov x1, x0\n    ldr x0, [sp], #16\n");
            switch (op) {
                case TOK_PLUS: fprintf(c->out, "    add x0, x0, x1\n"); break;
                case TOK_MINUS: fprintf(c->out, "    sub x0, x0, x1\n"); break;
                case TOK_STAR: fprintf(c->out, "    mul x0, x0, x1\n"); break;
                case TOK_SLASH: fprintf(c->out, "    %s x0, x0, x1\n", uns ? "udiv" : "sdiv"); break;
                case TOK_PERCENT:
                    fprintf(c->out, "    %s x2, x0, x1\n    msub x0, x2, x1, x0\n", uns ? "udiv" : "sdiv");
                    break;
                case TOK_AMP: fprintf(c->out, "    and x0, x0, x1\n"); break;
                case TOK_PIPE: fprintf(c->out, "    orr x0, x0, x1\n"); break;
                case TOK_CARET: fprintf(c->out, "    eor x0, x0, x1\n"); break;
                case TOK_SHL: fprintf(c->out, "    lsl x0, x0, x1\n"); break;
                case TOK_SHR: fprintf(c->out, "    %s x0, x0, x1\n", uns ? "lsr" : "asr"); break;
                case TOK_EQEQ: fprintf(c->out, "    cmp x0, x1\n    cset x0, eq\n"); break;
                case TOK_NEQ: fprintf(c->out, "    cmp x0, x1\n    cset x0, ne\n"); break;
                case TOK_LT: fprintf(c->out, "    cmp x0, x1\n    cset x0, %s\n", uns ? "lo" : "lt"); break;
                case TOK_LE: fprintf(c->out, "    cmp x0, x1\n    cset x0, %s\n", uns ? "ls" : "le"); break;
                case TOK_GT: fprintf(c->out, "    cmp x0, x1\n    cset x0, %s\n", uns ? "hi" : "gt"); break;
                case TOK_GE: fprintf(c->out, "    cmp x0, x1\n    cset x0, %s\n", uns ? "hs" : "ge"); break;
                default: break;
            }
            break;
        }
        case EXPR_CALL: {
            size_t n = e->u.call.arg_count;
            if (n > 8) {
                c->failed = true;
                return;
            }
            for (size_t i = 0; i < n; i++) {
                emit_arm_expr(c, e->u.call.args[i]);
                fprintf(c->out, "    str x0, [sp, #-16]!\n");
            }
            for (size_t i = n; i > 0; i--) {
                fprintf(c->out, "    ldr x%zu, [sp], #16\n", i - 1);
            }
            const char *cname = e->u.call.resolved_name
                                    ? e->u.call.resolved_name
                                    : (e->u.call.callee && e->u.call.callee->kind == EXPR_IDENT
                                           ? e->u.call.callee->u.ident.name
                                           : "unknown");
            fprintf(c->out, "    bl %s\n", cname);
            break;
        }
        case EXPR_ASSIGN:
            emit_arm_expr(c, e->u.assign.rhs);
            if (e->u.assign.lhs && e->u.assign.lhs->kind == EXPR_IDENT) {
                int off = arm_slot(c, e->u.assign.lhs->u.ident.name);
                fprintf(c->out, "    str x0, [x29, #%d]\n", off);
            }
            break;
        default:
            fprintf(c->out, "    mov x0, #0\n");
            break;
    }
}

static void emit_arm_stmt(ArmCG *c, const Stmt *st, const char *ret_lbl) {
    if (!st) return;
    switch (st->kind) {
        case STMT_BLOCK:
            for (size_t i = 0; i < st->u.block.count; i++) emit_arm_stmt(c, st->u.block.stmts[i], ret_lbl);
            break;
        case STMT_LET: {
            int off = arm_slot(c, st->u.let.name);
            if (st->u.let.init) {
                emit_arm_expr(c, st->u.let.init);
                fprintf(c->out, "    str x0, [x29, #%d]\n", off);
            }
            break;
        }
        case STMT_EXPR:
            emit_arm_expr(c, st->u.expr.expr);
            break;
        case STMT_RETURN:
            if (st->u.ret.expr) emit_arm_expr(c, st->u.ret.expr);
            fprintf(c->out, "    b %s\n", ret_lbl);
            break;
        case STMT_IF: {
            int lelse = c->lbl++;
            int lend = c->lbl++;
            emit_arm_expr(c, st->u.ifs.cond);
            fprintf(c->out, "    cbz x0, .Larm%d\n", lelse);
            emit_arm_stmt(c, st->u.ifs.then_br, ret_lbl);
            fprintf(c->out, "    b .Larm%d\n.Larm%d:\n", lend, lelse);
            if (st->u.ifs.else_br) emit_arm_stmt(c, st->u.ifs.else_br, ret_lbl);
            fprintf(c->out, ".Larm%d:\n", lend);
            break;
        }
        case STMT_FOR: {
            int off = arm_slot(c, st->u.fors.var);
            int lhdr = c->lbl++;
            int lend = c->lbl++;
            emit_arm_expr(c, st->u.fors.lo);
            fprintf(c->out, "    str x0, [x29, #%d]\n", off);
            fprintf(c->out, ".Larm%d:\n", lhdr);
            emit_arm_expr(c, st->u.fors.hi);
            fprintf(c->out, "    ldr x1, [x29, #%d]\\n    cmp x1, x0\\n    %s .Larm%d\\n",
                    off, arm_type_is_unsigned(st->u.fors.lo ? st->u.fors.lo->type : NULL)
                             ? "b.hs" : "b.ge", lend);
            emit_arm_stmt(c, st->u.fors.body, ret_lbl);
            fprintf(c->out, "    ldr x1, [x29, #%d]\n    add x1, x1, #1\n    str x1, [x29, #%d]\n    b .Larm%d\n.Larm%d:\n", off, off, lhdr, lend);
            break;
        }
        case STMT_WHILE: {
            int lhdr = c->lbl++;
            int lend = c->lbl++;
            fprintf(c->out, ".Larm%d:\n", lhdr);
            emit_arm_expr(c, st->u.whiles.cond);
            fprintf(c->out, "    cbz x0, .Larm%d\n", lend);
            emit_arm_stmt(c, st->u.whiles.body, ret_lbl);
            fprintf(c->out, "    b .Larm%d\n.Larm%d:\n", lhdr, lend);
            break;
        }
        case STMT_UNSAFE:
            emit_arm_stmt(c, st->u.unsafe_blk.body, ret_lbl);
            break;
        default:
            break;
    }
}


static bool arm_validate_expr(const Expr *e) {
    if (!e) return true;
    switch (e->kind) {
        case EXPR_INT:
        case EXPR_BOOL:
        case EXPR_IDENT:
            return true;
        case EXPR_CAST:
            /* Cast lowering is not implemented yet; do not silently erase it. */
            return false;
        case EXPR_UNARY:
            return e->u.unary.op == TOK_MINUS &&
                   arm_validate_expr(e->u.unary.rhs);
        case EXPR_BINARY:
            switch (e->u.binary.op) {
                case TOK_PLUS: case TOK_MINUS: case TOK_STAR:
                case TOK_SLASH: case TOK_PERCENT: case TOK_AMP:
                case TOK_PIPE: case TOK_CARET: case TOK_SHL:
                case TOK_SHR: case TOK_EQEQ: case TOK_NEQ:
                case TOK_LT: case TOK_LE: case TOK_GT: case TOK_GE:
                case TOK_ANDAND: case TOK_OROR:
                    break;
                default:
                    return false;
            }
            return arm_validate_expr(e->u.binary.lhs) &&
                   arm_validate_expr(e->u.binary.rhs);
        case EXPR_CALL:
            if (e->u.call.arg_count > 8 ||
                !e->u.call.callee ||
                e->u.call.callee->kind != EXPR_IDENT) return false;
            for (size_t i = 0; i < e->u.call.arg_count; i++) {
                if (!arm_validate_expr(e->u.call.args[i])) return false;
            }
            return true;
        case EXPR_ASSIGN:
            return e->u.assign.op == TOK_EQ &&
                   e->u.assign.lhs &&
                   e->u.assign.lhs->kind == EXPR_IDENT &&
                   arm_validate_expr(e->u.assign.rhs);
        default:
            return false;
    }
}

static bool arm_validate_stmt(const Stmt *st) {
    if (!st) return true;
    switch (st->kind) {
        case STMT_BLOCK:
            for (size_t i = 0; i < st->u.block.count; i++) {
                if (!arm_validate_stmt(st->u.block.stmts[i])) return false;
            }
            return true;
        case STMT_LET:
            return arm_validate_expr(st->u.let.init);
        case STMT_EXPR:
            return arm_validate_expr(st->u.expr.expr);
        case STMT_RETURN:
            return arm_validate_expr(st->u.ret.expr);
        case STMT_IF:
            return arm_validate_expr(st->u.ifs.cond) &&
                   arm_validate_stmt(st->u.ifs.then_br) &&
                   arm_validate_stmt(st->u.ifs.else_br);
        case STMT_WHILE:
            return arm_validate_expr(st->u.whiles.cond) &&
                   arm_validate_stmt(st->u.whiles.body);
        case STMT_FOR:
            return arm_validate_expr(st->u.fors.lo) &&
                   arm_validate_expr(st->u.fors.hi) &&
                   arm_validate_stmt(st->u.fors.body);
        case STMT_UNSAFE:
            return arm_validate_stmt(st->u.unsafe_blk.body);
        default:
            return false;
    }
}

bool codegen_arm64(const Program *prog, const char *out_asm_path) {
    FILE *f = fopen(out_asm_path, "w");
    if (!f) return false;
    fprintf(f, "// Generated by WORST %s AArch64 (AAPCS64) backend [EXPERIMENTAL]\n.text\n", WORST_VERSION);

    ArmCG cg;
    memset(&cg, 0, sizeof(cg));
    cg.out = f;

    /* Reject unsupported AST nodes before emitting potentially misleading
       assembly. The ARM64 backend is experimental and intentionally partial. */
    for (size_t i = 0; i < prog->fn_count; i++) {
        const FnDecl *fn = &prog->fns[i];
        if (fn->is_extern || !fn->body) continue;
        if (strlen(fn->name) >= 128 || !arm_validate_stmt(fn->body)) {
            fprintf(stderr,
                    "WORST ARM64 backend: function '%s' uses an unsupported construct\\n",
                    fn->name);
            fclose(f);
            remove(out_asm_path);
            return false;
        }
    }

    for (size_t i = 0; i < prog->fn_count; i++) {
        const FnDecl *fn = &prog->fns[i];
        if (fn->is_extern || !fn->body) continue;
        if (fn->param_count > 8) {
            fprintf(stderr,
                    "WORST ARM64 backend: function '%s' has %zu parameters; at most 8 are supported\\n",
                    fn->name, fn->param_count);
            cg.failed = true;
            continue;
        }
        cg.slot_count = 0;
        char ret_lbl[128];
        snprintf(ret_lbl, sizeof(ret_lbl), ".Lret_%s", fn->name);

        fprintf(f, ".globl %s\n.type %s, %%function\n%s:\n", fn->name, fn->name, fn->name);
        fprintf(f, "    stp x29, x30, [sp, #-16]!\n    sub sp, sp, #528\n    mov x29, sp\n");
        for (size_t p = 0; p < fn->param_count && p < 8; p++) {
            int off = arm_slot(&cg, fn->params[p].name);
            fprintf(f, "    str x%zu, [x29, #%d]\n", p, off);
        }
        emit_arm_stmt(&cg, fn->body, ret_lbl);
        fprintf(f, "%s:\n    mov sp, x29\n    add sp, sp, #528\n    ldp x29, x30, [sp], #16\n    ret\n\n", ret_lbl);
    }

    fclose(f);
    if (cg.failed) {
        remove(out_asm_path);
        return false;
    }
    return true;
}
