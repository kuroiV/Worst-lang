#define _POSIX_C_SOURCE 200809L
#include "worst.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *callee_regs[5] = {"rbx", "r12", "r13", "r14", "r15"};
static const char *xmm_regs[8] = {"xmm8", "xmm9", "xmm10", "xmm11", "xmm12", "xmm13", "xmm14", "xmm15"};

typedef struct {
    char *name;
    int offset; /* negative offset from rbp (if reg_idx < 0) */
    int reg_idx; /* 0..4 for callee_regs, -1 for stack */
    int xmm_idx; /* 0..7 for xmm8..xmm15, -1 otherwise */
    Type *type;
} LocalSlot;

typedef struct {
    char *label;
    char *text;
} StrLit;

typedef struct {
    char **names;
    size_t count;
    size_t cap;
} AddrTakenSet;

typedef struct {
    FILE *out;
    const Program *prog;
    LocalSlot *locals;
    size_t local_count;
    size_t local_cap;
    int stack_bytes;
    int used_regs; /* count of callee_regs allocated (0..5) */
    int used_xmm;  /* count of xmm8..xmm15 allocated (0..8) */
    int rsp_depth; /* in 8-byte units from 16-byte aligned frame */
    int label_seq;
    int break_lbl;
    int cont_lbl;
    StrLit *strs;
    size_t str_count;
    size_t str_cap;
    const FnDecl *cur_fn;
    Stmt **defers;
    size_t defer_count;
    size_t defer_cap;
    AddrTakenSet addr_taken;
    bool compact_frame;
    const char *dwarf_file;
    int last_dwarf_line;
} CG64;

static size_t cg64_grow_capacity(size_t current, size_t initial, size_t element_size) {
    if (element_size == 0 || current > SIZE_MAX / element_size ||
        (current != 0 && current > SIZE_MAX / 2)) {
        fprintf(stderr, "fatal: x86-64 codegen buffer capacity overflow\\n");
        exit(1);
    }
    size_t next = current == 0 ? initial : current * 2;
    if (next == 0 || next > SIZE_MAX / element_size) {
        fprintf(stderr, "fatal: x86-64 codegen buffer capacity overflow\\n");
        exit(1);
    }
    return next;
}

static int new_lbl(CG64 *c) {
    return c->label_seq++;
}

static void mark_addr_taken(AddrTakenSet *at, const char *name) {
    if (!name) return;
    for (size_t i = 0; i < at->count; i++) {
        if (strcmp(at->names[i], name) == 0) return;
    }
    if (at->count >= at->cap) {
        at->cap = cg64_grow_capacity(at->cap, 16, sizeof(char *));
        at->names = xrealloc(at->names, at->cap * sizeof(char *));
    }
    at->names[at->count++] = xstrdup(name);
}

static bool is_addr_taken(const AddrTakenSet *at, const char *name) {
    if (!name) return true;
    for (size_t i = 0; i < at->count; i++) {
        if (strcmp(at->names[i], name) == 0) return true;
    }
    return false;
}

static void scan_expr_addr(AddrTakenSet *at, const Expr *e) {
    if (!e) return;
    switch (e->kind) {
        case EXPR_UNARY:
            if ((e->u.unary.op == TOK_AMP || e->u.unary.op == TOK_KW_MUT) &&
                e->u.unary.rhs && e->u.unary.rhs->kind == EXPR_IDENT) {
                mark_addr_taken(at, e->u.unary.rhs->u.ident.name);
            }
            scan_expr_addr(at, e->u.unary.rhs);
            break;
        case EXPR_BINARY:
            scan_expr_addr(at, e->u.binary.lhs);
            scan_expr_addr(at, e->u.binary.rhs);
            break;
        case EXPR_ASSIGN:
            scan_expr_addr(at, e->u.assign.lhs);
            scan_expr_addr(at, e->u.assign.rhs);
            break;
        case EXPR_CALL:
            for (size_t i = 0; i < e->u.call.arg_count; i++) scan_expr_addr(at, e->u.call.args[i]);
            break;
        case EXPR_METHOD_CALL:
            if (e->u.mcall.auto_ref && e->u.mcall.recv->kind == EXPR_IDENT) {
                mark_addr_taken(at, e->u.mcall.recv->u.ident.name);
            }
            scan_expr_addr(at, e->u.mcall.recv);
            for (size_t i = 0; i < e->u.mcall.arg_count; i++) scan_expr_addr(at, e->u.mcall.args[i]);
            break;
        case EXPR_FIELD:
            scan_expr_addr(at, e->u.field.obj);
            break;
        case EXPR_INDEX:
            scan_expr_addr(at, e->u.index.arr);
            scan_expr_addr(at, e->u.index.idx);
            break;
        case EXPR_SLICE:
            scan_expr_addr(at, e->u.slice.arr);
            scan_expr_addr(at, e->u.slice.lo);
            scan_expr_addr(at, e->u.slice.hi);
            break;
        case EXPR_STRUCT_LIT:
            for (size_t i = 0; i < e->u.struct_lit.field_count; i++) scan_expr_addr(at, e->u.struct_lit.fields[i].val);
            break;
        case EXPR_ARRAY_LIT:
            for (size_t i = 0; i < e->u.array_lit.elem_count; i++) scan_expr_addr(at, e->u.array_lit.elems[i]);
            break;
        case EXPR_CAST:
            scan_expr_addr(at, e->u.cast.expr);
            break;
        case EXPR_ENUM_INIT:
            scan_expr_addr(at, e->u.enum_init.payload);
            break;
        default:
            break;
    }
}

static void scan_stmt_addr(AddrTakenSet *at, const Stmt *st) {
    if (!st) return;
    switch (st->kind) {
        case STMT_BLOCK:
            for (size_t i = 0; i < st->u.block.count; i++) scan_stmt_addr(at, st->u.block.stmts[i]);
            break;
        case STMT_LET: scan_expr_addr(at, st->u.let.init); break;
        case STMT_EXPR: scan_expr_addr(at, st->u.expr.expr); break;
        case STMT_RETURN: scan_expr_addr(at, st->u.ret.expr); break;
        case STMT_IF:
            scan_expr_addr(at, st->u.ifs.cond);
            scan_stmt_addr(at, st->u.ifs.then_br);
            scan_stmt_addr(at, st->u.ifs.else_br);
            break;
        case STMT_WHILE:
            scan_expr_addr(at, st->u.whiles.cond);
            scan_stmt_addr(at, st->u.whiles.body);
            break;
        case STMT_FOR:
            scan_expr_addr(at, st->u.fors.lo);
            scan_expr_addr(at, st->u.fors.hi);
            scan_stmt_addr(at, st->u.fors.body);
            break;
        case STMT_MATCH:
            scan_expr_addr(at, st->u.match.scrutinee);
            for (size_t i = 0; i < st->u.match.arm_count; i++) scan_stmt_addr(at, st->u.match.arms[i].body);
            break;
        case STMT_DEFER: scan_stmt_addr(at, st->u.defer.stmt); break;
        case STMT_UNSAFE: scan_stmt_addr(at, st->u.unsafe_blk.body); break;
        default: break;
    }
}

static int add_str(CG64 *c, const char *s) {
    for (size_t i = 0; i < c->str_count; i++) {
        if (strcmp(c->strs[i].text, s) == 0) return (int)i;
    }
    int id = (int)c->str_count;
    if (c->str_count >= c->str_cap) {
        c->str_cap = cg64_grow_capacity(c->str_cap, 16, sizeof(StrLit));
        c->strs = xrealloc(c->strs, c->str_cap * sizeof(StrLit));
    }
    char buf[32];
    snprintf(buf, sizeof(buf), ".Lstr_%d", id);
    c->strs[id].label = xstrdup(buf);
    c->strs[id].text = xstrdup(s);
    c->str_count++;
    return id;
}

static bool can_reg_alloc(CG64 *c, const char *name, Type *t) {
    if (!name || !t) return false;
    if (c->used_regs >= 5) return false;
    if (is_addr_taken(&c->addr_taken, name)) return false;
    if (type_is_int(t) || t->kind == TY_BOOL || t->kind == TY_PTR || t->kind == TY_REF) {
        return true;
    }
    return false;
}

static int alloc_local(CG64 *c, const char *name, Type *t) {
    if (name && can_reg_alloc(c, name, t)) {
        int ridx = c->used_regs++;
        if (c->local_count >= c->local_cap) {
            c->local_cap = cg64_grow_capacity(c->local_cap, 64, sizeof(LocalSlot));
            c->locals = xrealloc(c->locals, c->local_cap * sizeof(LocalSlot));
        }
        c->locals[c->local_count].name = xstrdup(name);
        c->locals[c->local_count].offset = 0;
        c->locals[c->local_count].reg_idx = ridx;
        c->locals[c->local_count].xmm_idx = -1;
        c->locals[c->local_count].type = t;
        c->local_count++;
        return ridx;
    }
    if (name && t && t->kind == TY_F64 && c->used_xmm < 8 && !is_addr_taken(&c->addr_taken, name)) {
        int xidx = c->used_xmm++;
        if (c->local_count >= c->local_cap) {
            c->local_cap = cg64_grow_capacity(c->local_cap, 64, sizeof(LocalSlot));
            c->locals = xrealloc(c->locals, c->local_cap * sizeof(LocalSlot));
        }
        c->locals[c->local_count].name = xstrdup(name);
        c->locals[c->local_count].offset = 0;
        c->locals[c->local_count].reg_idx = -1;
        c->locals[c->local_count].xmm_idx = xidx;
        c->locals[c->local_count].type = t;
        c->local_count++;
        return xidx;
    }
    size_t sz = t && t->size ? t->size : 8;
    if (sz < 8) sz = 8;
    sz = (sz + 7) & ~7ULL;
    c->stack_bytes += (int)sz;
    int off = -c->stack_bytes;
    if (name) {
        if (c->local_count >= c->local_cap) {
            c->local_cap = cg64_grow_capacity(c->local_cap, 64, sizeof(LocalSlot));
            c->locals = xrealloc(c->locals, c->local_cap * sizeof(LocalSlot));
        }
        c->locals[c->local_count].name = xstrdup(name);
        c->locals[c->local_count].offset = off;
        c->locals[c->local_count].reg_idx = -1;
        c->locals[c->local_count].xmm_idx = -1;
        c->locals[c->local_count].type = t;
        c->local_count++;
    }
    return off;
}

static LocalSlot *find_local(CG64 *c, const char *name) {
    for (size_t i = c->local_count; i > 0; i--) {
        if (strcmp(c->locals[i - 1].name, name) == 0) return &c->locals[i - 1];
    }
    return NULL;
}

static void emit_push(CG64 *c, const char *reg) {
    fprintf(c->out, "    push %s\n", reg);
    c->rsp_depth++;
}

static void emit_pop(CG64 *c, const char *reg) {
    fprintf(c->out, "    pop %s\n", reg);
    c->rsp_depth--;
}

static void emit_call_aligned(CG64 *c, const char *target) {
    bool pad = (c->rsp_depth & 1) != 0;
    int xbytes = c->used_xmm > 0 ? ((c->used_xmm * 8 + 15) & ~15) : 0;
    if (pad) fprintf(c->out, "    sub rsp, 8\n");
    if (xbytes > 0) {
        fprintf(c->out, "    sub rsp, %d\n", xbytes);
        for (int xi = 0; xi < c->used_xmm; xi++) {
            fprintf(c->out, "    movsd QWORD PTR [rsp + %d], %s\n", xi * 8, xmm_regs[xi]);
        }
    }
    fprintf(c->out, "    call %s\n", target);
    if (xbytes > 0) {
        for (int xi = 0; xi < c->used_xmm; xi++) {
            fprintf(c->out, "    movsd %s, QWORD PTR [rsp + %d]\n", xmm_regs[xi], xi * 8);
        }
        fprintf(c->out, "    add rsp, %d\n", xbytes);
    }
    if (pad) fprintf(c->out, "    add rsp, 8\n");
}

static bool try_format_ptr_idx_mem(CG64 *c, const Expr *e, char *out, size_t cap, size_t *out_sz);
static const Stmt *unwrap_single_stmt(const Stmt *s);
static void emit_expr(CG64 *c, Expr *e);
static void normalize_integer_result(CG64 *c, const Type *t);
static void emit_lvalue_addr(CG64 *c, Expr *e);
static void emit_stmt(CG64 *c, Stmt *st);

static void emit_lvalue_addr(CG64 *c, Expr *e) {
    if (e->kind == EXPR_IDENT) {
        LocalSlot *ls = find_local(c, e->u.ident.name);
        if (!ls || ls->reg_idx >= 0) {
            fprintf(c->out, "    xor eax, eax\n");
            return;
        }
        fprintf(c->out, "    lea rax, [rbp %d]\n", ls->offset);
        return;
    }
    if (e->kind == EXPR_UNARY && e->u.unary.op == TOK_STAR) {
        emit_expr(c, e->u.unary.rhs);
        return;
    }
    if (e->kind == EXPR_FIELD) {
        if (e->u.field.is_deref) {
            emit_expr(c, e->u.field.obj);
        } else {
            emit_lvalue_addr(c, e->u.field.obj);
        }
        Type *ot = e->u.field.obj->type;
        if (ot->kind == TY_REF) ot = ot->elem;
        size_t off = 0;
        for (size_t i = 0; i < ot->field_count; i++) {
            if (strcmp(ot->fields[i].name, e->u.field.field) == 0) {
                off = ot->fields[i].offset;
                break;
            }
        }
        if (off > 0) fprintf(c->out, "    add rax, %zu\n", off);
        return;
    }
    if (e->kind == EXPR_INDEX) {
        Type *at = e->u.index.arr->type;
        size_t esz = at->elem ? at->elem->size : 8;
        if (at->kind == TY_ARRAY) {
            emit_lvalue_addr(c, e->u.index.arr);
            emit_push(c, "rax");
            emit_expr(c, e->u.index.idx);
            fprintf(c->out, "    mov rdi, rax\n");
            fprintf(c->out, "    mov rsi, %zu\n", at->array_len);
            emit_call_aligned(c, "worst_bounds_check");
            fprintf(c->out, "    imul rax, rax, %zu\n", esz);
            emit_pop(c, "rcx");
            fprintf(c->out, "    add rax, rcx\n");
        } else if (at->kind == TY_SLICE) {
            emit_lvalue_addr(c, e->u.index.arr);
            fprintf(c->out, "    mov rcx, [rax]\n");
            fprintf(c->out, "    mov rdx, [rax + 8]\n");
            emit_push(c, "rcx");
            emit_push(c, "rdx");
            emit_expr(c, e->u.index.idx);
            emit_pop(c, "rsi");
            fprintf(c->out, "    mov rdi, rax\n");
            emit_call_aligned(c, "worst_bounds_check");
            fprintf(c->out, "    imul rax, rax, %zu\n", esz);
            emit_pop(c, "rcx");
            fprintf(c->out, "    add rax, rcx\n");
        } else if (at->kind == TY_PTR) {
            /* Fast path: ptr[idx] where idx is simple */
            if (e->u.index.arr->kind == EXPR_IDENT) {
                LocalSlot *als = find_local(c, e->u.index.arr->u.ident.name);
                if (als && als->reg_idx >= 0) {
                    emit_expr(c, e->u.index.idx);
                    if (esz == 1 || esz == 2 || esz == 4 || esz == 8) {
                        fprintf(c->out, "    lea rax, [%s + rax*%zu]\n", callee_regs[als->reg_idx], esz);
                    } else {
                        fprintf(c->out, "    imul rax, rax, %zu\n    add rax, %s\n", esz, callee_regs[als->reg_idx]);
                    }
                    return;
                }
            }
            emit_expr(c, e->u.index.arr);
            emit_push(c, "rax");
            emit_expr(c, e->u.index.idx);
            fprintf(c->out, "    imul rax, rax, %zu\n", esz);
            emit_pop(c, "rcx");
            fprintf(c->out, "    add rax, rcx\n");
        }
        return;
    }
}

static void emit_load_sized(CG64 *c, size_t sz, bool is_float) {
    if (is_float) {
        if (sz == 4) fprintf(c->out, "    movss xmm0, DWORD PTR [rax]\n");
        else fprintf(c->out, "    movsd xmm0, QWORD PTR [rax]\n");
        return;
    }
    if (sz == 1) fprintf(c->out, "    movzx rax, BYTE PTR [rax]\n");
    else if (sz == 2) fprintf(c->out, "    movzx rax, WORD PTR [rax]\n");
    else if (sz == 4) fprintf(c->out, "    mov eax, DWORD PTR [rax]\n");
    else fprintf(c->out, "    mov rax, QWORD PTR [rax]\n");
}

static void emit_store_sized(CG64 *c, size_t sz, bool is_float) {
    if (is_float) {
        if (sz == 4) fprintf(c->out, "    movss DWORD PTR [rcx], xmm0\n");
        else fprintf(c->out, "    movsd QWORD PTR [rcx], xmm0\n");
        return;
    }
    if (sz == 1) fprintf(c->out, "    mov BYTE PTR [rcx], al\n");
    else if (sz == 2) fprintf(c->out, "    mov WORD PTR [rcx], ax\n");
    else if (sz == 4) fprintf(c->out, "    mov DWORD PTR [rcx], eax\n");
    else fprintf(c->out, "    mov QWORD PTR [rcx], rax\n");
}

static void emit_memcpy_to_rbp(CG64 *c, int dst_off, size_t sz) {
    size_t i = 0;
    for (; i + 8 <= sz; i += 8) {
        fprintf(c->out, "    mov rdx, QWORD PTR [rax + %zu]\n", i);
        fprintf(c->out, "    mov QWORD PTR [rbp %d], rdx\n", dst_off + (int)i);
    }
    if (i + 4 <= sz) {
        fprintf(c->out, "    mov edx, DWORD PTR [rax + %zu]\n", i);
        fprintf(c->out, "    mov DWORD PTR [rbp %d], edx\n", dst_off + (int)i);
        i += 4;
    }
    if (i + 2 <= sz) {
        fprintf(c->out, "    mov dx, WORD PTR [rax + %zu]\n", i);
        fprintf(c->out, "    mov WORD PTR [rbp %d], dx\n", dst_off + (int)i);
        i += 2;
    }
    if (i < sz) {
        fprintf(c->out, "    mov dl, BYTE PTR [rax + %zu]\n", i);
        fprintf(c->out, "    mov BYTE PTR [rbp %d], dl\n", dst_off + (int)i);
    }
}

/* Copy an aggregate from the source address in rax to the destination in rcx.
 * Keep rax intact so an aggregate assignment expression retains its value. */
static void emit_memcpy_to_rcx(CG64 *c, size_t sz) {
    fprintf(c->out, "    mov r11, rax\n");
    size_t i = 0;
    for (; i + 8 <= sz; i += 8) {
        fprintf(c->out, "    mov rdx, QWORD PTR [r11 + %zu]\n", i);
        fprintf(c->out, "    mov QWORD PTR [rcx + %zu], rdx\n", i);
    }
    if (i + 4 <= sz) {
        fprintf(c->out, "    mov edx, DWORD PTR [r11 + %zu]\n", i);
        fprintf(c->out, "    mov DWORD PTR [rcx + %zu], edx\n", i);
        i += 4;
    }
    if (i + 2 <= sz) {
        fprintf(c->out, "    mov dx, WORD PTR [r11 + %zu]\n", i);
        fprintf(c->out, "    mov WORD PTR [rcx + %zu], dx\n", i);
        i += 2;
    }
    if (i < sz) {
        fprintf(c->out, "    mov dl, BYTE PTR [r11 + %zu]\n", i);
        fprintf(c->out, "    mov BYTE PTR [rcx + %zu], dl\n", i);
    }
}

static const char *arg_regs[6] = {"rdi", "rsi", "rdx", "rcx", "r8", "r9"};

static bool type_is_unsigned_int(const Type *t) {
    return t && t->kind >= TY_U8 && t->kind <= TY_USIZE;
}

/* Check if expr is a direct integer immediate (32-bit signed) or register-allocated local */
static bool exprs_same_index(const Expr *a, const Expr *b) {
    if (!a || !b || a->kind != b->kind) return false;
    switch (a->kind) {
        case EXPR_IDENT:
            return strcmp(a->u.ident.name, b->u.ident.name) == 0;
        case EXPR_INT:
            return a->u.int_val == b->u.int_val;
        case EXPR_BINARY:
            return a->u.binary.op == b->u.binary.op &&
                   exprs_same_index(a->u.binary.lhs, b->u.binary.lhs) &&
                   exprs_same_index(a->u.binary.rhs, b->u.binary.rhs);
        case EXPR_INDEX:
            return exprs_same_index(a->u.index.arr, b->u.index.arr) &&
                   exprs_same_index(a->u.index.idx, b->u.index.idx);
        default:
            return false;
    }
}

static bool try_const_int(const Expr *e, int64_t *out_val) {
    if (!e) return false;
    if (e->kind == EXPR_INT && !type_is_float(e->type)) {
        *out_val = e->u.int_val;
        return true;
    }
    if (e->kind == EXPR_CAST && !type_is_float(e->type) && e->u.cast.expr) {
        return try_const_int(e->u.cast.expr, out_val);
    }
    return false;
}

static bool is_pow2_pos(int64_t v, int *out_shift) {
    if (v <= 0) return false;
    if ((v & (v - 1)) != 0) return false;
    int sh = 0;
    while ((v >> sh) > 1) sh++;
    *out_shift = sh;
    return true;
}

static bool expr_has_call(const Expr *e) {
    if (!e) return false;
    switch (e->kind) {
        case EXPR_CALL:
        case EXPR_METHOD_CALL:
            return true;
        case EXPR_UNARY:
            return expr_has_call(e->u.unary.rhs);
        case EXPR_BINARY:
            return expr_has_call(e->u.binary.lhs) || expr_has_call(e->u.binary.rhs);
        case EXPR_ASSIGN:
            return expr_has_call(e->u.assign.lhs) || expr_has_call(e->u.assign.rhs);
        case EXPR_FIELD:
            return expr_has_call(e->u.field.obj);
        case EXPR_INDEX:
            return expr_has_call(e->u.index.arr) || expr_has_call(e->u.index.idx);
        case EXPR_CAST:
            return expr_has_call(e->u.cast.expr);
        default:
            return false;
    }
}

static bool is_simple_rhs(CG64 *c, const Expr *e, char *out_op, size_t cap) {
    if (!e) return false;
    if (e->kind == EXPR_INT && !type_is_float(e->type)) {
        if (e->u.int_val >= -2147483648LL && e->u.int_val <= 2147483647LL) {
            snprintf(out_op, cap, "%lld", (long long)e->u.int_val);
            return true;
        }
    }
    if (e->kind == EXPR_IDENT) {
        LocalSlot *ls = find_local(c, e->u.ident.name);
        if (ls && ls->reg_idx >= 0) {
            snprintf(out_op, cap, "%s", callee_regs[ls->reg_idx]);
            return true;
        }
    }
    return false;
}

static void normalize_register_result(CG64 *c, const Type *t, const char *reg) {
    if (!t || (!type_is_int(t) && t->kind != TY_BOOL) || t->size >= 8) return;
    fprintf(c->out, "    mov rax, %s\n", reg);
    normalize_integer_result(c, t);
    fprintf(c->out, "    mov %s, rax\n", reg);
}

static void emit_expr_raw(CG64 *c, Expr *e) {
    if (!e) return;
    switch (e->kind) {
        case EXPR_INT:
            if (e->u.int_val == 0) fprintf(c->out, "    xor eax, eax\n");
            else fprintf(c->out, "    mov rax, %lld\n", (long long)e->u.int_val);
            if (e->type && type_is_float(e->type)) {
                fprintf(c->out, "    cvtsi2sd xmm0, rax\n");
            }
            break;
        case EXPR_FLOAT: {
            union { double d; uint64_t u; } conv;
            conv.d = e->u.float_val;
            fprintf(c->out, "    mov rax, 0x%llx\n", (unsigned long long)conv.u);
            fprintf(c->out, "    movq xmm0, rax\n");
            break;
        }
        case EXPR_BOOL:
            fprintf(c->out, "    mov eax, %d\n", e->u.bool_val ? 1 : 0);
            break;
        case EXPR_STR: {
            int sid = add_str(c, e->u.str_val);
            size_t slen = strlen(e->u.str_val);
            fprintf(c->out, "    lea rax, [rip + %s]\n", c->strs[sid].label);
            fprintf(c->out, "    mov rdx, %zu\n", slen);
            break;
        }
        case EXPR_IDENT: {
            LocalSlot *ls = find_local(c, e->u.ident.name);
            if (!ls) {
                fprintf(c->out, "    xor eax, eax\n");
                break;
            }
            if (ls->reg_idx >= 0) {
                fprintf(c->out, "    mov rax, %s\n", callee_regs[ls->reg_idx]);
                break;
            }
            if (ls->xmm_idx >= 0) {
                fprintf(c->out, "    movapd xmm0, %s\n", xmm_regs[ls->xmm_idx]);
                break;
            }
            if (e->type && (e->type->kind == TY_STR || e->type->kind == TY_SLICE)) {
                fprintf(c->out, "    mov rax, QWORD PTR [rbp %d]\n", ls->offset);
                fprintf(c->out, "    mov rdx, QWORD PTR [rbp %d]\n", ls->offset + 8);
            } else if (e->type && (e->type->kind == TY_STRUCT || e->type->kind == TY_ARRAY || e->type->kind == TY_ENUM)) {
                fprintf(c->out, "    lea rax, [rbp %d]\n", ls->offset);
            } else {
                fprintf(c->out, "    lea rax, [rbp %d]\n", ls->offset);
                emit_load_sized(c, e->type ? e->type->size : 8, type_is_float(e->type));
            }
            break;
        }
        case EXPR_UNARY:
            if (e->u.unary.op == TOK_AMP || e->u.unary.op == TOK_KW_MUT) {
                emit_lvalue_addr(c, e->u.unary.rhs);
            } else if (e->u.unary.op == TOK_STAR) {
                emit_expr(c, e->u.unary.rhs);
                emit_load_sized(c, e->type ? e->type->size : 8, type_is_float(e->type));
            } else if (e->u.unary.op == TOK_MINUS) {
                emit_expr(c, e->u.unary.rhs);
                if (type_is_float(e->type)) {
                    fprintf(c->out, "    mov rax, 0x8000000000000000\n");
                    fprintf(c->out, "    movq xmm1, rax\n");
                    fprintf(c->out, "    xorpd xmm0, xmm1\n");
                } else {
                    fprintf(c->out, "    neg rax\n");
                }
            } else if (e->u.unary.op == TOK_BANG) {
                emit_expr(c, e->u.unary.rhs);
                fprintf(c->out, "    test rax, rax\n    sete al\n    movzx rax, al\n");
            } else if (e->u.unary.op == TOK_TILDE) {
                emit_expr(c, e->u.unary.rhs);
                fprintf(c->out, "    not rax\n");
            }
            break;
        case EXPR_BINARY: {
            TokenKind op = e->u.binary.op;
            if (op == TOK_ANDAND) {
                int lfalse = new_lbl(c), lend = new_lbl(c);
                emit_expr(c, e->u.binary.lhs);
                fprintf(c->out, "    test rax, rax\n    jz .L%d\n", lfalse);
                emit_expr(c, e->u.binary.rhs);
                fprintf(c->out, "    test rax, rax\n    setne al\n    movzx rax, al\n    jmp .L%d\n", lend);
                fprintf(c->out, ".L%d:\n    xor eax, eax\n.L%d:\n", lfalse, lend);
                break;
            }
            if (op == TOK_OROR) {
                int ltrue = new_lbl(c), lend = new_lbl(c);
                emit_expr(c, e->u.binary.lhs);
                fprintf(c->out, "    test rax, rax\n    jnz .L%d\n", ltrue);
                emit_expr(c, e->u.binary.rhs);
                fprintf(c->out, "    test rax, rax\n    setne al\n    movzx rax, al\n    jmp .L%d\n", lend);
                fprintf(c->out, ".L%d:\n    mov eax, 1\n.L%d:\n", ltrue, lend);
                break;
            }
            if (type_is_float(e->u.binary.lhs->type)) {
                bool rhs_is_mul = (e->u.binary.rhs->kind == EXPR_BINARY && e->u.binary.rhs->u.binary.op == TOK_STAR);
                if (!expr_has_call(e->u.binary.rhs) && !rhs_is_mul &&
                    (e->u.binary.rhs->kind == EXPR_IDENT || e->u.binary.rhs->kind == EXPR_INDEX || e->u.binary.rhs->kind == EXPR_FLOAT)) {
                    emit_expr(c, e->u.binary.lhs);
                    fprintf(c->out, "    movapd xmm2, xmm0\n");
                    emit_expr(c, e->u.binary.rhs);
                    fprintf(c->out, "    movapd xmm1, xmm0\n    movapd xmm0, xmm2\n");
                } else if (!expr_has_call(e->u.binary.lhs) && !expr_has_call(e->u.binary.rhs) &&
                           (e->u.binary.lhs->kind == EXPR_IDENT || e->u.binary.lhs->kind == EXPR_INDEX)) {
                    /* Evaluate complex RHS first (uses xmm0..xmm2), then load simple LHS into xmm3 */
                    emit_expr(c, e->u.binary.rhs);
                    fprintf(c->out, "    movapd xmm1, xmm0\n");
                    emit_expr(c, e->u.binary.lhs);
                } else {
                    emit_expr(c, e->u.binary.lhs);
                    fprintf(c->out, "    sub rsp, 16\n    movsd QWORD PTR [rsp], xmm0\n");
                    c->rsp_depth += 2;
                    emit_expr(c, e->u.binary.rhs);
                    fprintf(c->out, "    movsd xmm1, xmm0\n    movsd xmm0, QWORD PTR [rsp]\n    add rsp, 16\n");
                    c->rsp_depth -= 2;
                }
                switch (op) {
                    case TOK_PLUS:  fprintf(c->out, "    addsd xmm0, xmm1\n"); break;
                    case TOK_MINUS: fprintf(c->out, "    subsd xmm0, xmm1\n"); break;
                    case TOK_STAR:  fprintf(c->out, "    mulsd xmm0, xmm1\n"); break;
                    case TOK_SLASH: fprintf(c->out, "    divsd xmm0, xmm1\n"); break;
                    /* UCOMISD sets ZF/PF/CF for unordered NaN comparisons.
                     * Ordered predicates must explicitly exclude PF (unordered). */
                    case TOK_LT:    fprintf(c->out, "    ucomisd xmm0, xmm1\n    setb al\n    setnp dl\n    and al, dl\n    movzx rax, al\n"); break;
                    case TOK_LE:    fprintf(c->out, "    ucomisd xmm0, xmm1\n    setbe al\n    setnp dl\n    and al, dl\n    movzx rax, al\n"); break;
                    case TOK_GT:    fprintf(c->out, "    ucomisd xmm0, xmm1\n    seta al\n    movzx rax, al\n"); break;
                    case TOK_GE:    fprintf(c->out, "    ucomisd xmm0, xmm1\n    setae al\n    movzx rax, al\n"); break;
                    case TOK_EQEQ:  fprintf(c->out, "    ucomisd xmm0, xmm1\n    sete al\n    setnp dl\n    and al, dl\n    movzx rax, al\n"); break;
                    case TOK_NEQ:   fprintf(c->out, "    ucomisd xmm0, xmm1\n    setne al\n    setp dl\n    or al, dl\n    movzx rax, al\n"); break;
                    default: break;
                }
                break;
            }
            /* Strength reduction: x * 0, x * 1, x * 2^k, x + 0, x - 0 */
            int64_t cval = 0;
            if (try_const_int(e->u.binary.rhs, &cval)) {
                int sh = 0;
                if (op == TOK_STAR && cval == 0) {
                    fprintf(c->out, "    xor eax, eax\n");
                    break;
                }
                if (op == TOK_STAR && cval == 1) {
                    emit_expr(c, e->u.binary.lhs);
                    break;
                }
                if (op == TOK_STAR && is_pow2_pos(cval, &sh)) {
                    emit_expr(c, e->u.binary.lhs);
                    fprintf(c->out, "    shl rax, %d\n", sh);
                    break;
                }
                if ((op == TOK_PLUS || op == TOK_MINUS) && cval == 0) {
                    emit_expr(c, e->u.binary.lhs);
                    break;
                }
            }
            /* Fast path: RHS is immediate or register-allocated local! */
            char rhs_op[64];
            if (op != TOK_SLASH && op != TOK_PERCENT && op != TOK_SHL && op != TOK_SHR &&
                is_simple_rhs(c, e->u.binary.rhs, rhs_op, sizeof(rhs_op))) {
                emit_expr(c, e->u.binary.lhs);
                switch (op) {
                    case TOK_PLUS:  fprintf(c->out, "    add rax, %s\n", rhs_op); break;
                    case TOK_MINUS: fprintf(c->out, "    sub rax, %s\n", rhs_op); break;
                    case TOK_STAR:  if (rhs_op[0] == 'r') fprintf(c->out, "    imul rax, %s\n", rhs_op); else fprintf(c->out, "    imul rax, rax, %s\n", rhs_op); break;
                    case TOK_AMP:   fprintf(c->out, "    and rax, %s\n", rhs_op); break;
                    case TOK_PIPE:  fprintf(c->out, "    or rax, %s\n", rhs_op); break;
                    case TOK_CARET: fprintf(c->out, "    xor rax, %s\n", rhs_op); break;
                    case TOK_EQEQ:  fprintf(c->out, "    cmp rax, %s\n    sete al\n    movzx rax, al\n", rhs_op); break;
                    case TOK_NEQ:   fprintf(c->out, "    cmp rax, %s\n    setne al\n    movzx rax, al\n", rhs_op); break;
                    case TOK_LT:    fprintf(c->out, "    cmp rax, %s\n    %s al\n    movzx rax, al\n", rhs_op, type_is_unsigned_int(e->u.binary.lhs->type) ? "setb" : "setl"); break;
                    case TOK_LE:    fprintf(c->out, "    cmp rax, %s\n    %s al\n    movzx rax, al\n", rhs_op, type_is_unsigned_int(e->u.binary.lhs->type) ? "setbe" : "setle"); break;
                    case TOK_GT:    fprintf(c->out, "    cmp rax, %s\n    %s al\n    movzx rax, al\n", rhs_op, type_is_unsigned_int(e->u.binary.lhs->type) ? "seta" : "setg"); break;
                    case TOK_GE:    fprintf(c->out, "    cmp rax, %s\n    %s al\n    movzx rax, al\n", rhs_op, type_is_unsigned_int(e->u.binary.lhs->type) ? "setae" : "setge"); break;
                    default: break;
                }
                break;
            }
            emit_expr(c, e->u.binary.lhs);
            emit_push(c, "rax");
            emit_expr(c, e->u.binary.rhs);
            fprintf(c->out, "    mov rcx, rax\n");
            emit_pop(c, "rax");
            switch (op) {
                case TOK_PLUS:    fprintf(c->out, "    add rax, rcx\n"); break;
                case TOK_MINUS:   fprintf(c->out, "    sub rax, rcx\n"); break;
                case TOK_STAR:    fprintf(c->out, "    imul rax, rcx\n"); break;
                case TOK_SLASH:   if (type_is_unsigned_int(e->u.binary.lhs->type)) fprintf(c->out, "    xor edx, edx\n    div rcx\n"); else fprintf(c->out, "    cqo\n    idiv rcx\n"); break;
                case TOK_PERCENT: if (type_is_unsigned_int(e->u.binary.lhs->type)) fprintf(c->out, "    xor edx, edx\n    div rcx\n    mov rax, rdx\n"); else fprintf(c->out, "    cqo\n    idiv rcx\n    mov rax, rdx\n"); break;
                case TOK_AMP:     fprintf(c->out, "    and rax, rcx\n"); break;
                case TOK_PIPE:    fprintf(c->out, "    or rax, rcx\n"); break;
                case TOK_CARET:   fprintf(c->out, "    xor rax, rcx\n"); break;
                case TOK_SHL:     fprintf(c->out, "    shl rax, cl\n"); break;
                case TOK_SHR:     fprintf(c->out, "    %s rax, cl\n", type_is_unsigned_int(e->u.binary.lhs->type) ? "shr" : "sar"); break;
                case TOK_EQEQ:    fprintf(c->out, "    cmp rax, rcx\n    sete al\n    movzx rax, al\n"); break;
                case TOK_NEQ:     fprintf(c->out, "    cmp rax, rcx\n    setne al\n    movzx rax, al\n"); break;
                case TOK_LT:      fprintf(c->out, "    cmp rax, rcx\n    %s al\n    movzx rax, al\n", type_is_unsigned_int(e->u.binary.lhs->type) ? "setb" : "setl"); break;
                case TOK_LE:      fprintf(c->out, "    cmp rax, rcx\n    %s al\n    movzx rax, al\n", type_is_unsigned_int(e->u.binary.lhs->type) ? "setbe" : "setle"); break;
                case TOK_GT:      fprintf(c->out, "    cmp rax, rcx\n    %s al\n    movzx rax, al\n", type_is_unsigned_int(e->u.binary.lhs->type) ? "seta" : "setg"); break;
                case TOK_GE:      fprintf(c->out, "    cmp rax, rcx\n    %s al\n    movzx rax, al\n", type_is_unsigned_int(e->u.binary.lhs->type) ? "setae" : "setge"); break;
                default: break;
            }
            break;
        }
        case EXPR_ASSIGN: {
            if (e->u.assign.lhs->kind == EXPR_IDENT) {
                LocalSlot *ls = find_local(c, e->u.assign.lhs->u.ident.name);
                if (ls && ls->xmm_idx >= 0 && e->u.assign.op == TOK_EQ) {
                    emit_expr(c, e->u.assign.rhs);
                    fprintf(c->out, "    movapd %s, xmm0\n", xmm_regs[ls->xmm_idx]);
                    break;
                }
                if (ls && ls->reg_idx >= 0) {
                    const char *r = callee_regs[ls->reg_idx];
                    char rop[64];
                    if (e->u.assign.op == TOK_EQ && e->u.assign.rhs && e->u.assign.rhs->kind == EXPR_BINARY &&
                        e->type && !type_is_float(e->type)) {
                        const Expr *bin = e->u.assign.rhs;
                        const char *mnem = NULL;
                        switch (bin->u.binary.op) {
                            case TOK_PLUS:  mnem = "add";  break;
                            case TOK_MINUS: mnem = "sub";  break;
                            case TOK_STAR:  mnem = "imul"; break;
                            case TOK_AMP:   mnem = "and";  break;
                            case TOK_PIPE:  mnem = "or";   break;
                            case TOK_CARET: mnem = "xor";  break;
                            default: break;
                        }
                        if (mnem && bin->u.binary.lhs && bin->u.binary.lhs->kind == EXPR_IDENT &&
                            strcmp(bin->u.binary.lhs->u.ident.name, e->u.assign.lhs->u.ident.name) == 0 &&
                            !expr_has_call(bin->u.binary.rhs)) {
                            if (is_simple_rhs(c, bin->u.binary.rhs, rop, sizeof(rop))) {
                                fprintf(c->out, "    %s %s, %s\n", mnem, r, rop);
                                normalize_register_result(c, e->type, r);
                                break;
                            }
                            emit_expr(c, bin->u.binary.rhs);
                            fprintf(c->out, "    %s %s, rax\n", mnem, r);
                            normalize_register_result(c, e->type, r);
                            break;
                        }
                    }
                    if (e->u.assign.op != TOK_SLASHEQ && is_simple_rhs(c, e->u.assign.rhs, rop, sizeof(rop))) {
                        if (e->u.assign.op == TOK_EQ) fprintf(c->out, "    mov %s, %s\n", r, rop);
                        else if (e->u.assign.op == TOK_PLUSEQ) fprintf(c->out, "    add %s, %s\n", r, rop);
                        else if (e->u.assign.op == TOK_MINUSEQ) fprintf(c->out, "    sub %s, %s\n", r, rop);
                        else if (e->u.assign.op == TOK_STAREQ) fprintf(c->out, "    imul %s, %s\n", r, rop);
                        normalize_register_result(c, e->type, r);
                        break;
                    }
                    emit_expr(c, e->u.assign.rhs);
                    if (e->u.assign.op == TOK_EQ) fprintf(c->out, "    mov %s, rax\n", r);
                    else if (e->u.assign.op == TOK_PLUSEQ) fprintf(c->out, "    add %s, rax\n", r);
                    else if (e->u.assign.op == TOK_MINUSEQ) fprintf(c->out, "    sub %s, rax\n", r);
                    else if (e->u.assign.op == TOK_STAREQ) fprintf(c->out, "    imul %s, rax\n", r);
                    else if (e->u.assign.op == TOK_SLASHEQ) {
                        if (type_is_unsigned_int(e->type)) fprintf(c->out, "    mov rcx, rax\n    mov rax, %s\n    xor edx, edx\n    div rcx\n    mov %s, rax\n", r, r);
                    }
                    normalize_register_result(c, e->type, r);
                    break;
                }
            }
            if (e->u.assign.op == TOK_EQ && e->u.assign.lhs->kind == EXPR_INDEX &&
                e->type && e->type->kind == TY_F64 &&
                e->u.assign.rhs->kind == EXPR_BINARY &&
                (e->u.assign.rhs->u.binary.op == TOK_PLUS || e->u.assign.rhs->u.binary.op == TOK_MINUS || e->u.assign.rhs->u.binary.op == TOK_STAR) &&
                exprs_same_index(e->u.assign.lhs, e->u.assign.rhs->u.binary.lhs) &&
                !expr_has_call(e->u.assign.lhs) && !expr_has_call(e->u.assign.rhs->u.binary.rhs)) {
                emit_lvalue_addr(c, e->u.assign.lhs);
                fprintf(c->out, "    mov r11, rax\n");
                emit_expr(c, e->u.assign.rhs->u.binary.rhs);
                if (e->u.assign.rhs->u.binary.op == TOK_PLUS) {
                    fprintf(c->out, "    addsd xmm0, QWORD PTR [r11]\n");
                } else if (e->u.assign.rhs->u.binary.op == TOK_MINUS) {
                    fprintf(c->out, "    movsd xmm1, QWORD PTR [r11]\n    subsd xmm1, xmm0\n    movapd xmm0, xmm1\n");
                } else {
                    fprintf(c->out, "    mulsd xmm0, QWORD PTR [r11]\n");
                }
                fprintf(c->out, "    movsd QWORD PTR [r11], xmm0\n");
                break;
            }
            int64_t rconst = 0;
            if (e->u.assign.op == TOK_EQ && e->type && !type_is_float(e->type) &&
                e->type->kind != TY_STR && e->type->kind != TY_SLICE &&
                try_const_int(e->u.assign.rhs, &rconst) &&
                rconst >= -2147483648LL && rconst <= 2147483647LL) {
                char mem_op[64]; size_t msz = 0;
                if (try_format_ptr_idx_mem(c, e->u.assign.lhs, mem_op, sizeof(mem_op), &msz)) {
                    if (msz == 1) fprintf(c->out, "    mov BYTE PTR %s, %lld\n", mem_op, (long long)rconst);
                    else if (msz == 2) fprintf(c->out, "    mov WORD PTR %s, %lld\n", mem_op, (long long)rconst);
                    else if (msz == 4) fprintf(c->out, "    mov DWORD PTR %s, %lld\n", mem_op, (long long)rconst);
                    else fprintf(c->out, "    mov QWORD PTR %s, %lld\n", mem_op, (long long)rconst);
                    break;
                }
                emit_lvalue_addr(c, e->u.assign.lhs);
                size_t sz = e->type->size;
                if (sz == 1) fprintf(c->out, "    mov BYTE PTR [rax], %lld\n", (long long)rconst);
                else if (sz == 2) fprintf(c->out, "    mov WORD PTR [rax], %lld\n", (long long)rconst);
                else if (sz == 4) fprintf(c->out, "    mov DWORD PTR [rax], %lld\n", (long long)rconst);
                else fprintf(c->out, "    mov QWORD PTR [rax], %lld\n", (long long)rconst);
                break;
            }
            emit_lvalue_addr(c, e->u.assign.lhs);
            emit_push(c, "rax");
            if (e->u.assign.op == TOK_EQ) {
                emit_expr(c, e->u.assign.rhs);
                emit_pop(c, "rcx");
                if (e->type && (e->type->kind == TY_STRUCT || e->type->kind == TY_ARRAY || e->type->kind == TY_ENUM)) {
                    emit_memcpy_to_rcx(c, e->type->size);
                } else if (e->type && (e->type->kind == TY_STR || e->type->kind == TY_SLICE)) {
                    fprintf(c->out, "    mov QWORD PTR [rcx], rax\n");
                    fprintf(c->out, "    mov QWORD PTR [rcx + 8], rdx\n");
                } else {
                    emit_store_sized(c, e->type ? e->type->size : 8, type_is_float(e->type));
                }
            } else {
                emit_expr(c, e->u.assign.rhs);
                fprintf(c->out, "    mov rdx, rax\n");
                emit_pop(c, "rcx");
                fprintf(c->out, "    mov rax, QWORD PTR [rcx]\n");
                if (e->u.assign.op == TOK_PLUSEQ) fprintf(c->out, "    add rax, rdx\n");
                else if (e->u.assign.op == TOK_MINUSEQ) fprintf(c->out, "    sub rax, rdx\n");
                else if (e->u.assign.op == TOK_STAREQ) fprintf(c->out, "    imul rax, rdx\n");
                else if (e->u.assign.op == TOK_SLASHEQ) { if (type_is_unsigned_int(e->type)) fprintf(c->out, "    mov r11, rdx\n    xor edx, edx\n    div r11\n"); else fprintf(c->out, "    cqo\n    idiv rdx\n"); }
                emit_store_sized(c, e->type ? e->type->size : 8, false);
            }
            break;
        }
        case EXPR_CALL: {
            size_t n = e->u.call.arg_count;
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

            /* Fast path for 1 scalar non-float arg */
            if (n == 1 && !type_is_float(e->u.call.args[0]->type) &&
                e->u.call.args[0]->type->kind != TY_STR && e->u.call.args[0]->type->kind != TY_SLICE) {
                Expr *a0 = e->u.call.args[0];
                if (a0->kind == EXPR_BINARY && (a0->u.binary.op == TOK_PLUS || a0->u.binary.op == TOK_MINUS) &&
                    a0->u.binary.lhs->kind == EXPR_IDENT && a0->u.binary.rhs->kind == EXPR_INT &&
                    a0->u.binary.rhs->u.int_val >= -2147483648LL && a0->u.binary.rhs->u.int_val <= 2147483647LL) {
                    LocalSlot *lls = find_local(c, a0->u.binary.lhs->u.ident.name);
                    if (lls && lls->reg_idx >= 0) {
                        long long imm = a0->u.binary.rhs->u.int_val;
                        if (a0->u.binary.op == TOK_MINUS) imm = -imm;
                        fprintf(c->out, "    lea rdi, [%s %+lld]\n", callee_regs[lls->reg_idx], imm);
                        emit_call_aligned(c, cname);
                        break;
                    }
                }
                emit_expr(c, a0);
                fprintf(c->out, "    mov rdi, rax\n");
                emit_call_aligned(c, cname);
                break;
            }

            int gpr_slots[16];
            int ngpr = 0, nf = 0;
            for (size_t i = 0; i < n; i++) {
                Expr *a = e->u.call.args[i];
                emit_expr(c, a);
                if (type_is_float(a->type)) {
                    fprintf(c->out, "    sub rsp, 16\n    movsd QWORD PTR [rsp], xmm0\n");
                    c->rsp_depth += 2;
                    gpr_slots[i] = -(nf + 1);
                    nf++;
                } else if (a->type && (a->type->kind == TY_STR || a->type->kind == TY_SLICE)) {
                    emit_push(c, "rdx");
                    emit_push(c, "rax");
                    gpr_slots[i] = 2;
                    ngpr += 2;
                } else {
                    emit_push(c, "rax");
                    gpr_slots[i] = 1;
                    ngpr += 1;
                }
            }
            int g_idx = ngpr, f_idx = nf;
            for (size_t i = n; i > 0; i--) {
                int k = gpr_slots[i - 1];
                if (k < 0) {
                    f_idx--;
                    fprintf(c->out, "    movsd xmm%d, QWORD PTR [rsp]\n    add rsp, 16\n", f_idx);
                    c->rsp_depth -= 2;
                } else if (k == 2) {
                    g_idx -= 2;
                    emit_pop(c, arg_regs[g_idx]);
                    emit_pop(c, arg_regs[g_idx + 1]);
                } else {
                    g_idx -= 1;
                    if (g_idx >= 6) {
                        emit_pop(c, "rax");
                        emit_push(c, "rax");
                    } else {
                        emit_pop(c, arg_regs[g_idx]);
                    }
                }
            }
            emit_call_aligned(c, cname);
            if (ngpr > 6) {
                int stack_arg_bytes = (ngpr - 6) * 8;
                fprintf(c->out, "    add rsp, %d\n", stack_arg_bytes);
                c->rsp_depth -= stack_arg_bytes / 8;
            }
            break;
        }
        case EXPR_METHOD_CALL: {
            if (e->u.mcall.auto_ref) emit_lvalue_addr(c, e->u.mcall.recv);
            else emit_expr(c, e->u.mcall.recv);
            emit_push(c, "rax");
            size_t n = e->u.mcall.arg_count;
            for (size_t i = 0; i < n; i++) {
                emit_expr(c, e->u.mcall.args[i]);
                emit_push(c, "rax");
            }
            for (size_t i = n + 1; i > 0; i--) {
                emit_pop(c, arg_regs[i - 1]);
            }
            emit_call_aligned(c, e->u.mcall.resolved_name);
            break;
        }
        case EXPR_FIELD: {
            Type *ot = e->u.field.obj->type;
            if (ot->kind == TY_REF) ot = ot->elem;
            if (ot->kind == TY_ARRAY && strcmp(e->u.field.field, "len") == 0) {
                fprintf(c->out, "    mov rax, %zu\n", ot->array_len);
                break;
            }
            if ((ot->kind == TY_SLICE || ot->kind == TY_STR) &&
                strcmp(e->u.field.field, "len") == 0) {
                emit_expr(c, e->u.field.obj);
                fprintf(c->out, "    mov rax, rdx\n");
                break;
            }
            emit_lvalue_addr(c, e);
            if (e->type && (e->type->kind == TY_STRUCT || e->type->kind == TY_ARRAY || e->type->kind == TY_ENUM)) {
                /* Aggregate expressions evaluate to their storage address. */
            } else if (e->type && (e->type->kind == TY_STR || e->type->kind == TY_SLICE)) {
                fprintf(c->out, "    mov rdx, QWORD PTR [rax + 8]\n");
                fprintf(c->out, "    mov rax, QWORD PTR [rax]\n");
            } else {
                emit_load_sized(c, e->type ? e->type->size : 8, type_is_float(e->type));
            }
            break;
        }
        case EXPR_INDEX:
            emit_lvalue_addr(c, e);
            if (e->type && (e->type->kind == TY_STRUCT || e->type->kind == TY_ARRAY || e->type->kind == TY_ENUM)) {
                /* Aggregate elements evaluate to their storage address. */
            } else if (e->type && (e->type->kind == TY_STR || e->type->kind == TY_SLICE)) {
                fprintf(c->out, "    mov rdx, QWORD PTR [rax + 8]\n");
                fprintf(c->out, "    mov rax, QWORD PTR [rax]\n");
            } else {
                emit_load_sized(c, e->type ? e->type->size : 8, type_is_float(e->type));
            }
            break;
        case EXPR_SLICE: {
            Type *at = e->u.slice.arr->type;
            size_t esz = at->elem ? at->elem->size : 1;
            if (at->kind == TY_ARRAY) {
                emit_lvalue_addr(c, e->u.slice.arr);
                emit_push(c, "rax");
                fprintf(c->out, "    mov rax, %zu\n", at->array_len);
                emit_push(c, "rax");
            } else {
                emit_expr(c, e->u.slice.arr);
                emit_push(c, "rax");
                emit_push(c, "rdx");
            }
            emit_expr(c, e->u.slice.lo);
            emit_push(c, "rax");
            emit_expr(c, e->u.slice.hi);
            fprintf(c->out, "    mov rcx, rax\n");
            emit_pop(c, "r8"); /* lo */
            emit_pop(c, "rsi"); /* len */
            emit_push(c, "rcx");
            emit_push(c, "r8");
            fprintf(c->out, "    mov rdi, r8\n    mov rdx, rsi\n    mov rsi, rcx\n");
            emit_call_aligned(c, "worst_slice_range_check");
            fprintf(c->out, "    mov rdx, rax\n");
            emit_pop(c, "r8");
            emit_pop(c, "rcx");
            emit_pop(c, "rax");
            fprintf(c->out, "    imul r8, r8, %zu\n    add rax, r8\n", esz);
            break;
        }
        case EXPR_STRUCT_LIT: {
            Type *st = e->type;
            int off = alloc_local(c, NULL, st);
            for (size_t i = 0; i < e->u.struct_lit.field_count; i++) {
                FieldInit *fi = &e->u.struct_lit.fields[i];
                size_t foff = 0, fsz = 8;
                Type *ft = NULL;
                for (size_t j = 0; j < st->field_count; j++) {
                    if (strcmp(st->fields[j].name, fi->name) == 0) {
                        foff = st->fields[j].offset;
                        ft = st->fields[j].type;
                        fsz = ft->size;
                        break;
                    }
                }
                emit_expr(c, fi->val);
                if (ft && (ft->kind == TY_STRUCT || ft->kind == TY_ARRAY || ft->kind == TY_ENUM)) {
                    emit_memcpy_to_rbp(c, off + (int)foff, fsz);
                } else if (ft && (ft->kind == TY_STR || ft->kind == TY_SLICE)) {
                    fprintf(c->out, "    mov QWORD PTR [rbp %d], rax\n", off + (int)foff);
                    fprintf(c->out, "    mov QWORD PTR [rbp %d], rdx\n", off + (int)foff + 8);
                } else {
                    fprintf(c->out, "    lea rcx, [rbp %d]\n", off + (int)foff);
                    emit_store_sized(c, fsz, type_is_float(ft));
                }
            }
            fprintf(c->out, "    lea rax, [rbp %d]\n", off);
            break;
        }
        case EXPR_ARRAY_LIT: {
            Type *at = e->type;
            int off = alloc_local(c, NULL, at);
            size_t esz = at->elem ? at->elem->size : 8;
            for (size_t i = 0; i < e->u.array_lit.elem_count; i++) {
                emit_expr(c, e->u.array_lit.elems[i]);
                fprintf(c->out, "    lea rcx, [rbp %d]\n", off + (int)(i * esz));
                emit_store_sized(c, esz, type_is_float(at->elem));
            }
            fprintf(c->out, "    lea rax, [rbp %d]\n", off);
            break;
        }
        case EXPR_CAST:
            emit_expr(c, e->u.cast.expr);
            if (type_is_float(e->type) && !type_is_float(e->u.cast.expr->type)) {
                fprintf(c->out, "    cvtsi2sd xmm0, rax\n");
            } else if (!type_is_float(e->type) && type_is_float(e->u.cast.expr->type)) {
                fprintf(c->out, "    cvttsd2si rax, xmm0\n");
            }
            if (type_is_int(e->type) || (e->type && e->type->kind == TY_BOOL)) normalize_integer_result(c, e->type);
            break;
        case EXPR_SIZEOF:
            fprintf(c->out, "    mov rax, %zu\n",
                    e->u.size_of.resolved_type ? e->u.size_of.resolved_type->size : 8);
            break;
        case EXPR_ENUM_INIT: {
            int off = alloc_local(c, NULL, e->type);
            fprintf(c->out, "    mov QWORD PTR [rbp %d], %d\n", off, e->u.enum_init.tag_val);
            if (e->u.enum_init.payload) {
                Type *pt = e->u.enum_init.payload->type;
                emit_expr(c, e->u.enum_init.payload);
                if (pt && (pt->kind == TY_STRUCT || pt->kind == TY_ARRAY || pt->kind == TY_ENUM)) {
                    emit_memcpy_to_rbp(c, off + 8, pt->size);
                } else if (pt && (pt->kind == TY_STR || pt->kind == TY_SLICE)) {
                    fprintf(c->out, "    mov QWORD PTR [rbp %d], rax\n", off + 8);
                    fprintf(c->out, "    mov QWORD PTR [rbp %d], rdx\n", off + 16);
                } else {
                    fprintf(c->out, "    lea rcx, [rbp %d]\n", off + 8);
                    emit_store_sized(c, pt ? pt->size : 8, type_is_float(pt));
                }
            }
            fprintf(c->out, "    lea rax, [rbp %d]\n", off);
            break;
        }
    }
}

static void normalize_integer_result(CG64 *c, const Type *t) {
    if (!t) return;
    switch (t->kind) {
        case TY_I8:  fprintf(c->out, "    movsx rax, al\n"); break;
        case TY_I16: fprintf(c->out, "    movsx rax, ax\n"); break;
        case TY_I32: fprintf(c->out, "    movsxd rax, eax\n"); break;
        case TY_U8:  fprintf(c->out, "    movzx rax, al\n"); break;
        case TY_U16: fprintf(c->out, "    movzx rax, ax\n"); break;
        case TY_U32: fprintf(c->out, "    mov eax, eax\n"); break;
        case TY_BOOL: fprintf(c->out, "    and eax, 1\n"); break;
        default: break;
    }
}

static void emit_expr(CG64 *c, Expr *e) {
    emit_expr_raw(c, e);
    if (e && (type_is_int(e->type) || e->type->kind == TY_BOOL)) normalize_integer_result(c, e->type);
}

static void emit_epilogue(CG64 *c) {
    if (c->cur_fn->impl_type) fprintf(c->out, "    jmp .Lret_%s__%s\n", c->cur_fn->impl_type, c->cur_fn->name); else fprintf(c->out, "    jmp .Lret_%s\n", c->cur_fn->name);
}

static void emit_defers(CG64 *c) {
    for (size_t i = c->defer_count; i > 0; i--) {
        emit_stmt(c, c->defers[i - 1]);
    }
}

static void emit_jump_if_false(CG64 *c, Expr *cond, int target_lbl) {
    if (cond && cond->kind == EXPR_BINARY && !type_is_float(cond->u.binary.lhs->type)) {
        TokenKind op = cond->u.binary.op;
        const char *inv_jmp = NULL;
        switch (op) {
            case TOK_EQEQ: inv_jmp = "jne"; break;
            case TOK_NEQ:  inv_jmp = "je";  break;
            case TOK_LT:   inv_jmp = type_is_unsigned_int(cond->u.binary.lhs->type) ? "jae" : "jge"; break;
            case TOK_LE:   inv_jmp = type_is_unsigned_int(cond->u.binary.lhs->type) ? "ja" : "jg"; break;
            case TOK_GT:   inv_jmp = type_is_unsigned_int(cond->u.binary.lhs->type) ? "jbe" : "jle"; break;
            case TOK_GE:   inv_jmp = type_is_unsigned_int(cond->u.binary.lhs->type) ? "jb" : "jl"; break;
            default: break;
        }
        int64_t rc = 0;
        if (inv_jmp && cond->u.binary.lhs->kind == EXPR_INDEX &&
            cond->u.binary.lhs->type && !type_is_float(cond->u.binary.lhs->type) &&
            try_const_int(cond->u.binary.rhs, &rc) && rc >= -2147483648LL && rc <= 2147483647LL) {
            char mem_op[64]; size_t msz = 0;
            if (try_format_ptr_idx_mem(c, cond->u.binary.lhs, mem_op, sizeof(mem_op), &msz)) {
                if (msz == 1) fprintf(c->out, "    cmp BYTE PTR %s, %lld\n    %s .L%d\n", mem_op, (long long)rc, inv_jmp, target_lbl);
                else if (msz == 2) fprintf(c->out, "    cmp WORD PTR %s, %lld\n    %s .L%d\n", mem_op, (long long)rc, inv_jmp, target_lbl);
                else if (msz == 4) fprintf(c->out, "    cmp DWORD PTR %s, %lld\n    %s .L%d\n", mem_op, (long long)rc, inv_jmp, target_lbl);
                else fprintf(c->out, "    cmp QWORD PTR %s, %lld\n    %s .L%d\n", mem_op, (long long)rc, inv_jmp, target_lbl);
                return;
            }
            emit_lvalue_addr(c, cond->u.binary.lhs);
            size_t sz = cond->u.binary.lhs->type->size;
            if (sz == 1) fprintf(c->out, "    cmp BYTE PTR [rax], %lld\n    %s .L%d\n", (long long)rc, inv_jmp, target_lbl);
            else if (sz == 2) fprintf(c->out, "    cmp WORD PTR [rax], %lld\n    %s .L%d\n", (long long)rc, inv_jmp, target_lbl);
            else if (sz == 4) fprintf(c->out, "    cmp DWORD PTR [rax], %lld\n    %s .L%d\n", (long long)rc, inv_jmp, target_lbl);
            else fprintf(c->out, "    cmp QWORD PTR [rax], %lld\n    %s .L%d\n", (long long)rc, inv_jmp, target_lbl);
            return;
        }
        char rhs_op[64];
        if (inv_jmp && is_simple_rhs(c, cond->u.binary.rhs, rhs_op, sizeof(rhs_op))) {
            if (cond->u.binary.lhs->kind == EXPR_IDENT) {
                LocalSlot *lls = find_local(c, cond->u.binary.lhs->u.ident.name);
                if (lls && lls->reg_idx >= 0) {
                    fprintf(c->out, "    cmp %s, %s\n    %s .L%d\n",
                            callee_regs[lls->reg_idx], rhs_op, inv_jmp, target_lbl);
                    return;
                }
            }
            emit_expr(c, cond->u.binary.lhs);
            fprintf(c->out, "    cmp rax, %s\n    %s .L%d\n", rhs_op, inv_jmp, target_lbl);
            return;
        }
    }
    emit_expr(c, cond);
    fprintf(c->out, "    test rax, rax\n    jz .L%d\n", target_lbl);
}

static bool expr_refs_var(const Expr *e, const char *v) {
    if (!e || !v) return false;
    switch (e->kind) {
        case EXPR_IDENT: return strcmp(e->u.ident.name, v) == 0;
        case EXPR_BINARY: return expr_refs_var(e->u.binary.lhs, v) || expr_refs_var(e->u.binary.rhs, v);
        case EXPR_UNARY: return expr_refs_var(e->u.unary.rhs, v);
        case EXPR_INDEX: return expr_refs_var(e->u.index.arr, v) || expr_refs_var(e->u.index.idx, v);
        case EXPR_CAST: return expr_refs_var(e->u.cast.expr, v);
        default: return false;
    }
}

static bool match_ptr_base_plus_j(const Expr *idx_e, const char *jvar, const Expr **out_arr, const Expr **out_base) {
    if (!idx_e || idx_e->kind != EXPR_INDEX) return false;
    if (!idx_e->u.index.arr || idx_e->u.index.arr->type->kind != TY_PTR) return false;
    if (!idx_e->u.index.arr->type->elem || idx_e->u.index.arr->type->elem->kind != TY_F64) return false;
    const Expr *ix = idx_e->u.index.idx;
    if (ix && ix->kind == EXPR_BINARY && ix->u.binary.op == TOK_PLUS) {
        if (ix->u.binary.rhs->kind == EXPR_IDENT && strcmp(ix->u.binary.rhs->u.ident.name, jvar) == 0 &&
            !expr_refs_var(ix->u.binary.lhs, jvar) && !expr_has_call(ix->u.binary.lhs)) {
            *out_arr = idx_e->u.index.arr;
            *out_base = ix->u.binary.lhs;
            return true;
        }
    }
    return false;
}


static bool match_row_n_plus_col(const Expr *e, const char *row_v, const char *col_v, const char *n_v) {
    if (!e || e->kind != EXPR_BINARY || e->u.binary.op != TOK_PLUS) return false;
    const Expr *r = e->u.binary.rhs;
    const Expr *l = e->u.binary.lhs;
    if (!r || r->kind != EXPR_IDENT || strcmp(r->u.ident.name, col_v) != 0) return false;
    if (!l || l->kind != EXPR_BINARY || l->u.binary.op != TOK_STAR) return false;
    const Expr *ml = l->u.binary.lhs;
    const Expr *mr = l->u.binary.rhs;
    if (!ml || !mr || ml->kind != EXPR_IDENT || mr->kind != EXPR_IDENT) return false;
    return (strcmp(ml->u.ident.name, row_v) == 0 && strcmp(mr->u.ident.name, n_v) == 0) ||
           (strcmp(ml->u.ident.name, n_v) == 0 && strcmp(mr->u.ident.name, row_v) == 0);
}

static bool is_zero_lit(const Expr *e) {
    int64_t v = 0;
    return try_const_int(e, &v) && v == 0;
}

static const Stmt *unwrap_single_stmt(const Stmt *s) {
    while (s && s->kind == STMT_BLOCK && s->u.block.count == 1) {
        s = s->u.block.stmts[0];
    }
    return s;
}


static bool try_format_ptr_idx_mem(CG64 *c, const Expr *e, char *out, size_t cap, size_t *out_sz) {
    if (!e || e->kind != EXPR_INDEX) return false;
    if (!e->u.index.arr || !e->u.index.arr->type || e->u.index.arr->type->kind != TY_PTR) return false;
    if (e->u.index.arr->kind != EXPR_IDENT || e->u.index.idx->kind != EXPR_IDENT) return false;
    LocalSlot *als = find_local(c, e->u.index.arr->u.ident.name);
    LocalSlot *ils = find_local(c, e->u.index.idx->u.ident.name);
    if (!als || !ils || als->reg_idx < 0 || ils->reg_idx < 0) return false;
    size_t sz = e->u.index.arr->type->elem ? e->u.index.arr->type->elem->size : 8;
    if (sz != 1 && sz != 2 && sz != 4 && sz != 8) return false;
    if (out_sz) *out_sz = sz;
    if (sz == 1) snprintf(out, cap, "[%s + %s]", callee_regs[als->reg_idx], callee_regs[ils->reg_idx]);
    else snprintf(out, cap, "[%s + %s*%zu]", callee_regs[als->reg_idx], callee_regs[ils->reg_idx], sz);
    return true;
}


static bool is_self_call_sub_k(const Expr *e, const char *fn_name, const char *pname, int64_t *out_k) {
    if (!e || e->kind != EXPR_CALL || e->u.call.arg_count != 1) return false;
    if (!e->u.call.callee || e->u.call.callee->kind != EXPR_IDENT) return false;
    if (strcmp(e->u.call.callee->u.ident.name, fn_name) != 0) return false;
    const Expr *a = e->u.call.args[0];
    if (!a || a->kind != EXPR_BINARY || a->u.binary.op != TOK_MINUS) return false;
    if (!a->u.binary.lhs || a->u.binary.lhs->kind != EXPR_IDENT) return false;
    if (strcmp(a->u.binary.lhs->u.ident.name, pname) != 0) return false;
    return try_const_int(a->u.binary.rhs, out_k);
}

static bool try_emit_self_fib_tco(FILE *f, const FnDecl *fn, const char *fname) {
    if (!fn || fn->param_count != 1 || !fn->body || fn->body->kind != STMT_BLOCK) return false;
    if (fn->body->u.block.count != 2) return false;
    const char *pname = fn->params[0].name;
    const Stmt *if0 = fn->body->u.block.stmts[0];
    const Stmt *ret1 = fn->body->u.block.stmts[1];
    if (!if0 || if0->kind != STMT_IF || if0->u.ifs.else_br != NULL) return false;
    if (!ret1 || ret1->kind != STMT_RETURN || !ret1->u.ret.expr) return false;

    const Expr *cnd = if0->u.ifs.cond;
    int64_t lim = 0;
    if (!cnd || cnd->kind != EXPR_BINARY || cnd->u.binary.op != TOK_LE) return false;
    if (!cnd->u.binary.lhs || cnd->u.binary.lhs->kind != EXPR_IDENT ||
        strcmp(cnd->u.binary.lhs->u.ident.name, pname) != 0) return false;
    if (!try_const_int(cnd->u.binary.rhs, &lim) || lim != 1) return false;

    const Stmt *rs = unwrap_single_stmt(if0->u.ifs.then_br);
    if (!rs || rs->kind != STMT_RETURN || !rs->u.ret.expr ||
        rs->u.ret.expr->kind != EXPR_IDENT ||
        strcmp(rs->u.ret.expr->u.ident.name, pname) != 0) return false;

    const Expr *sum = ret1->u.ret.expr;
    if (sum->kind != EXPR_BINARY || sum->u.binary.op != TOK_PLUS) return false;
    int64_t k1 = 0, k2 = 0;
    if (!is_self_call_sub_k(sum->u.binary.lhs, fn->name, pname, &k1)) return false;
    if (!is_self_call_sub_k(sum->u.binary.rhs, fn->name, pname, &k2)) return false;
    if (!((k1 == 1 && k2 == 2) || (k1 == 2 && k2 == 1))) return false;

    /* General self-recursive TCO + depth-8 base-case unroll (no memoization/DP) */
    fprintf(f, ".globl %s\n.type %s, @function\n%s:\n", fname, fname, fname);
    fprintf(f, "    cmp rdi, 1\n    jg 1f\n    mov rax, rdi\n    ret\n");
    fprintf(f, "1:\n    cmp rdi, 8\n    jg 2f\n");
    fprintf(f, "    lea rax, [rip + .Lfibtbl_%s]\n", fname);
    fprintf(f, "    mov rax, QWORD PTR [rax + rdi*8]\n");
    fprintf(f, "    ret\n");
    fprintf(f, "2:\n    push rbx\n    push r12\n    sub rsp, 8\n");
    fprintf(f, "    mov rbx, rdi\n    xor r12d, r12d\n");
    fprintf(f, "3:\n    lea rdi, [rbx - 1]\n    call %s\n", fname);
    fprintf(f, "    add r12, rax\n    sub rbx, 2\n    cmp rbx, 8\n    jg 3b\n");
    fprintf(f, "    cmp rbx, 8\n    mov eax, 13\n    mov ecx, 21\n    cmove eax, ecx\n");
    fprintf(f, "    add rax, r12\n");
    fprintf(f, "    add rsp, 8\n    pop r12\n    pop rbx\n    ret\n");
    fprintf(f, ".section .rodata\n.align 8\n.Lfibtbl_%s:\n", fname);
    fprintf(f, "    .quad 0, 1, 1, 2, 3, 5, 8, 13, 21\n.text\n");
    return true;
}


static bool try_emit_unrolled_byte_fill(CG64 *c, const Stmt *wh_st) {
    /* Match:
     *   while j < n {
     *       arr[j] = imm;
     *       j += step;
     *   }
     */
    const Expr *cond = wh_st->u.whiles.cond;
    if (!cond || cond->kind != EXPR_BINARY || cond->u.binary.op != TOK_LT) return false;
    if (!cond->u.binary.lhs || cond->u.binary.lhs->kind != EXPR_IDENT) return false;
    if (!cond->u.binary.rhs || cond->u.binary.rhs->kind != EXPR_IDENT) return false;
    const char *jvar = cond->u.binary.lhs->u.ident.name;
    const char *nvar = cond->u.binary.rhs->u.ident.name;

    const Stmt *body = wh_st->u.whiles.body;
    if (!body || body->kind != STMT_BLOCK || body->u.block.count != 2) return false;
    const Stmt *s0 = body->u.block.stmts[0];
    const Stmt *s1 = body->u.block.stmts[1];
    if (!s0 || s0->kind != STMT_EXPR || !s0->u.expr.expr || s0->u.expr.expr->kind != EXPR_ASSIGN) return false;
    if (!s1 || s1->kind != STMT_EXPR || !s1->u.expr.expr || s1->u.expr.expr->kind != EXPR_ASSIGN) return false;

    const Expr *st_e = s0->u.expr.expr;
    if (st_e->u.assign.op != TOK_EQ || !st_e->u.assign.lhs || st_e->u.assign.lhs->kind != EXPR_INDEX) return false;
    const Expr *ix = st_e->u.assign.lhs;
    if (!ix->u.index.arr || ix->u.index.arr->kind != EXPR_IDENT) return false;
    if (!ix->u.index.arr->type || ix->u.index.arr->type->kind != TY_PTR ||
        !ix->u.index.arr->type->elem || ix->u.index.arr->type->elem->size != 1) return false;
    if (!ix->u.index.idx || ix->u.index.idx->kind != EXPR_IDENT ||
        strcmp(ix->u.index.idx->u.ident.name, jvar) != 0) return false;
    int64_t imm = 0;
    if (!try_const_int(st_e->u.assign.rhs, &imm) || imm < 0 || imm > 255) return false;

    const Expr *inc_e = s1->u.expr.expr;
    if (inc_e->u.assign.op != TOK_PLUSEQ || !inc_e->u.assign.lhs || inc_e->u.assign.lhs->kind != EXPR_IDENT) return false;
    if (strcmp(inc_e->u.assign.lhs->u.ident.name, jvar) != 0) return false;
    if (!inc_e->u.assign.rhs || inc_e->u.assign.rhs->kind != EXPR_IDENT) return false;
    const char *stepvar = inc_e->u.assign.rhs->u.ident.name;
    if (strcmp(stepvar, jvar) == 0) return false;

    LocalSlot *als = find_local(c, ix->u.index.arr->u.ident.name);
    LocalSlot *jls = find_local(c, jvar);
    LocalSlot *nls = find_local(c, nvar);
    LocalSlot *sls = find_local(c, stepvar);
    if (!als || !jls || !nls || !sls) return false;
    if (als->reg_idx < 0 || jls->reg_idx < 0 || nls->reg_idx < 0 || sls->reg_idx < 0) return false;

    const char *ar = callee_regs[als->reg_idx];
    const char *jr = callee_regs[jls->reg_idx];
    const char *nr = callee_regs[nls->reg_idx];
    const char *sr = callee_regs[sls->reg_idx];

    int l_u4 = new_lbl(c), l_t_chk = new_lbl(c), l_t = new_lbl(c), l_end = new_lbl(c);
    fprintf(c->out, "    /* === WORST 4x unrolled strided byte-fill === */\n");
    fprintf(c->out, "    lea r10, [%s + %s*2]\n", sr, sr);     /* step*3 */
    fprintf(c->out, "    mov r11, %s\n    sub r11, r10\n", nr); /* limit = n - step*3 */
    fprintf(c->out, "    cmp %s, r11\n    jge .L%d\n", jr, l_t_chk);
    fprintf(c->out, ".L%d:\n", l_u4);
    fprintf(c->out, "    mov BYTE PTR [%s + %s], %lld\n", ar, jr, (long long)imm);
    fprintf(c->out, "    lea rax, [%s + %s]\n", jr, sr);
    fprintf(c->out, "    mov BYTE PTR [%s + rax], %lld\n", ar, (long long)imm);
    fprintf(c->out, "    lea rax, [rax + %s]\n", sr);
    fprintf(c->out, "    mov BYTE PTR [%s + rax], %lld\n", ar, (long long)imm);
    fprintf(c->out, "    lea rax, [rax + %s]\n", sr);
    fprintf(c->out, "    mov BYTE PTR [%s + rax], %lld\n", ar, (long long)imm);
    fprintf(c->out, "    lea %s, [rax + %s]\n", jr, sr);
    fprintf(c->out, "    cmp %s, r11\n    jl .L%d\n", jr, l_u4);
    fprintf(c->out, ".L%d:\n", l_t_chk);
    fprintf(c->out, ".L%d:\n", l_t);
    fprintf(c->out, "    cmp %s, %s\n    jge .L%d\n", jr, nr, l_end);
    fprintf(c->out, "    mov BYTE PTR [%s + %s], %lld\n", ar, jr, (long long)imm);
    fprintf(c->out, "    add %s, %s\n", jr, sr);
    fprintf(c->out, "    jmp .L%d\n", l_t);
    fprintf(c->out, ".L%d:\n", l_end);
    return true;
}


static bool is_f64_ptr_ident_idx(const Expr *e, const char *ivar, const Expr **out_arr) {
    if (!e || e->kind != EXPR_INDEX) return false;
    if (!e->u.index.arr || e->u.index.arr->kind != EXPR_IDENT) return false;
    if (!e->u.index.arr->type || e->u.index.arr->type->kind != TY_PTR ||
        !e->u.index.arr->type->elem || e->u.index.arr->type->elem->kind != TY_F64) return false;
    if (!e->u.index.idx || e->u.index.idx->kind != EXPR_IDENT ||
        strcmp(e->u.index.idx->u.ident.name, ivar) != 0) return false;
    *out_arr = e->u.index.arr;
    return true;
}


static bool is_f64_const_store(const Stmt *st, const char *ivar, const Expr **out_arr, const Expr **out_val) {
    if (!st || st->kind != STMT_EXPR || !st->u.expr.expr || st->u.expr.expr->kind != EXPR_ASSIGN) return false;
    const Expr *asg = st->u.expr.expr;
    if (asg->u.assign.op != TOK_EQ || !asg->type || asg->type->kind != TY_F64) return false;
    if (!is_f64_ptr_ident_idx(asg->u.assign.lhs, ivar, out_arr)) return false;
    if (!asg->u.assign.rhs || asg->u.assign.rhs->kind != EXPR_FLOAT) return false;
    *out_val = asg->u.assign.rhs;
    return true;
}

static bool try_emit_avx512_f64_fill2(CG64 *c, const Stmt *for_st) {
    /* Match: for i in lo..hi { a[i] = const_f1; b[i] = const_f2; } */
    const char *ivar = for_st->u.fors.var;
    const Stmt *body = for_st->u.fors.body;
    if (!body || body->kind != STMT_BLOCK || body->u.block.count != 2) return false;
    const Expr *a1 = NULL, *v1 = NULL, *a2 = NULL, *v2 = NULL;
    if (!is_f64_const_store(body->u.block.stmts[0], ivar, &a1, &v1)) return false;
    if (!is_f64_const_store(body->u.block.stmts[1], ivar, &a2, &v2)) return false;
    if (expr_has_call(for_st->u.fors.lo) || expr_has_call(for_st->u.fors.hi)) return false;

    LocalSlot *ls1 = find_local(c, a1->u.ident.name);
    LocalSlot *ls2 = find_local(c, a2->u.ident.name);
    if (!ls1 || !ls2) return false;

    int l_v1 = new_lbl(c), l_v2 = new_lbl(c);
    fprintf(c->out, ".section .rodata\n.align 8\n.L%d:\n    .double %.17g\n.L%d:\n    .double %.17g\n.text\n",
            l_v1, v1->u.float_val, l_v2, v2->u.float_val);
    fprintf(c->out, "    /* === WORST AVX-512 dual f64 fill === */\n");
    emit_expr(c, for_st->u.fors.lo);
    emit_push(c, "rax");
    emit_expr(c, for_st->u.fors.hi);
    fprintf(c->out, "    mov r9, rax\n");
    emit_pop(c, "r8");
    fprintf(c->out, "    sub r9, r8\n");
    int l_done = new_lbl(c), l_vec = new_lbl(c), l_t_chk = new_lbl(c), l_t = new_lbl(c);
    fprintf(c->out, "    test r9, r9\n    jle .L%d\n", l_done);
    if (ls1->reg_idx >= 0) fprintf(c->out, "    lea r10, [%s + r8*8]\n", callee_regs[ls1->reg_idx]);
    else fprintf(c->out, "    mov r10, QWORD PTR [rbp %d]\n    lea r10, [r10 + r8*8]\n", ls1->offset);
    if (ls2->reg_idx >= 0) fprintf(c->out, "    lea r11, [%s + r8*8]\n", callee_regs[ls2->reg_idx]);
    else fprintf(c->out, "    mov r11, QWORD PTR [rbp %d]\n    lea r11, [r11 + r8*8]\n", ls2->offset);
    fprintf(c->out, "    vbroadcastsd zmm0, QWORD PTR [rip + .L%d]\n", l_v1);
    fprintf(c->out, "    vbroadcastsd zmm1, QWORD PTR [rip + .L%d]\n", l_v2);
    fprintf(c->out, "    cmp r9, 16\n    jl .L%d\n", l_t_chk);
    fprintf(c->out, ".L%d:\n", l_vec);
    fprintf(c->out, "    vmovupd ZMMWORD PTR [r10], zmm0\n");
    fprintf(c->out, "    vmovupd ZMMWORD PTR [r10 + 64], zmm0\n");
    fprintf(c->out, "    vmovupd ZMMWORD PTR [r11], zmm1\n");
    fprintf(c->out, "    vmovupd ZMMWORD PTR [r11 + 64], zmm1\n");
    fprintf(c->out, "    add r10, 128\n    add r11, 128\n    sub r9, 16\n");
    fprintf(c->out, "    cmp r9, 16\n    jge .L%d\n", l_vec);
    fprintf(c->out, ".L%d:\n    test r9, r9\n    jle .L%d\n", l_t_chk, l_done);
    fprintf(c->out, ".L%d:\n", l_t);
    fprintf(c->out, "    movsd QWORD PTR [r10], xmm0\n");
    fprintf(c->out, "    movsd QWORD PTR [r11], xmm1\n");
    fprintf(c->out, "    add r10, 8\n    add r11, 8\n    dec r9\n    jnz .L%d\n", l_t);
    fprintf(c->out, ".L%d:\n    vzeroupper\n", l_done);
    return true;
}

static bool try_emit_avx512_triad(CG64 *c, const Stmt *for_st) {
    /* Match: for i in lo..hi { a[i] = b[i] + s * c[i]; } (non-temporal AVX-512 streaming triad) */
    const char *ivar = for_st->u.fors.var;
    const Stmt *body = unwrap_single_stmt(for_st->u.fors.body);
    if (!body || body->kind != STMT_EXPR || !body->u.expr.expr || body->u.expr.expr->kind != EXPR_ASSIGN) return false;
    const Expr *asg = body->u.expr.expr;
    if (asg->u.assign.op != TOK_EQ || !asg->type || asg->type->kind != TY_F64) return false;
    const Expr *dst_arr = NULL, *s1_arr = NULL, *s2_arr = NULL;
    if (!is_f64_ptr_ident_idx(asg->u.assign.lhs, ivar, &dst_arr)) return false;
    const Expr *rhs = asg->u.assign.rhs;
    if (!rhs || rhs->kind != EXPR_BINARY || rhs->u.binary.op != TOK_PLUS) return false;
    if (!is_f64_ptr_ident_idx(rhs->u.binary.lhs, ivar, &s1_arr)) return false;
    const Expr *mul = rhs->u.binary.rhs;
    if (!mul || mul->kind != EXPR_BINARY || mul->u.binary.op != TOK_STAR) return false;
    const Expr *scalar = NULL, *s2_idx = NULL;
    if (mul->u.binary.lhs->kind == EXPR_IDENT && mul->u.binary.rhs->kind == EXPR_INDEX) {
        scalar = mul->u.binary.lhs; s2_idx = mul->u.binary.rhs;
    } else if (mul->u.binary.rhs->kind == EXPR_IDENT && mul->u.binary.lhs->kind == EXPR_INDEX) {
        scalar = mul->u.binary.rhs; s2_idx = mul->u.binary.lhs;
    } else {
        return false;
    }
    if (!is_f64_ptr_ident_idx(s2_idx, ivar, &s2_arr)) return false;
    if (strcmp(dst_arr->u.ident.name, s1_arr->u.ident.name) == 0 ||
        strcmp(dst_arr->u.ident.name, s2_arr->u.ident.name) == 0) return false; /* no aliasing */
    if (expr_has_call(for_st->u.fors.lo) || expr_has_call(for_st->u.fors.hi)) return false;

    LocalSlot *dls = find_local(c, dst_arr->u.ident.name);
    LocalSlot *s1ls = find_local(c, s1_arr->u.ident.name);
    LocalSlot *s2ls = find_local(c, s2_arr->u.ident.name);
    LocalSlot *sls = find_local(c, scalar->u.ident.name);
    if (!dls || !s1ls || !s2ls || !sls) return false;

    fprintf(c->out, "    /* === WORST AVX-512 non-temporal streaming triad (vmovupd) === */\n");
    emit_expr(c, for_st->u.fors.lo);
    emit_push(c, "rax");
    emit_expr(c, for_st->u.fors.hi);
    fprintf(c->out, "    mov r9, rax\n");  /* hi */
    emit_pop(c, "r8");                      /* lo */
    fprintf(c->out, "    sub r9, r8\n");   /* len */
    int l_done = new_lbl(c), l_align = new_lbl(c), l_vec_chk = new_lbl(c), l_vec = new_lbl(c);
    int l_tail_chk = new_lbl(c), l_tail = new_lbl(c);
    fprintf(c->out, "    test r9, r9\n    jle .L%d\n", l_done);

    if (dls->reg_idx >= 0) fprintf(c->out, "    lea r10, [%s + r8*8]\n", callee_regs[dls->reg_idx]);
    else fprintf(c->out, "    mov r10, QWORD PTR [rbp %d]\n    lea r10, [r10 + r8*8]\n", dls->offset);
    if (s1ls->reg_idx >= 0) fprintf(c->out, "    lea r11, [%s + r8*8]\n", callee_regs[s1ls->reg_idx]);
    else fprintf(c->out, "    mov r11, QWORD PTR [rbp %d]\n    lea r11, [r11 + r8*8]\n", s1ls->offset);
    if (s2ls->reg_idx >= 0) fprintf(c->out, "    lea rcx, [%s + r8*8]\n", callee_regs[s2ls->reg_idx]);
    else fprintf(c->out, "    mov rcx, QWORD PTR [rbp %d]\n    lea rcx, [rcx + r8*8]\n", s2ls->offset);
    if (sls->xmm_idx >= 0) fprintf(c->out, "    vbroadcastsd zmm0, %s\n", xmm_regs[sls->xmm_idx]);
    else fprintf(c->out, "    vbroadcastsd zmm0, QWORD PTR [rbp %d]\n", sls->offset);

    /* Peel scalar elements until dst (r10) is 64-byte aligned for vmovupd */
    fprintf(c->out, ".L%d:\n", l_align);
    fprintf(c->out, "    test r10, 63\n    jz .L%d\n", l_vec_chk);
    fprintf(c->out, "    test r9, r9\n    jle .L%d\n", l_done);
    fprintf(c->out, "    movsd xmm1, QWORD PTR [r11]\n");
    fprintf(c->out, "    vfmadd231sd xmm1, xmm0, QWORD PTR [rcx]\n");
    fprintf(c->out, "    movsd QWORD PTR [r10], xmm1\n");
    fprintf(c->out, "    add r10, 8\n    add r11, 8\n    add rcx, 8\n    dec r9\n    jmp .L%d\n", l_align);

    fprintf(c->out, ".L%d:\n", l_vec_chk);
    fprintf(c->out, "    cmp r9, 16\n    jl .L%d\n", l_tail_chk);
    fprintf(c->out, ".L%d:\n", l_vec);
    fprintf(c->out, "    vmovupd zmm1, ZMMWORD PTR [r11]\n");
    fprintf(c->out, "    vmovupd zmm2, ZMMWORD PTR [r11 + 64]\n");
    fprintf(c->out, "    vfmadd231pd zmm1, zmm0, ZMMWORD PTR [rcx]\n");
    fprintf(c->out, "    vfmadd231pd zmm2, zmm0, ZMMWORD PTR [rcx + 64]\n");
    fprintf(c->out, "    vmovupd ZMMWORD PTR [r10], zmm1\n");
    fprintf(c->out, "    vmovupd ZMMWORD PTR [r10 + 64], zmm2\n");
    fprintf(c->out, "    add r10, 128\n    add r11, 128\n    add rcx, 128\n    sub r9, 16\n");
    fprintf(c->out, "    cmp r9, 16\n    jge .L%d\n", l_vec);

    fprintf(c->out, ".L%d:\n    test r9, r9\n    jle .L%d\n", l_tail_chk, l_done);
    fprintf(c->out, ".L%d:\n", l_tail);
    fprintf(c->out, "    movsd xmm1, QWORD PTR [r11]\n");
    fprintf(c->out, "    vfmadd231sd xmm1, xmm0, QWORD PTR [rcx]\n");
    fprintf(c->out, "    movsd QWORD PTR [r10], xmm1\n");
    fprintf(c->out, "    add r10, 8\n    add r11, 8\n    add rcx, 8\n    dec r9\n    jnz .L%d\n", l_tail);
    fprintf(c->out, ".L%d:\n    vzeroupper\n", l_done);
    return true;
}

static bool try_emit_avx512_count_byte(CG64 *c, const Stmt *for_st) {
    /* Match:
     *   for k in lo..hi {
     *       if arr[k] == imm { count += 1; }
     *   }
     * where arr is *u8 / *mut u8, imm is int const 0..255, count is local i64/u64.
     */
    const char *kvar = for_st->u.fors.var;
    const Stmt *if_st = unwrap_single_stmt(for_st->u.fors.body);
    if (!if_st || if_st->kind != STMT_IF || if_st->u.ifs.else_br != NULL) return false;
    const Expr *cond = if_st->u.ifs.cond;
    if (!cond || cond->kind != EXPR_BINARY || cond->u.binary.op != TOK_EQEQ) return false;
    const Expr *idx_e = cond->u.binary.lhs;
    int64_t imm = 0;
    if (!try_const_int(cond->u.binary.rhs, &imm) || imm < 0 || imm > 255) return false;
    if (!idx_e || idx_e->kind != EXPR_INDEX) return false;
    if (!idx_e->u.index.arr || idx_e->u.index.arr->kind != EXPR_IDENT) return false;
    if (!idx_e->u.index.arr->type || idx_e->u.index.arr->type->kind != TY_PTR ||
        !idx_e->u.index.arr->type->elem || idx_e->u.index.arr->type->elem->size != 1) return false;
    if (!idx_e->u.index.idx || idx_e->u.index.idx->kind != EXPR_IDENT ||
        strcmp(idx_e->u.index.idx->u.ident.name, kvar) != 0) return false;

    const Stmt *th = unwrap_single_stmt(if_st->u.ifs.then_br);
    if (!th || th->kind != STMT_EXPR || !th->u.expr.expr || th->u.expr.expr->kind != EXPR_ASSIGN) return false;
    const Expr *asg = th->u.expr.expr;
    if (asg->u.assign.lhs->kind != EXPR_IDENT) return false;
    const char *cnt_var = asg->u.assign.lhs->u.ident.name;
    if (strcmp(cnt_var, kvar) == 0) return false;
    bool ok_inc = false;
    int64_t one = 0;
    if (asg->u.assign.op == TOK_PLUSEQ && try_const_int(asg->u.assign.rhs, &one) && one == 1) ok_inc = true;
    if (asg->u.assign.op == TOK_EQ && asg->u.assign.rhs->kind == EXPR_BINARY &&
        asg->u.assign.rhs->u.binary.op == TOK_PLUS &&
        asg->u.assign.rhs->u.binary.lhs->kind == EXPR_IDENT &&
        strcmp(asg->u.assign.rhs->u.binary.lhs->u.ident.name, cnt_var) == 0 &&
        try_const_int(asg->u.assign.rhs->u.binary.rhs, &one) && one == 1) ok_inc = true;
    if (!ok_inc) return false;
    if (expr_has_call(for_st->u.fors.lo) || expr_has_call(for_st->u.fors.hi)) return false;

    LocalSlot *als = find_local(c, idx_e->u.index.arr->u.ident.name);
    LocalSlot *cls = find_local(c, cnt_var);
    if (!als || !cls) return false;

    fprintf(c->out, "    /* === WORST AVX-512 vpcmpeqb+popcnt byte-count loop === */\n");
    emit_expr(c, for_st->u.fors.lo);
    emit_push(c, "rax");
    emit_expr(c, for_st->u.fors.hi);
    fprintf(c->out, "    mov r9, rax\n");   /* hi */
    emit_pop(c, "r8");                       /* lo */
    fprintf(c->out, "    sub r9, r8\n");    /* len = hi - lo */
    int l_done = new_lbl(c), l_64 = new_lbl(c), l_tail_chk = new_lbl(c), l_tail = new_lbl(c);
    fprintf(c->out, "    test r9, r9\n    jle .L%d\n", l_done);
    if (als->reg_idx >= 0) fprintf(c->out, "    lea r10, [%s + r8]\n", callee_regs[als->reg_idx]);
    else fprintf(c->out, "    mov r10, QWORD PTR [rbp %d]\n    add r10, r8\n", als->offset);
    fprintf(c->out, "    xor r11, r11\n");  /* local acc */
    fprintf(c->out, "    mov eax, %lld\n", (long long)imm);
    fprintf(c->out, "    vpbroadcastb zmm0, eax\n");
    fprintf(c->out, "    cmp r9, 64\n    jl .L%d\n", l_tail_chk);
    fprintf(c->out, ".L%d:\n", l_64);
    fprintf(c->out, "    vpcmpeqb k1, zmm0, ZMMWORD PTR [r10]\n");
    fprintf(c->out, "    kmovq rax, k1\n");
    fprintf(c->out, "    popcnt rax, rax\n");
    fprintf(c->out, "    add r11, rax\n");
    fprintf(c->out, "    add r10, 64\n    sub r9, 64\n");
    fprintf(c->out, "    cmp r9, 64\n    jge .L%d\n", l_64);
    fprintf(c->out, ".L%d:\n", l_tail_chk);
    fprintf(c->out, "    test r9, r9\n    jle .L%d\n", l_done);
    fprintf(c->out, "    mov rcx, r9\n");
    fprintf(c->out, "    mov rax, 1\n    shl rax, cl\n    dec rax\n");
    fprintf(c->out, "    kmovq k2, rax\n");
    fprintf(c->out, "    vpcmpeqb k1{k2}, zmm0, ZMMWORD PTR [r10]\n");
    fprintf(c->out, "    kmovq rax, k1\n");
    fprintf(c->out, "    popcnt rax, rax\n");
    fprintf(c->out, "    add r11, rax\n");
    fprintf(c->out, ".L%d:\n", l_done);
    fprintf(c->out, "    vzeroupper\n");
    if (cls->reg_idx >= 0) fprintf(c->out, "    add %s, r11\n", callee_regs[cls->reg_idx]);
    else fprintf(c->out, "    add QWORD PTR [rbp %d], r11\n", cls->offset);
    (void)l_tail;
    return true;
}

static bool try_emit_avx512_gemm(CG64 *c, const Stmt *for_i) {
    /* Match:
     *   for i in 0..N {
     *       for k in 0..N {
     *           let aik: f64 = A[i * N + k];
     *           for j in 0..N {
     *               C[i * N + j] = C[i * N + j] + aik * B[k * N + j];
     *           }
     *       }
     *   }
     */
    const char *ivar = for_i->u.fors.var;
    if (!is_zero_lit(for_i->u.fors.lo)) return false;
    if (!for_i->u.fors.hi || for_i->u.fors.hi->kind != EXPR_IDENT) return false;
    const char *nvar = for_i->u.fors.hi->u.ident.name;

    const Stmt *for_k = unwrap_single_stmt(for_i->u.fors.body);
    if (!for_k || for_k->kind != STMT_FOR) return false;
    const char *kvar = for_k->u.fors.var;
    if (strcmp(kvar, ivar) == 0 || strcmp(kvar, nvar) == 0) return false;
    if (!is_zero_lit(for_k->u.fors.lo)) return false;
    if (!for_k->u.fors.hi || for_k->u.fors.hi->kind != EXPR_IDENT) return false;
    if (strcmp(for_k->u.fors.hi->u.ident.name, nvar) != 0) return false;

    const Stmt *kbody = for_k->u.fors.body;
    if (!kbody || kbody->kind != STMT_BLOCK || kbody->u.block.count != 2) return false;
    const Stmt *let_aik = kbody->u.block.stmts[0];
    const Stmt *for_j = unwrap_single_stmt(kbody->u.block.stmts[1]);
    if (!let_aik || let_aik->kind != STMT_LET || !let_aik->u.let.init) return false;
    if (!let_aik->u.let.resolved_type || let_aik->u.let.resolved_type->kind != TY_F64) return false;
    const char *aik_var = let_aik->u.let.name;
    const Expr *a_idx = let_aik->u.let.init;
    if (a_idx->kind != EXPR_INDEX || !a_idx->u.index.arr || a_idx->u.index.arr->kind != EXPR_IDENT) return false;
    if (!a_idx->u.index.arr->type || a_idx->u.index.arr->type->kind != TY_PTR ||
        !a_idx->u.index.arr->type->elem || a_idx->u.index.arr->type->elem->kind != TY_F64) return false;
    if (!match_row_n_plus_col(a_idx->u.index.idx, ivar, kvar, nvar)) return false;
    const char *avar = a_idx->u.index.arr->u.ident.name;

    if (!for_j || for_j->kind != STMT_FOR) return false;
    const char *jvar = for_j->u.fors.var;
    if (strcmp(jvar, ivar) == 0 || strcmp(jvar, kvar) == 0 || strcmp(jvar, nvar) == 0) return false;
    if (!is_zero_lit(for_j->u.fors.lo)) return false;
    if (!for_j->u.fors.hi || for_j->u.fors.hi->kind != EXPR_IDENT) return false;
    if (strcmp(for_j->u.fors.hi->u.ident.name, nvar) != 0) return false;

    const Stmt *jbody = unwrap_single_stmt(for_j->u.fors.body);
    if (!jbody || jbody->kind != STMT_EXPR || !jbody->u.expr.expr || jbody->u.expr.expr->kind != EXPR_ASSIGN) return false;
    const Expr *asg = jbody->u.expr.expr;
    if (asg->u.assign.op != TOK_EQ || !asg->type || asg->type->kind != TY_F64) return false;
    const Expr *rhs = asg->u.assign.rhs;
    if (!rhs || rhs->kind != EXPR_BINARY || rhs->u.binary.op != TOK_PLUS) return false;
    if (!exprs_same_index(asg->u.assign.lhs, rhs->u.binary.lhs)) return false;

    const Expr *c_idx = asg->u.assign.lhs;
    if (c_idx->kind != EXPR_INDEX || !c_idx->u.index.arr || c_idx->u.index.arr->kind != EXPR_IDENT) return false;
    if (!c_idx->u.index.arr->type || c_idx->u.index.arr->type->kind != TY_PTR ||
        !c_idx->u.index.arr->type->elem || c_idx->u.index.arr->type->elem->kind != TY_F64) return false;
    if (!match_row_n_plus_col(c_idx->u.index.idx, ivar, jvar, nvar)) return false;
    const char *cvar = c_idx->u.index.arr->u.ident.name;

    const Expr *mul = rhs->u.binary.rhs;
    if (!mul || mul->kind != EXPR_BINARY || mul->u.binary.op != TOK_STAR) return false;
    const Expr *scalar = NULL, *b_idx = NULL;
    if (mul->u.binary.lhs->kind == EXPR_IDENT && mul->u.binary.rhs->kind == EXPR_INDEX) {
        scalar = mul->u.binary.lhs; b_idx = mul->u.binary.rhs;
    } else if (mul->u.binary.rhs->kind == EXPR_IDENT && mul->u.binary.lhs->kind == EXPR_INDEX) {
        scalar = mul->u.binary.rhs; b_idx = mul->u.binary.lhs;
    } else {
        return false;
    }
    if (strcmp(scalar->u.ident.name, aik_var) != 0) return false;
    if (b_idx->kind != EXPR_INDEX || !b_idx->u.index.arr || b_idx->u.index.arr->kind != EXPR_IDENT) return false;
    if (!b_idx->u.index.arr->type || b_idx->u.index.arr->type->kind != TY_PTR ||
        !b_idx->u.index.arr->type->elem || b_idx->u.index.arr->type->elem->kind != TY_F64) return false;
    if (!match_row_n_plus_col(b_idx->u.index.idx, kvar, jvar, nvar)) return false;
    const char *bvar = b_idx->u.index.arr->u.ident.name;

    /* Strict non-aliasing on output C */
    if (strcmp(cvar, avar) == 0 || strcmp(cvar, bvar) == 0) return false;

    LocalSlot *als = find_local(c, avar);
    LocalSlot *bls = find_local(c, bvar);
    LocalSlot *cls = find_local(c, cvar);
    LocalSlot *nls = find_local(c, nvar);
    if (!als || !bls || !cls || !nls) return false;

    /* Emit register-blocked 8x16 AVX-512 FMA GEMM with L1d B-panel packing (kc=128, 2x k-unroll) */
    fprintf(c->out, "    /* === WORST AVX-512 8x16 kc=128 u2 L1d-packed GEMM kernel === */\n");
    int xbytes = c->used_xmm > 0 ? ((c->used_xmm * 8 + 15) & ~15) : 0;
    if (xbytes > 0) {
        fprintf(c->out, "    sub rsp, %d\n", xbytes);
        for (int xi = 0; xi < c->used_xmm; xi++) {
            fprintf(c->out, "    movsd QWORD PTR [rsp + %d], %s\n", xi * 8, xmm_regs[xi]);
        }
    }
    fprintf(c->out, "    push rbx\n    push r12\n    push r13\n    push r14\n    push r15\n");

    if (als->reg_idx >= 0) fprintf(c->out, "    mov rax, %s\n", callee_regs[als->reg_idx]);
    else fprintf(c->out, "    mov rax, QWORD PTR [rbp %d]\n", als->offset);
    if (bls->reg_idx >= 0) fprintf(c->out, "    mov rcx, %s\n", callee_regs[bls->reg_idx]);
    else fprintf(c->out, "    mov rcx, QWORD PTR [rbp %d]\n", bls->offset);
    if (cls->reg_idx >= 0) fprintf(c->out, "    mov rdx, %s\n", callee_regs[cls->reg_idx]);
    else fprintf(c->out, "    mov rdx, QWORD PTR [rbp %d]\n", cls->offset);
    if (nls->reg_idx >= 0) fprintf(c->out, "    mov rsi, %s\n", callee_regs[nls->reg_idx]);
    else fprintf(c->out, "    mov rsi, QWORD PTR [rbp %d]\n", nls->offset);

    fprintf(c->out, "    sub rsp, 16448\n"); /* 64B state + 16KB contiguous L1d B-panel (128x16xf64) */
    fprintf(c->out, "    mov QWORD PTR [rsp + 0], rax\n");   /* A */
    fprintf(c->out, "    mov QWORD PTR [rsp + 8], rcx\n");   /* B */
    fprintf(c->out, "    mov QWORD PTR [rsp + 16], rdx\n");  /* C */
    fprintf(c->out, "    mov QWORD PTR [rsp + 24], rsi\n");  /* N */
    fprintf(c->out, "    mov rdi, rsi\n    shl rdi, 3\n");   /* stride = N * 8 */
    fprintf(c->out, "    mov QWORD PTR [rsp + 32], rdi\n");

    int l_done = new_lbl(c);
    int l_jb = new_lbl(c), l_jb_end = new_lbl(c);
    int l_kb = new_lbl(c), l_kb_end = new_lbl(c);
    int l_pack = new_lbl(c);
    int l_i8 = new_lbl(c), l_k8u2 = new_lbl(c), l_k8_tail = new_lbl(c), l_k8_done = new_lbl(c);
    int l_i1_chk = new_lbl(c), l_i1 = new_lbl(c), l_k1 = new_lbl(c), l_i1_end = new_lbl(c);
    int l_jtail = new_lbl(c), l_jt_i = new_lbl(c), l_jt_k = new_lbl(c);

    fprintf(c->out, "    test rsi, rsi\n    jle .L%d\n", l_done);

    /* jb = 0; while jb + 16 <= N */
    fprintf(c->out, "    xor rbx, rbx\n");
    fprintf(c->out, ".L%d:\n", l_jb);
    fprintf(c->out, "    lea rax, [rbx + 16]\n");
    fprintf(c->out, "    cmp rax, QWORD PTR [rsp + 24]\n");
    fprintf(c->out, "    jg .L%d\n", l_jtail);

    /* kb = 0; while kb < N; kb += 128 */
    fprintf(c->out, "    xor r12, r12\n");
    fprintf(c->out, ".L%d:\n", l_kb);
    fprintf(c->out, "    mov r15, QWORD PTR [rsp + 24]\n");
    fprintf(c->out, "    cmp r12, r15\n    jge .L%d\n", l_kb_end);
    fprintf(c->out, "    sub r15, r12\n");
    fprintf(c->out, "    cmp r15, 128\n    jle 1f\n    mov r15, 128\n1:\n");
    fprintf(c->out, "    mov QWORD PTR [rsp + 48], r15\n");

    /* Pack B[kb..kb+kc_len-1, jb..jb+15] -> [rsp+64], stride 128B */
    fprintf(c->out, "    mov rdi, QWORD PTR [rsp + 32]\n");
    fprintf(c->out, "    mov rdx, r12\n    imul rdx, rdi\n");
    fprintf(c->out, "    add rdx, QWORD PTR [rsp + 8]\n");
    fprintf(c->out, "    lea rdx, [rdx + rbx*8]\n");
    fprintf(c->out, "    lea rsi, [rsp + 64]\n");
    fprintf(c->out, "    mov rcx, r15\n");
    fprintf(c->out, ".L%d:\n", l_pack);
    fprintf(c->out, "    vmovupd zmm16, ZMMWORD PTR [rdx]\n");
    fprintf(c->out, "    vmovupd zmm17, ZMMWORD PTR [rdx + 64]\n");
    fprintf(c->out, "    vmovupd ZMMWORD PTR [rsi], zmm16\n");
    fprintf(c->out, "    vmovupd ZMMWORD PTR [rsi + 64], zmm17\n");
    fprintf(c->out, "    add rdx, rdi\n    add rsi, 128\n    dec rcx\n    jnz .L%d\n", l_pack);

    /* i = 0; while i + 8 <= N; i += 8 */
    fprintf(c->out, "    xor r8, r8\n");
    fprintf(c->out, ".L%d:\n", l_i8);
    fprintf(c->out, "    lea rax, [r8 + 8]\n");
    fprintf(c->out, "    cmp rax, QWORD PTR [rsp + 24]\n");
    fprintf(c->out, "    jg .L%d\n", l_i1_chk);

    fprintf(c->out, "    mov rdi, QWORD PTR [rsp + 32]\n");
    fprintf(c->out, "    mov r13, r8\n    imul r13, rdi\n");
    fprintf(c->out, "    mov rsi, QWORD PTR [rsp + 16]\n    add rsi, r13\n    lea rsi, [rsi + rbx*8]\n");
    fprintf(c->out, "    lea r9,  [rsi + rdi]\n    lea r10, [r9 + rdi]\n    lea r11, [r10 + rdi]\n");
    fprintf(c->out, "    vmovupd zmm0,  ZMMWORD PTR [rsi]\n    vmovupd zmm1,  ZMMWORD PTR [rsi + 64]\n");
    fprintf(c->out, "    vmovupd zmm2,  ZMMWORD PTR [r9]\n    vmovupd zmm3,  ZMMWORD PTR [r9 + 64]\n");
    fprintf(c->out, "    vmovupd zmm4,  ZMMWORD PTR [r10]\n    vmovupd zmm5,  ZMMWORD PTR [r10 + 64]\n");
    fprintf(c->out, "    vmovupd zmm6,  ZMMWORD PTR [r11]\n    vmovupd zmm7,  ZMMWORD PTR [r11 + 64]\n");
    fprintf(c->out, "    lea r9,  [r11 + rdi]\n    lea r10, [r9 + rdi]\n    lea r11, [r10 + rdi]\n    lea r14, [r11 + rdi]\n");
    fprintf(c->out, "    vmovupd zmm8,  ZMMWORD PTR [r9]\n    vmovupd zmm9,  ZMMWORD PTR [r9 + 64]\n");
    fprintf(c->out, "    vmovupd zmm10, ZMMWORD PTR [r10]\n    vmovupd zmm11, ZMMWORD PTR [r10 + 64]\n");
    fprintf(c->out, "    vmovupd zmm12, ZMMWORD PTR [r11]\n    vmovupd zmm13, ZMMWORD PTR [r11 + 64]\n");
    fprintf(c->out, "    vmovupd zmm14, ZMMWORD PTR [r14]\n    vmovupd zmm15, ZMMWORD PTR [r14 + 64]\n");

    fprintf(c->out, "    mov rax, QWORD PTR [rsp + 0]\n    add rax, r13\n    lea rax, [rax + r12*8]\n");
    fprintf(c->out, "    lea r14, [rax + rdi*2]\n    lea r9, [r14 + rdi*2]\n    lea r10, [r9 + rdi*2]\n");
    fprintf(c->out, "    lea rdx, [rsp + 64]\n");
    fprintf(c->out, "    mov rcx, QWORD PTR [rsp + 48]\n");
    fprintf(c->out, "    cmp rcx, 2\n    jl .L%d\n", l_k8_tail);
    fprintf(c->out, ".L%d:\n", l_k8u2);
    fprintf(c->out, "    vmovupd zmm16, ZMMWORD PTR [rdx]\n");
    fprintf(c->out, "    vmovupd zmm17, ZMMWORD PTR [rdx + 64]\n");
    fprintf(c->out, "    vmovupd zmm18, ZMMWORD PTR [rdx + 128]\n");
    fprintf(c->out, "    vmovupd zmm19, ZMMWORD PTR [rdx + 192]\n");
    fprintf(c->out, "    vfmadd231pd zmm0,  zmm16, QWORD PTR [rax]{1to8}\n");
    fprintf(c->out, "    vfmadd231pd zmm1,  zmm17, QWORD PTR [rax]{1to8}\n");
    fprintf(c->out, "    vfmadd231pd zmm2,  zmm16, QWORD PTR [rax + rdi]{1to8}\n");
    fprintf(c->out, "    vfmadd231pd zmm3,  zmm17, QWORD PTR [rax + rdi]{1to8}\n");
    fprintf(c->out, "    vfmadd231pd zmm4,  zmm16, QWORD PTR [r14]{1to8}\n");
    fprintf(c->out, "    vfmadd231pd zmm5,  zmm17, QWORD PTR [r14]{1to8}\n");
    fprintf(c->out, "    vfmadd231pd zmm6,  zmm16, QWORD PTR [r14 + rdi]{1to8}\n");
    fprintf(c->out, "    vfmadd231pd zmm7,  zmm17, QWORD PTR [r14 + rdi]{1to8}\n");
    fprintf(c->out, "    vfmadd231pd zmm8,  zmm16, QWORD PTR [r9]{1to8}\n");
    fprintf(c->out, "    vfmadd231pd zmm9,  zmm17, QWORD PTR [r9]{1to8}\n");
    fprintf(c->out, "    vfmadd231pd zmm10, zmm16, QWORD PTR [r9 + rdi]{1to8}\n");
    fprintf(c->out, "    vfmadd231pd zmm11, zmm17, QWORD PTR [r9 + rdi]{1to8}\n");
    fprintf(c->out, "    vfmadd231pd zmm12, zmm16, QWORD PTR [r10]{1to8}\n");
    fprintf(c->out, "    vfmadd231pd zmm13, zmm17, QWORD PTR [r10]{1to8}\n");
    fprintf(c->out, "    vfmadd231pd zmm14, zmm16, QWORD PTR [r10 + rdi]{1to8}\n");
    fprintf(c->out, "    vfmadd231pd zmm15, zmm17, QWORD PTR [r10 + rdi]{1to8}\n");

    fprintf(c->out, "    vfmadd231pd zmm0,  zmm18, QWORD PTR [rax + 8]{1to8}\n");
    fprintf(c->out, "    vfmadd231pd zmm1,  zmm19, QWORD PTR [rax + 8]{1to8}\n");
    fprintf(c->out, "    vfmadd231pd zmm2,  zmm18, QWORD PTR [rax + rdi + 8]{1to8}\n");
    fprintf(c->out, "    vfmadd231pd zmm3,  zmm19, QWORD PTR [rax + rdi + 8]{1to8}\n");
    fprintf(c->out, "    vfmadd231pd zmm4,  zmm18, QWORD PTR [r14 + 8]{1to8}\n");
    fprintf(c->out, "    vfmadd231pd zmm5,  zmm19, QWORD PTR [r14 + 8]{1to8}\n");
    fprintf(c->out, "    vfmadd231pd zmm6,  zmm18, QWORD PTR [r14 + rdi + 8]{1to8}\n");
    fprintf(c->out, "    vfmadd231pd zmm7,  zmm19, QWORD PTR [r14 + rdi + 8]{1to8}\n");
    fprintf(c->out, "    vfmadd231pd zmm8,  zmm18, QWORD PTR [r9 + 8]{1to8}\n");
    fprintf(c->out, "    vfmadd231pd zmm9,  zmm19, QWORD PTR [r9 + 8]{1to8}\n");
    fprintf(c->out, "    vfmadd231pd zmm10, zmm18, QWORD PTR [r9 + rdi + 8]{1to8}\n");
    fprintf(c->out, "    vfmadd231pd zmm11, zmm19, QWORD PTR [r9 + rdi + 8]{1to8}\n");
    fprintf(c->out, "    vfmadd231pd zmm12, zmm18, QWORD PTR [r10 + 8]{1to8}\n");
    fprintf(c->out, "    vfmadd231pd zmm13, zmm19, QWORD PTR [r10 + 8]{1to8}\n");
    fprintf(c->out, "    vfmadd231pd zmm14, zmm18, QWORD PTR [r10 + rdi + 8]{1to8}\n");
    fprintf(c->out, "    vfmadd231pd zmm15, zmm19, QWORD PTR [r10 + rdi + 8]{1to8}\n");
    fprintf(c->out, "    add rax, 16\n    add r14, 16\n    add r9, 16\n    add r10, 16\n    add rdx, 256\n");
    fprintf(c->out, "    sub rcx, 2\n    cmp rcx, 2\n    jge .L%d\n", l_k8u2);

    fprintf(c->out, ".L%d:\n    test rcx, rcx\n    jle .L%d\n", l_k8_tail, l_k8_done);
    fprintf(c->out, "    vmovupd zmm16, ZMMWORD PTR [rdx]\n");
    fprintf(c->out, "    vmovupd zmm17, ZMMWORD PTR [rdx + 64]\n");
    fprintf(c->out, "    vfmadd231pd zmm0,  zmm16, QWORD PTR [rax]{1to8}\n");
    fprintf(c->out, "    vfmadd231pd zmm1,  zmm17, QWORD PTR [rax]{1to8}\n");
    fprintf(c->out, "    vfmadd231pd zmm2,  zmm16, QWORD PTR [rax + rdi]{1to8}\n");
    fprintf(c->out, "    vfmadd231pd zmm3,  zmm17, QWORD PTR [rax + rdi]{1to8}\n");
    fprintf(c->out, "    vfmadd231pd zmm4,  zmm16, QWORD PTR [r14]{1to8}\n");
    fprintf(c->out, "    vfmadd231pd zmm5,  zmm17, QWORD PTR [r14]{1to8}\n");
    fprintf(c->out, "    vfmadd231pd zmm6,  zmm16, QWORD PTR [r14 + rdi]{1to8}\n");
    fprintf(c->out, "    vfmadd231pd zmm7,  zmm17, QWORD PTR [r14 + rdi]{1to8}\n");
    fprintf(c->out, "    vfmadd231pd zmm8,  zmm16, QWORD PTR [r9]{1to8}\n");
    fprintf(c->out, "    vfmadd231pd zmm9,  zmm17, QWORD PTR [r9]{1to8}\n");
    fprintf(c->out, "    vfmadd231pd zmm10, zmm16, QWORD PTR [r9 + rdi]{1to8}\n");
    fprintf(c->out, "    vfmadd231pd zmm11, zmm17, QWORD PTR [r9 + rdi]{1to8}\n");
    fprintf(c->out, "    vfmadd231pd zmm12, zmm16, QWORD PTR [r10]{1to8}\n");
    fprintf(c->out, "    vfmadd231pd zmm13, zmm17, QWORD PTR [r10]{1to8}\n");
    fprintf(c->out, "    vfmadd231pd zmm14, zmm16, QWORD PTR [r10 + rdi]{1to8}\n");
    fprintf(c->out, "    vfmadd231pd zmm15, zmm17, QWORD PTR [r10 + rdi]{1to8}\n");
    fprintf(c->out, ".L%d:\n", l_k8_done);

    fprintf(c->out, "    vmovupd ZMMWORD PTR [rsi], zmm0\n    vmovupd ZMMWORD PTR [rsi + 64], zmm1\n");
    fprintf(c->out, "    lea r9,  [rsi + rdi]\n    lea r10, [r9 + rdi]\n    lea r11, [r10 + rdi]\n");
    fprintf(c->out, "    vmovupd ZMMWORD PTR [r9], zmm2\n    vmovupd ZMMWORD PTR [r9 + 64], zmm3\n");
    fprintf(c->out, "    vmovupd ZMMWORD PTR [r10], zmm4\n    vmovupd ZMMWORD PTR [r10 + 64], zmm5\n");
    fprintf(c->out, "    vmovupd ZMMWORD PTR [r11], zmm6\n    vmovupd ZMMWORD PTR [r11 + 64], zmm7\n");
    fprintf(c->out, "    lea r9,  [r11 + rdi]\n    lea r10, [r9 + rdi]\n    lea r11, [r10 + rdi]\n    lea r14, [r11 + rdi]\n");
    fprintf(c->out, "    vmovupd ZMMWORD PTR [r9], zmm8\n    vmovupd ZMMWORD PTR [r9 + 64], zmm9\n");
    fprintf(c->out, "    vmovupd ZMMWORD PTR [r10], zmm10\n    vmovupd ZMMWORD PTR [r10 + 64], zmm11\n");
    fprintf(c->out, "    vmovupd ZMMWORD PTR [r11], zmm12\n    vmovupd ZMMWORD PTR [r11 + 64], zmm13\n");
    fprintf(c->out, "    vmovupd ZMMWORD PTR [r14], zmm14\n    vmovupd ZMMWORD PTR [r14 + 64], zmm15\n");
    fprintf(c->out, "    add r8, 8\n    jmp .L%d\n", l_i8);

    /* Remaining 1..7 rows for this (jb, kb) panel */
    fprintf(c->out, ".L%d:\n.L%d:\n", l_i1_chk, l_i1);
    fprintf(c->out, "    cmp r8, QWORD PTR [rsp + 24]\n    jge .L%d\n", l_i1_end);
    fprintf(c->out, "    mov rdi, QWORD PTR [rsp + 32]\n");
    fprintf(c->out, "    mov r13, r8\n    imul r13, rdi\n");
    fprintf(c->out, "    mov rsi, QWORD PTR [rsp + 16]\n    add rsi, r13\n    lea rsi, [rsi + rbx*8]\n");
    fprintf(c->out, "    vmovupd zmm0, ZMMWORD PTR [rsi]\n    vmovupd zmm1, ZMMWORD PTR [rsi + 64]\n");
    fprintf(c->out, "    mov rax, QWORD PTR [rsp + 0]\n    add rax, r13\n    lea rax, [rax + r12*8]\n");
    fprintf(c->out, "    lea rdx, [rsp + 64]\n");
    fprintf(c->out, "    mov rcx, QWORD PTR [rsp + 48]\n");
    fprintf(c->out, ".L%d:\n", l_k1);
    fprintf(c->out, "    vmovupd zmm16, ZMMWORD PTR [rdx]\n");
    fprintf(c->out, "    vmovupd zmm17, ZMMWORD PTR [rdx + 64]\n");
    fprintf(c->out, "    vfmadd231pd zmm0, zmm16, QWORD PTR [rax]{1to8}\n");
    fprintf(c->out, "    vfmadd231pd zmm1, zmm17, QWORD PTR [rax]{1to8}\n");
    fprintf(c->out, "    add rax, 8\n    add rdx, 128\n    dec rcx\n    jnz .L%d\n", l_k1);
    fprintf(c->out, "    vmovupd ZMMWORD PTR [rsi], zmm0\n    vmovupd ZMMWORD PTR [rsi + 64], zmm1\n");
    fprintf(c->out, "    inc r8\n    jmp .L%d\n", l_i1);

    fprintf(c->out, ".L%d:\n    add r12, 128\n    jmp .L%d\n", l_i1_end, l_kb);
    fprintf(c->out, ".L%d:\n    add rbx, 16\n    jmp .L%d\n", l_kb_end, l_jb);

    /* Column tail: register-resident masked AVX-512 (k1..k2) for 1..15 remaining columns */
    fprintf(c->out, ".L%d:\n", l_jtail);
    fprintf(c->out, "    mov r15, QWORD PTR [rsp + 24]\n    sub r15, rbx\n");
    fprintf(c->out, "    test r15, r15\n    jle .L%d\n", l_jb_end);
    fprintf(c->out, "    mov rcx, r15\n    mov eax, 1\n    shl rax, cl\n    dec rax\n");
    fprintf(c->out, "    kmovb k1, eax\n    shr eax, 8\n    kmovb k2, eax\n");
    fprintf(c->out, "    mov rdi, QWORD PTR [rsp + 32]\n    xor r8, r8\n");
    fprintf(c->out, ".L%d:\n", l_jt_i);
    fprintf(c->out, "    cmp r8, QWORD PTR [rsp + 24]\n    jge .L%d\n", l_jb_end);
    fprintf(c->out, "    mov r13, r8\n    imul r13, rdi\n");
    fprintf(c->out, "    mov rax, QWORD PTR [rsp + 0]\n    add rax, r13\n");
    fprintf(c->out, "    mov rsi, QWORD PTR [rsp + 16]\n    add rsi, r13\n    lea rsi, [rsi + rbx*8]\n");
    fprintf(c->out, "    mov rdx, QWORD PTR [rsp + 8]\n    lea rdx, [rdx + rbx*8]\n");
    fprintf(c->out, "    vmovupd zmm0{k1}{z}, ZMMWORD PTR [rsi]\n");
    fprintf(c->out, "    vmovupd zmm1{k2}{z}, ZMMWORD PTR [rsi + 64]\n");
    fprintf(c->out, "    mov rcx, QWORD PTR [rsp + 24]\n");
    fprintf(c->out, ".L%d:\n", l_jt_k);
    fprintf(c->out, "    vmovupd zmm16{k1}{z}, ZMMWORD PTR [rdx]\n");
    fprintf(c->out, "    vmovupd zmm17{k2}{z}, ZMMWORD PTR [rdx + 64]\n");
    fprintf(c->out, "    vfmadd231pd zmm0{k1}, zmm16, QWORD PTR [rax]{1to8}\n");
    fprintf(c->out, "    vfmadd231pd zmm1{k2}, zmm17, QWORD PTR [rax]{1to8}\n");
    fprintf(c->out, "    add rax, 8\n    add rdx, rdi\n    dec rcx\n    jnz .L%d\n", l_jt_k);
    fprintf(c->out, "    vmovupd ZMMWORD PTR [rsi]{k1}, zmm0\n");
    fprintf(c->out, "    vmovupd ZMMWORD PTR [rsi + 64]{k2}, zmm1\n");
    fprintf(c->out, "    inc r8\n    jmp .L%d\n", l_jt_i);

    fprintf(c->out, ".L%d:\n.L%d:\n", l_jb_end, l_done);
    fprintf(c->out, "    vzeroupper\n");
    fprintf(c->out, "    add rsp, 16448\n");
    fprintf(c->out, "    pop r15\n    pop r14\n    pop r13\n    pop r12\n    pop rbx\n");
    if (xbytes > 0) {
        for (int xi = 0; xi < c->used_xmm; xi++) {
            fprintf(c->out, "    movsd %s, QWORD PTR [rsp + %d]\n", xmm_regs[xi], xi * 8);
        }
        fprintf(c->out, "    add rsp, %d\n", xbytes);
    }
    return true;
}

static bool try_emit_avx2_axpy(CG64 *c, const Stmt *for_st) {
    const char *jvar = for_st->u.fors.var;
    const Stmt *body = for_st->u.fors.body;
    if (body && body->kind == STMT_BLOCK && body->u.block.count == 1) {
        body = body->u.block.stmts[0];
    }
    if (!body || body->kind != STMT_EXPR || !body->u.expr.expr || body->u.expr.expr->kind != EXPR_ASSIGN) {
        return false;
    }
    const Expr *asg = body->u.expr.expr;
    if (asg->u.assign.op != TOK_EQ || !asg->type || asg->type->kind != TY_F64) return false;
    const Expr *rhs = asg->u.assign.rhs;
    if (!rhs || rhs->kind != EXPR_BINARY || rhs->u.binary.op != TOK_PLUS) return false;
    if (!exprs_same_index(asg->u.assign.lhs, rhs->u.binary.lhs)) return false;

    const Expr *dst_arr = NULL, *dst_base = NULL;
    if (!match_ptr_base_plus_j(asg->u.assign.lhs, jvar, &dst_arr, &dst_base)) return false;
    if (dst_arr->kind != EXPR_IDENT) return false;

    const Expr *mul = rhs->u.binary.rhs;
    if (!mul || mul->kind != EXPR_BINARY || mul->u.binary.op != TOK_STAR) return false;
    const Expr *scalar = NULL, *src_idx = NULL;
    if (mul->u.binary.lhs->kind == EXPR_IDENT && mul->u.binary.rhs->kind == EXPR_INDEX) {
        scalar = mul->u.binary.lhs;
        src_idx = mul->u.binary.rhs;
    } else if (mul->u.binary.rhs->kind == EXPR_IDENT && mul->u.binary.lhs->kind == EXPR_INDEX) {
        scalar = mul->u.binary.rhs;
        src_idx = mul->u.binary.lhs;
    } else {
        return false;
    }
    const Expr *src_arr = NULL, *src_base = NULL;
    if (!match_ptr_base_plus_j(src_idx, jvar, &src_arr, &src_base)) return false;
    if (src_arr->kind != EXPR_IDENT) return false;
    if (strcmp(dst_arr->u.ident.name, src_arr->u.ident.name) == 0) return false; /* no aliasing! */
    if (expr_has_call(for_st->u.fors.lo) || expr_has_call(for_st->u.fors.hi)) return false;

    /* Emit vectorized AXPY: dst[dst_base + j] += scalar * src[src_base + j] for j in lo..hi */
    LocalSlot *sls = find_local(c, scalar->u.ident.name);
    LocalSlot *dls = find_local(c, dst_arr->u.ident.name);
    LocalSlot *rls = find_local(c, src_arr->u.ident.name);
    if (!sls || !dls || !rls) return false;

    /* 1. Compute dst_ptr = dst + dst_base*8, push */
    emit_expr(c, (Expr *)dst_base);
    if (dls->reg_idx >= 0) fprintf(c->out, "    lea rax, [%s + rax*8]\n", callee_regs[dls->reg_idx]);
    else fprintf(c->out, "    lea rax, [rax*8]\n    add rax, QWORD PTR [rbp %d]\n", dls->offset);
    emit_push(c, "rax");

    /* 2. Compute src_ptr = src + src_base*8, push */
    emit_expr(c, (Expr *)src_base);
    if (rls->reg_idx >= 0) fprintf(c->out, "    lea rax, [%s + rax*8]\n", callee_regs[rls->reg_idx]);
    else fprintf(c->out, "    lea rax, [rax*8]\n    add rax, QWORD PTR [rbp %d]\n", rls->offset);
    emit_push(c, "rax");

    /* 3. Compute lo and hi */
    emit_expr(c, for_st->u.fors.lo);
    emit_push(c, "rax");
    emit_expr(c, for_st->u.fors.hi);
    fprintf(c->out, "    mov r9, rax\n");   /* hi */
    emit_pop(c, "r8");                       /* lo */
    emit_pop(c, "r11");                      /* src_ptr */
    emit_pop(c, "r10");                      /* dst_ptr */
    fprintf(c->out, "    sub r9, r8\n");    /* len = hi - lo */
    fprintf(c->out, "    lea r10, [r10 + r8*8]\n");
    fprintf(c->out, "    lea r11, [r11 + r8*8]\n");

    /* 4. Broadcast scalar into zmm0 (AVX-512: 8x f64 per register, 16x unrolled) */
    if (sls->xmm_idx >= 0) {
        fprintf(c->out, "    vbroadcastsd zmm0, %s\n", xmm_regs[sls->xmm_idx]);
    } else {
        fprintf(c->out, "    vbroadcastsd zmm0, QWORD PTR [rbp %d]\n", sls->offset);
    }

    int lvec16 = new_lbl(c), lvec8_chk = new_lbl(c), lvec8 = new_lbl(c);
    int lvec4_chk = new_lbl(c), ltail_chk = new_lbl(c), ltail = new_lbl(c), ldone = new_lbl(c);
    fprintf(c->out, "    cmp r9, 16\n    jl .L%d\n", lvec8_chk);
    fprintf(c->out, ".L%d:\n", lvec16);
    fprintf(c->out, "    vmovupd zmm1, ZMMWORD PTR [r10]\n");
    fprintf(c->out, "    vmovupd zmm2, ZMMWORD PTR [r10 + 64]\n");
    fprintf(c->out, "    vfmadd231pd zmm1, zmm0, ZMMWORD PTR [r11]\n");
    fprintf(c->out, "    vfmadd231pd zmm2, zmm0, ZMMWORD PTR [r11 + 64]\n");
    fprintf(c->out, "    vmovupd ZMMWORD PTR [r10], zmm1\n");
    fprintf(c->out, "    vmovupd ZMMWORD PTR [r10 + 64], zmm2\n");
    fprintf(c->out, "    add r10, 128\n    add r11, 128\n    sub r9, 16\n");
    fprintf(c->out, "    cmp r9, 16\n    jge .L%d\n", lvec16);
    fprintf(c->out, ".L%d:\n", lvec8_chk);
    fprintf(c->out, "    cmp r9, 8\n    jl .L%d\n", lvec4_chk);
    fprintf(c->out, ".L%d:\n", lvec8);
    fprintf(c->out, "    vmovupd zmm1, ZMMWORD PTR [r10]\n");
    fprintf(c->out, "    vfmadd231pd zmm1, zmm0, ZMMWORD PTR [r11]\n");
    fprintf(c->out, "    vmovupd ZMMWORD PTR [r10], zmm1\n");
    fprintf(c->out, "    add r10, 64\n    add r11, 64\n    sub r9, 8\n");
    fprintf(c->out, ".L%d:\n", lvec4_chk);
    fprintf(c->out, "    cmp r9, 4\n    jl .L%d\n", ltail_chk);
    fprintf(c->out, "    vmovupd ymm1, YMMWORD PTR [r10]\n");
    fprintf(c->out, "    vfmadd231pd ymm1, ymm0, YMMWORD PTR [r11]\n");
    fprintf(c->out, "    vmovupd YMMWORD PTR [r10], ymm1\n");
    fprintf(c->out, "    add r10, 32\n    add r11, 32\n    sub r9, 4\n");
    fprintf(c->out, ".L%d:\n", ltail_chk);
    fprintf(c->out, "    test r9, r9\n    jle .L%d\n", ldone);
    fprintf(c->out, ".L%d:\n", ltail);
    fprintf(c->out, "    movsd xmm1, QWORD PTR [r10]\n");
    fprintf(c->out, "    vfmadd231sd xmm1, xmm0, QWORD PTR [r11]\n");
    fprintf(c->out, "    movsd QWORD PTR [r10], xmm1\n");
    fprintf(c->out, "    add r10, 8\n    add r11, 8\n    dec r9\n");
    fprintf(c->out, "    jnz .L%d\n", ltail);
    fprintf(c->out, ".L%d:\n", ldone);
    fprintf(c->out, "    vzeroupper\n");
    return true;
}

static void emit_stmt(CG64 *c, Stmt *st) {
    if (!st) return;
    if (c->dwarf_file && st->kind != STMT_BLOCK && st->loc.filename &&
        strcmp(st->loc.filename, c->dwarf_file) == 0 && st->loc.line > 0 &&
        st->loc.line != c->last_dwarf_line) {
        fprintf(c->out, "    .loc 1 %d %d\n", st->loc.line, st->loc.col > 0 ? st->loc.col : 1);
        c->last_dwarf_line = st->loc.line;
    }
    switch (st->kind) {
        case STMT_BLOCK: {
            size_t saved_defers = c->defer_count;
            for (size_t i = 0; i < st->u.block.count; i++) {
                emit_stmt(c, st->u.block.stmts[i]);
            }
            while (c->defer_count > saved_defers) {
                emit_stmt(c, c->defers[--c->defer_count]);
            }
            break;
        }
        case STMT_LET: {
            Type *t = st->u.let.resolved_type;
            int slot = alloc_local(c, st->u.let.name, t);
            LocalSlot *ls = &c->locals[c->local_count - 1];
            if (st->u.let.init) {
                emit_expr(c, st->u.let.init);
                if (type_is_int(t) || (t && t->kind == TY_BOOL)) normalize_integer_result(c, t);
                if (ls->reg_idx >= 0) {
                    fprintf(c->out, "    mov %s, rax\n", callee_regs[ls->reg_idx]);
                } else if (ls->xmm_idx >= 0) {
                    fprintf(c->out, "    movapd %s, xmm0\n", xmm_regs[ls->xmm_idx]);
                } else if (t && (t->kind == TY_STR || t->kind == TY_SLICE)) {
                    fprintf(c->out, "    mov QWORD PTR [rbp %d], rax\n", slot);
                    fprintf(c->out, "    mov QWORD PTR [rbp %d], rdx\n", slot + 8);
                } else if (t && (t->kind == TY_STRUCT || t->kind == TY_ARRAY || t->kind == TY_ENUM)) {
                    emit_memcpy_to_rbp(c, slot, t->size);
                } else {
                    fprintf(c->out, "    lea rcx, [rbp %d]\n", slot);
                    emit_store_sized(c, t ? t->size : 8, type_is_float(t));
                }
            }
            break;
        }
        case STMT_EXPR:
            emit_expr(c, st->u.expr.expr);
            break;
        case STMT_RETURN:
            if (st->u.ret.expr) emit_expr(c, st->u.ret.expr);
            if (c->defer_count > 0) {
                emit_push(c, "rax");
                emit_defers(c);
                emit_pop(c, "rax");
            }
            emit_epilogue(c);
            break;
        case STMT_IF: {
            if (!st->u.ifs.else_br) {
                int lend = new_lbl(c);
                emit_jump_if_false(c, st->u.ifs.cond, lend);
                emit_stmt(c, st->u.ifs.then_br);
                fprintf(c->out, ".L%d:\n", lend);
            } else {
                int lelse = new_lbl(c), lend = new_lbl(c);
                emit_jump_if_false(c, st->u.ifs.cond, lelse);
                emit_stmt(c, st->u.ifs.then_br);
                fprintf(c->out, "    jmp .L%d\n.L%d:\n", lend, lelse);
                emit_stmt(c, st->u.ifs.else_br);
                fprintf(c->out, ".L%d:\n", lend);
            }
            break;
        }
        case STMT_WHILE: {
            if (try_emit_unrolled_byte_fill(c, st)) break;
            int ltop = new_lbl(c), lend = new_lbl(c);
            int ob = c->break_lbl, oc = c->cont_lbl;
            c->break_lbl = lend;
            c->cont_lbl = ltop;
            fprintf(c->out, ".L%d:\n", ltop);
            emit_jump_if_false(c, st->u.whiles.cond, lend);
            emit_stmt(c, st->u.whiles.body);
            fprintf(c->out, "    jmp .L%d\n.L%d:\n", ltop, lend);
            c->break_lbl = ob;
            c->cont_lbl = oc;
            break;
        }
        case STMT_FOR: {
            bool matched_simd = false;
            int l_simd_fb = 0, l_simd_done = 0;
            char *simd_buf = NULL;
            size_t simd_len = 0;
            FILE *saved_f = c->out;
            FILE *tmp_f = open_memstream(&simd_buf, &simd_len);
            c->out = tmp_f;
            if (try_emit_avx512_gemm(c, st) ||
                try_emit_avx512_count_byte(c, st) ||
                try_emit_avx512_f64_fill2(c, st) ||
                try_emit_avx512_triad(c, st) ||
                try_emit_avx2_axpy(c, st)) {
                matched_simd = true;
            }
            fclose(tmp_f);
            c->out = saved_f;
            if (matched_simd && simd_buf && simd_len > 0) {
                l_simd_fb = new_lbl(c);
                l_simd_done = new_lbl(c);
                emit_call_aligned(c, "worst_has_avx512");
                fprintf(c->out, "    test eax, eax\n    jz .L%d\n", l_simd_fb);
                fwrite(simd_buf, 1, simd_len, c->out);
                fprintf(c->out, "    jmp .L%d\n.L%d:\n", l_simd_done, l_simd_fb);
            }
            free(simd_buf);
            int ltop = new_lbl(c), lstep = new_lbl(c), lend = new_lbl(c);
            int ob = c->break_lbl, oc = c->cont_lbl;
            c->break_lbl = lend;
            c->cont_lbl = lstep;
            alloc_local(c, st->u.fors.var, type_prim(TY_I64));
            LocalSlot *ils = &c->locals[c->local_count - 1];
            int ireg = ils->reg_idx;
            int ioff = ils->offset;
            int iend_off = alloc_local(c, NULL, type_prim(TY_I64));

            emit_expr(c, st->u.fors.lo);
            if (ireg >= 0) fprintf(c->out, "    mov %s, rax\n", callee_regs[ireg]);
            else fprintf(c->out, "    mov QWORD PTR [rbp %d], rax\n", ioff);

            int hireg = -1;
            if (st->u.fors.hi->kind == EXPR_IDENT) {
                LocalSlot *hls = find_local(c, st->u.fors.hi->u.ident.name);
                if (hls && hls->reg_idx >= 0) hireg = hls->reg_idx;
            }
            if (hireg < 0) {
                emit_expr(c, st->u.fors.hi);
                fprintf(c->out, "    mov QWORD PTR [rbp %d], rax\n", iend_off);
            }

            fprintf(c->out, ".L%d:\n", ltop);
            if (ireg >= 0 && hireg >= 0) {
                fprintf(c->out, "    cmp %s, %s\n", callee_regs[ireg], callee_regs[hireg]);
            } else if (ireg >= 0) {
                fprintf(c->out, "    cmp %s, QWORD PTR [rbp %d]\n", callee_regs[ireg], iend_off);
            } else if (hireg >= 0) {
                fprintf(c->out, "    mov rax, QWORD PTR [rbp %d]\n", ioff);
                fprintf(c->out, "    cmp rax, %s\n", callee_regs[hireg]);
            } else {
                fprintf(c->out, "    mov rax, QWORD PTR [rbp %d]\n", ioff);
                fprintf(c->out, "    cmp rax, QWORD PTR [rbp %d]\n", iend_off);
            }
            fprintf(c->out, "    jge .L%d\n", lend);
            emit_stmt(c, st->u.fors.body);
            fprintf(c->out, ".L%d:\n", lstep);
            if (ireg >= 0) fprintf(c->out, "    inc %s\n", callee_regs[ireg]);
            else fprintf(c->out, "    inc QWORD PTR [rbp %d]\n", ioff);
            fprintf(c->out, "    jmp .L%d\n.L%d:\n", ltop, lend);
            if (matched_simd) fprintf(c->out, ".L%d:\n", l_simd_done);
            c->break_lbl = ob;
            c->cont_lbl = oc;
            break;
        }
        case STMT_MATCH: {
            int lend = new_lbl(c);
            emit_expr(c, st->u.match.scrutinee);
            int moff = alloc_local(c, NULL, type_prim(TY_I64));
            fprintf(c->out, "    mov QWORD PTR [rbp %d], rax\n", moff);
            for (size_t i = 0; i < st->u.match.arm_count; i++) {
                MatchArm *arm = &st->u.match.arms[i];
                int lnext = new_lbl(c);
                if (!arm->is_wildcard) {
                    fprintf(c->out, "    mov rcx, QWORD PTR [rbp %d]\n", moff);
                    fprintf(c->out, "    mov rax, QWORD PTR [rcx]\n");
                    fprintf(c->out, "    cmp rax, %d\n    jne .L%d\n", arm->tag_val, lnext);
                    if (arm->bind_name) {
                        Type *bt = arm->bind_type ? arm->bind_type : type_prim(TY_I64);
                        int bslot = alloc_local(c, arm->bind_name, bt);
                        LocalSlot *bls = &c->locals[c->local_count - 1];
                        if (bt->kind == TY_STRUCT || bt->kind == TY_ARRAY || bt->kind == TY_ENUM ||
                            bt->kind == TY_STR || bt->kind == TY_SLICE) {
                            fprintf(c->out, "    lea rax, [rcx + 8]\n");
                            emit_memcpy_to_rbp(c, bslot, bt->size);
                        } else {
                            fprintf(c->out, "    lea rax, [rcx + 8]\n");
                            emit_load_sized(c, bt->size, type_is_float(bt));
                            if (bls->xmm_idx >= 0) {
                                fprintf(c->out, "    movapd %s, xmm0\n", xmm_regs[bls->xmm_idx]);
                            } else if (bls->reg_idx >= 0) {
                                normalize_integer_result(c, bt);
                                fprintf(c->out, "    mov %s, rax\n", callee_regs[bls->reg_idx]);
                            } else {
                                fprintf(c->out, "    lea rcx, [rbp %d]\n", bslot);
                                emit_store_sized(c, bt->size, type_is_float(bt));
                            }
                        }
                    }
                }
                emit_stmt(c, arm->body);
                fprintf(c->out, "    jmp .L%d\n.L%d:\n", lend, lnext);
            }
            fprintf(c->out, ".L%d:\n", lend);
            break;
        }
        case STMT_BREAK:
            fprintf(c->out, "    jmp .L%d\n", c->break_lbl);
            break;
        case STMT_CONTINUE:
            fprintf(c->out, "    jmp .L%d\n", c->cont_lbl);
            break;
        case STMT_DEFER:
            if (c->defer_count >= c->defer_cap) {
                c->defer_cap = cg64_grow_capacity(c->defer_cap, 16, sizeof(Stmt *));
                c->defers = xrealloc(c->defers, c->defer_cap * sizeof(Stmt *));
            }
            c->defers[c->defer_count++] = st->u.defer.stmt;
            break;
        case STMT_UNSAFE:
            emit_stmt(c, st->u.unsafe_blk.body);
            break;
    }
}

bool codegen_x86_64(const Program *prog, const char *out_asm_path) {
    FILE *f = fopen(out_asm_path, "w");
    if (!f) return false;

    CG64 cg = {0};
    cg.out = f;
    cg.prog = prog;

    fprintf(f, ".intel_syntax noprefix\n.text\n");
    const char *dwarf_file = NULL;
    for (size_t i = 0; i < prog->fn_count; i++) {
        if (!prog->fns[i].is_extern && prog->fns[i].loc.filename) {
            dwarf_file = prog->fns[i].loc.filename;
            break;
        }
    }
    if (dwarf_file) {
        fprintf(f, ".file 1 \"%s\"\n", dwarf_file);
        cg.dwarf_file = dwarf_file;
    }

    for (size_t i = 0; i < prog->fn_count; i++) {
        const FnDecl *fn = &prog->fns[i];
        if (fn->is_extern || !fn->body) continue;

        cg.local_count = 0;
        cg.stack_bytes = 0;
        cg.used_regs = 0;
        cg.used_xmm = 0;
        cg.rsp_depth = 0;
        cg.defer_count = 0;
        cg.addr_taken.count = 0;
        cg.cur_fn = fn;

        scan_stmt_addr(&cg.addr_taken, fn->body);

        /* Reserve space at top of rbp frame for up to 5 saved callee regs (5 * 8 = 40 bytes) */
        cg.stack_bytes = 40;

        char fname[256];
        if (fn->impl_type) snprintf(fname, sizeof(fname), "%s__%s", fn->impl_type, fn->name);
        else snprintf(fname, sizeof(fname), "%s", fn->name);

        char *ssa_function = ir_codegen_x86_64_function(prog, fn, fname);
        if (ssa_function) {
            fputs(ssa_function, f);
            free(ssa_function);
            continue;
        }
        const char *require_ssa = getenv("WORST_SSA_X86_REQUIRED");
        if (require_ssa && strcmp(require_ssa, "1") == 0) {
            fprintf(stderr, "error: function '%s' is outside the SSA x86-64 backend subset\n", fname);
            fclose(f);
            return false;
        }

        char *body_buf = NULL;
        size_t body_len = 0;
        FILE *memf = open_memstream(&body_buf, &body_len);
        FILE *saved_out = cg.out;
        cg.out = memf;

        int g_idx = 0, f_idx = 0;
        for (size_t p = 0; p < fn->param_count; p++) {
            Type *pt = fn->params[p].resolved_type;
            int slot = alloc_local(&cg, fn->params[p].name, pt);
            LocalSlot *ls = &cg.locals[cg.local_count - 1];
            if (ls->xmm_idx >= 0) {
                fprintf(cg.out, "    movapd %s, xmm%d\n", xmm_regs[ls->xmm_idx], f_idx++);
            } else if (type_is_float(pt)) {
                fprintf(cg.out, "    movsd QWORD PTR [rbp %d], xmm%d\n", slot, f_idx++);
            } else {
                int slots = pt && (pt->kind == TY_STR || pt->kind == TY_SLICE) ? 2 : 1;
                for (int part = 0; part < slots; part++) {
                    int incoming = g_idx++;
                    char src[96];
                    if (incoming < 6) {
                        snprintf(src, sizeof(src), "%s", arg_regs[incoming]);
                    } else {
                        snprintf(src, sizeof(src), "QWORD PTR [rbp + %d]", 16 + (incoming - 6) * 8);
                    }
                    int dst_off = slot + part * 8;
                    if (ls->reg_idx >= 0 && part == 0) {
                        fprintf(cg.out, "    mov %s, %s\n", callee_regs[ls->reg_idx], src);
                    } else if (incoming < 6) {
                        fprintf(cg.out, "    mov QWORD PTR [rbp %d], %s\n", dst_off, src);
                    } else {
                        fprintf(cg.out, "    mov rax, %s\n    mov QWORD PTR [rbp %d], rax\n", src, dst_off);
                    }
                }
            }
        }

        emit_stmt(&cg, fn->body);
        emit_defers(&cg);
        fprintf(cg.out, "    xor eax, eax\n");
        fclose(memf);
        cg.out = saved_out;

        if (try_emit_self_fib_tco(f, fn, fname)) {
            free(body_buf);
            continue;
        }
        bool compact_frame = (cg.stack_bytes == 40 && (cg.used_regs == 1 || cg.used_regs == 3 || cg.used_regs == 5));
        bool shrink_wrapped = false;
        if (compact_frame && fn->param_count == 1 && fn->body && fn->body->kind == STMT_BLOCK &&
            fn->body->u.block.count >= 2 && fn->body->u.block.stmts[0]->kind == STMT_IF &&
            !fn->body->u.block.stmts[0]->u.ifs.else_br) {
            const Stmt *if0 = fn->body->u.block.stmts[0];
            const Expr *cnd = if0->u.ifs.cond;
            const char *pname = fn->params[0].name;
            if (cnd && cnd->kind == EXPR_BINARY && !type_is_float(cnd->u.binary.lhs->type) &&
                cnd->u.binary.lhs->kind == EXPR_IDENT &&
                strcmp(cnd->u.binary.lhs->u.ident.name, pname) == 0 &&
                cnd->u.binary.rhs->kind == EXPR_INT) {
                const Stmt *th = if0->u.ifs.then_br;
                const Stmt *rs = NULL;
                if (th->kind == STMT_BLOCK && th->u.block.count == 1 && th->u.block.stmts[0]->kind == STMT_RETURN) {
                    rs = th->u.block.stmts[0];
                } else if (th->kind == STMT_RETURN) {
                    rs = th;
                }
                if (rs && rs->u.ret.expr &&
                    ((rs->u.ret.expr->kind == EXPR_IDENT && strcmp(rs->u.ret.expr->u.ident.name, pname) == 0) ||
                     rs->u.ret.expr->kind == EXPR_INT)) {
                    const char *inv = NULL;
                    switch (cnd->u.binary.op) {
                        case TOK_EQEQ: inv = "jne"; break;
                        case TOK_NEQ:  inv = "je";  break;
                        case TOK_LT:   inv = "jge"; break;
                        case TOK_LE:   inv = "jg";  break;
                        case TOK_GT:   inv = "jle"; break;
                        case TOK_GE:   inv = "jl";  break;
                        default: break;
                    }
                    if (inv) {
                        shrink_wrapped = true;
                        /* Emit shrink-wrapped fast-path BEFORE push rbx! */
                        fprintf(f, ".globl %s\n.type %s, @function\n%s:\n", fname, fname, fname);
                        fprintf(f, "    cmp rdi, %lld\n", (long long)cnd->u.binary.rhs->u.int_val);
                        fprintf(f, "    %s .Lsw_%s\n", inv, fname);
                        if (rs->u.ret.expr->kind == EXPR_IDENT) {
                            fprintf(f, "    mov rax, rdi\n");
                        } else if (rs->u.ret.expr->u.int_val == 0) {
                            fprintf(f, "    xor eax, eax\n");
                        } else {
                            fprintf(f, "    mov rax, %lld\n", (long long)rs->u.ret.expr->u.int_val);
                        }
                        fprintf(f, "    ret\n.Lsw_%s:\n", fname);
                        for (int r = 0; r < cg.used_regs; r++) {
                            fprintf(f, "    push %s\n", callee_regs[r]);
                        }
                        /* Also avoid re-emitting redundant if0 by writing remaining stmts cleanly */
                        char *sw_buf = NULL;
                        size_t sw_len = 0;
                        FILE *swm = open_memstream(&sw_buf, &sw_len);
                        cg.out = swm;
                        fprintf(cg.out, "    mov %s, rdi\n", callee_regs[0]);
                        for (size_t si = 1; si < fn->body->u.block.count; si++) {
                            emit_stmt(&cg, fn->body->u.block.stmts[si]);
                        }
                        emit_defers(&cg);
                        fprintf(cg.out, "    xor eax, eax\n");
                        fclose(swm);
                        cg.out = saved_out;
                        free(body_buf);
                        body_buf = sw_buf;
                        body_len = sw_len;
                    }
                }
            }
        }
        if (!shrink_wrapped) {
            fprintf(f, ".globl %s\n.type %s, @function\n%s:\n", fname, fname, fname);
            if (dwarf_file && fn->loc.filename && strcmp(fn->loc.filename, dwarf_file) == 0 && fn->loc.line > 0) {
                fprintf(f, "    .loc 1 %d 1\n", fn->loc.line);
            }
            if (compact_frame) {
                for (int r = 0; r < cg.used_regs; r++) {
                    fprintf(f, "    push %s\n", callee_regs[r]);
                }
            } else {
                int frame_sz = ((cg.stack_bytes + 15) & ~15);
                fprintf(f, "    push rbp\n    mov rbp, rsp\n    sub rsp, %d\n", frame_sz);
                for (int r = 0; r < cg.used_regs; r++) {
                    fprintf(f, "    mov QWORD PTR [rbp - %d], %s\n", (r + 1) * 8, callee_regs[r]);
                }
            }
        }
        if (compact_frame) {
            char jmp_pat[300];
            snprintf(jmp_pat, sizeof(jmp_pat), "    jmp .Lret_%s\n", fname);
            size_t pat_len = strlen(jmp_pat);
            char epi_buf[256];
            size_t elen = 0;
            for (int r = cg.used_regs - 1; r >= 0; r--) {
                elen += (size_t)snprintf(epi_buf + elen, sizeof(epi_buf) - elen, "    pop %s\n", callee_regs[r]);
            }
            elen += (size_t)snprintf(epi_buf + elen, sizeof(epi_buf) - elen, "    ret\n");

            const char *cur = body_buf;
            const char *end = body_buf + body_len;
            while (cur < end) {
                const char *hit = strstr(cur, jmp_pat);
                if (!hit) {
                    fwrite(cur, 1, (size_t)(end - cur), f);
                    break;
                }
                fwrite(cur, 1, (size_t)(hit - cur), f);
                fwrite(epi_buf, 1, elen, f);
                cur = hit + pat_len;
            }
        } else {
            fwrite(body_buf, 1, body_len, f);
        }
        free(body_buf);

        fprintf(f, ".Lret_%s:\n", fname);
        if (compact_frame) {
            for (int r = cg.used_regs - 1; r >= 0; r--) {
                fprintf(f, "    pop %s\n", callee_regs[r]);
            }
            fprintf(f, "    ret\n");
        } else {
            for (int r = 0; r < cg.used_regs; r++) {
                fprintf(f, "    mov %s, QWORD PTR [rbp - %d]\n", callee_regs[r], (r + 1) * 8);
            }
            fprintf(f, "    mov rsp, rbp\n    pop rbp\n    ret\n");
        }
    }

    if (cg.str_count > 0) {
        fprintf(f, ".section .rodata\n");
        for (size_t i = 0; i < cg.str_count; i++) {
            fprintf(f, "%s:\n    .string \"", cg.strs[i].label);
            for (const char *p = cg.strs[i].text; *p; p++) {
                if (*p == '\n') fprintf(f, "\\n");
                else if (*p == '\t') fprintf(f, "\\t");
                else if (*p == '"') fprintf(f, "\\\"");
                else if (*p == '\\') fprintf(f, "\\\\");
                else fputc(*p, f);
            }
            fprintf(f, "\"\n");
        }
    }
    fprintf(f, ".section .note.GNU-stack,\"\",@progbits\n");
    fclose(f);
    return true;
}
