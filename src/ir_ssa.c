#include "worst.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <limits.h>
#include <stdint.h>

typedef enum {
    IR_CONST,
    IR_PARAM,
    IR_COPY,
    IR_BINOP,
    IR_UNOP,
    IR_CALL,
    IR_LOAD_VAR,
    IR_STORE_VAR,
    IR_BR,
    IR_CBR,
    IR_RET,
    IR_PHI,
    IR_NOP
} IrOp;

typedef struct {
    IrOp op;
    int dst;       /* -1 if none */
    int a;         /* operand 1 vreg or target bb */
    int b;         /* operand 2 vreg or else bb */
    long long imm; /* constant value */
    TokenKind tok; /* operator for BINOP/UNOP */
    const char *sym;
    int arg_count;
    int *args;
    int ssa_ver;
} IrInst;

typedef struct {
    int id;
    IrInst *insts;
    size_t count;
    size_t cap;
    int *preds;
    int pred_count;
    int pred_cap;
    int idom;
    unsigned char *df;
} IrBlock;

typedef struct {
    const char *name;
    IrBlock *blocks;
    size_t block_count;
    size_t block_cap;
    int cur_bb;
    int next_vreg;
    int folded;
    int dce_removed;
    int phis_inserted;
    int regs_used;
    int spills;
    int licm_hoisted;
    int cse_elim;
    int inline_sites;
    int is_inline_leaf;
    int verified;
    int alloc_verified;
    int *vreg_color;
} IrFunc;

static int new_bb(IrFunc *fn) {
    if (fn->block_count == fn->block_cap) {
        fn->block_cap = fn->block_cap ? fn->block_cap * 2 : 8;
        fn->blocks = xrealloc(fn->blocks, fn->block_cap * sizeof(IrBlock));
    }
    int id = (int)fn->block_count;
    IrBlock *bb = &fn->blocks[fn->block_count++];
    bb->id = id;
    bb->insts = NULL;
    bb->count = 0;
    bb->cap = 0;
    bb->preds = NULL;
    bb->pred_count = 0;
    bb->pred_cap = 0;
    bb->idom = -1;
    bb->df = NULL;
    return id;
}

static IrInst *emit_ir(IrFunc *fn, IrOp op, int dst, int a, int b, long long imm, TokenKind tok, const char *sym) {
    IrBlock *bb = &fn->blocks[fn->cur_bb];
    if (bb->count == bb->cap) {
        bb->cap = bb->cap ? bb->cap * 2 : 16;
        bb->insts = xrealloc(bb->insts, bb->cap * sizeof(IrInst));
    }
    IrInst *in = &bb->insts[bb->count++];
    in->op = op;
    in->dst = dst;
    in->a = a;
    in->b = b;
    in->imm = imm;
    in->tok = tok;
    in->sym = sym;
    in->arg_count = 0;
    in->args = NULL;
    in->ssa_ver = 0;
    return in;
}

static int ir_current_block_terminated(const IrFunc *fn);

static int lower_expr(IrFunc *fn, const Expr *e) {
    if (!e) return -1;
    switch (e->kind) {
        case EXPR_INT: {
            int d = fn->next_vreg++;
            emit_ir(fn, IR_CONST, d, -1, -1, e->u.int_val, TOK_EOF, NULL);
            return d;
        }
        case EXPR_BOOL: {
            int d = fn->next_vreg++;
            emit_ir(fn, IR_CONST, d, -1, -1, e->u.bool_val ? 1 : 0, TOK_EOF, NULL);
            return d;
        }
        case EXPR_FLOAT: {
            union { double d; unsigned long long u; } bits;
            bits.d = e->u.float_val;
            int d = fn->next_vreg++;
            emit_ir(fn, IR_CONST, d, -1, -1, (long long)bits.u, TOK_EOF, "<f64>");
            return d;
        }
        case EXPR_IDENT: {
            int d = fn->next_vreg++;
            emit_ir(fn, IR_LOAD_VAR, d, -1, -1, 0, TOK_EOF, e->u.ident.name);
            return d;
        }
        case EXPR_UNARY: {
            int a = lower_expr(fn, e->u.unary.rhs);
            int d = fn->next_vreg++;
            emit_ir(fn, IR_UNOP, d, a, -1, 0, e->u.unary.op, NULL);
            return d;
        }
        case EXPR_BINARY: {
            if (e->u.binary.op == TOK_ANDAND || e->u.binary.op == TOK_OROR) {
                int lhs = lower_expr(fn, e->u.binary.lhs);
                int rhs_bb = new_bb(fn);
                int short_bb = new_bb(fn);
                int merge_bb = new_bb(fn);
                if (e->u.binary.op == TOK_ANDAND)
                    emit_ir(fn, IR_CBR, -1, lhs, rhs_bb, short_bb, TOK_EOF, NULL);
                else
                    emit_ir(fn, IR_CBR, -1, lhs, short_bb, rhs_bb, TOK_EOF, NULL);

                fn->cur_bb = short_bb;
                int short_value = fn->next_vreg++;
                emit_ir(fn, IR_CONST, short_value, -1, -1,
                        e->u.binary.op == TOK_OROR ? 1 : 0, TOK_EOF, NULL);
                emit_ir(fn, IR_BR, -1, merge_bb, -1, 0, TOK_EOF, NULL);

                fn->cur_bb = rhs_bb;
                int rhs_value = lower_expr(fn, e->u.binary.rhs);
                int rhs_pred = fn->cur_bb;
                if (!ir_current_block_terminated(fn))
                    emit_ir(fn, IR_BR, -1, merge_bb, -1, 0, TOK_EOF, NULL);

                fn->cur_bb = merge_bb;
                int d = fn->next_vreg++;
                IrInst *phi = emit_ir(fn, IR_PHI, d, -1, -1, 0, TOK_EOF, NULL);
                phi->arg_count = 2;
                phi->args = xmalloc(2 * sizeof(int));
                if (rhs_pred < short_bb) {
                    phi->args[0] = rhs_value;
                    phi->args[1] = short_value;
                } else {
                    phi->args[0] = short_value;
                    phi->args[1] = rhs_value;
                }
                return d;
            }
            int a = lower_expr(fn, e->u.binary.lhs);
            int b = lower_expr(fn, e->u.binary.rhs);
            int d = fn->next_vreg++;
            emit_ir(fn, IR_BINOP, d, a, b, 0, e->u.binary.op, NULL);
            return d;
        }
        case EXPR_ASSIGN: {
            const char *name = (e->u.assign.lhs && e->u.assign.lhs->kind == EXPR_IDENT)
                                   ? e->u.assign.lhs->u.ident.name
                                   : "<mem>";
            int old_value = -1;
            TokenKind op = e->u.assign.op;
            if (op != TOK_EQ && strcmp(name, "<mem>") != 0) {
                old_value = fn->next_vreg++;
                emit_ir(fn, IR_LOAD_VAR, old_value, -1, -1, 0, TOK_EOF, name);
            }
            int val = lower_expr(fn, e->u.assign.rhs);
            if (op != TOK_EQ && old_value >= 0) {
                TokenKind binop = TOK_EOF;
                if (op == TOK_PLUSEQ) binop = TOK_PLUS;
                else if (op == TOK_MINUSEQ) binop = TOK_MINUS;
                else if (op == TOK_STAREQ) binop = TOK_STAR;
                else if (op == TOK_SLASHEQ) binop = TOK_SLASH;
                if (binop != TOK_EOF) {
                    int combined = fn->next_vreg++;
                    emit_ir(fn, IR_BINOP, combined, old_value, val, 0, binop, NULL);
                    val = combined;
                }
            }
            emit_ir(fn, IR_STORE_VAR, -1, val, -1, 0, TOK_EOF, name);
            return val;
        }
        case EXPR_CALL: {
            size_t ac = e->u.call.arg_count;
            int *arg_regs = ac ? xmalloc(ac * sizeof(int)) : NULL;
            for (size_t i = 0; i < ac; i++)
                arg_regs[i] = lower_expr(fn, e->u.call.args[i]);
            int d = fn->next_vreg++;
            const char *cname = e->u.call.resolved_name
                                    ? e->u.call.resolved_name
                                    : (e->u.call.callee && e->u.call.callee->kind == EXPR_IDENT
                                           ? e->u.call.callee->u.ident.name
                                           : "<fn>");
            IrInst *in = emit_ir(fn, IR_CALL, d, -1, -1, 0, TOK_EOF, cname);
            in->arg_count = (int)ac;
            in->args = arg_regs;
            return d;
        }
        case EXPR_CAST: {
            return lower_expr(fn, e->u.cast.expr);
        }
        default: {
            int d = fn->next_vreg++;
            emit_ir(fn, IR_CONST, d, -1, -1, 0, TOK_EOF, "<expr>");
            return d;
        }
    }
}

static int ir_current_block_terminated(const IrFunc *fn) {
    if (fn->cur_bb < 0 || (size_t)fn->cur_bb >= fn->block_count) return 1;
    const IrBlock *bb = &fn->blocks[fn->cur_bb];
    if (bb->count == 0) return 0;
    IrOp op = bb->insts[bb->count - 1].op;
    return op == IR_BR || op == IR_CBR || op == IR_RET;
}

static void lower_stmt(IrFunc *fn, const Stmt *st) {
    if (!st || ir_current_block_terminated(fn)) return;
    switch (st->kind) {
        case STMT_BLOCK:
            for (size_t i = 0; i < st->u.block.count; i++) {
                lower_stmt(fn, st->u.block.stmts[i]);
            }
            break;
        case STMT_LET: {
            int v = st->u.let.init ? lower_expr(fn, st->u.let.init) : -1;
            if (v >= 0) {
                emit_ir(fn, IR_STORE_VAR, -1, v, -1, 0, TOK_EOF, st->u.let.name);
            }
            break;
        }
        case STMT_EXPR:
            (void)lower_expr(fn, st->u.expr.expr);
            break;
        case STMT_RETURN: {
            int v = st->u.ret.expr ? lower_expr(fn, st->u.ret.expr) : -1;
            emit_ir(fn, IR_RET, -1, v, -1, 0, TOK_EOF, NULL);
            break;
        }
        case STMT_IF: {
            int cond = lower_expr(fn, st->u.ifs.cond);
            int then_bb = new_bb(fn);
            int else_bb = st->u.ifs.else_br ? new_bb(fn) : -1;
            int merge_bb = new_bb(fn);
            emit_ir(fn, IR_CBR, -1, cond, then_bb, else_bb >= 0 ? else_bb : merge_bb, TOK_EOF, NULL);

            fn->cur_bb = then_bb;
            lower_stmt(fn, st->u.ifs.then_br);
            if (!ir_current_block_terminated(fn))
                emit_ir(fn, IR_BR, -1, merge_bb, -1, 0, TOK_EOF, NULL);

            if (else_bb >= 0) {
                fn->cur_bb = else_bb;
                lower_stmt(fn, st->u.ifs.else_br);
                if (!ir_current_block_terminated(fn))
                    emit_ir(fn, IR_BR, -1, merge_bb, -1, 0, TOK_EOF, NULL);
            }
            fn->cur_bb = merge_bb;
            break;
        }
        case STMT_WHILE: {
            int hdr_bb = new_bb(fn);
            int body_bb = new_bb(fn);
            int exit_bb = new_bb(fn);
            emit_ir(fn, IR_BR, -1, hdr_bb, -1, 0, TOK_EOF, NULL);

            fn->cur_bb = hdr_bb;
            int cond = lower_expr(fn, st->u.whiles.cond);
            emit_ir(fn, IR_CBR, -1, cond, body_bb, exit_bb, TOK_EOF, NULL);

            fn->cur_bb = body_bb;
            lower_stmt(fn, st->u.whiles.body);
            if (!ir_current_block_terminated(fn))
                emit_ir(fn, IR_BR, -1, hdr_bb, -1, 0, TOK_EOF, NULL);

            fn->cur_bb = exit_bb;
            break;
        }
        case STMT_FOR: {
            int lo = lower_expr(fn, st->u.fors.lo);
            int hi = lower_expr(fn, st->u.fors.hi);
            emit_ir(fn, IR_STORE_VAR, -1, lo, -1, 0, TOK_EOF, st->u.fors.var);
            int hdr_bb = new_bb(fn);
            int body_bb = new_bb(fn);
            int exit_bb = new_bb(fn);
            emit_ir(fn, IR_BR, -1, hdr_bb, -1, 0, TOK_EOF, NULL);

            fn->cur_bb = hdr_bb;
            int iv = fn->next_vreg++;
            emit_ir(fn, IR_LOAD_VAR, iv, -1, -1, 0, TOK_EOF, st->u.fors.var);
            int cond = fn->next_vreg++;
            emit_ir(fn, IR_BINOP, cond, iv, hi, 0, TOK_LT, NULL);
            emit_ir(fn, IR_CBR, -1, cond, body_bb, exit_bb, TOK_EOF, NULL);

            fn->cur_bb = body_bb;
            lower_stmt(fn, st->u.fors.body);
            if (!ir_current_block_terminated(fn)) {
                int current = fn->next_vreg++;
                emit_ir(fn, IR_LOAD_VAR, current, -1, -1, 0, TOK_EOF, st->u.fors.var);
                int one = fn->next_vreg++;
                emit_ir(fn, IR_CONST, one, -1, -1, 1, TOK_EOF, NULL);
                int next = fn->next_vreg++;
                emit_ir(fn, IR_BINOP, next, current, one, 0, TOK_PLUS, NULL);
                emit_ir(fn, IR_STORE_VAR, -1, next, -1, 0, TOK_EOF, st->u.fors.var);
                emit_ir(fn, IR_BR, -1, hdr_bb, -1, 0, TOK_EOF, NULL);
            }

            fn->cur_bb = exit_bb;
            break;
        }
        case STMT_UNSAFE:
            lower_stmt(fn, st->u.unsafe_blk.body);
            break;
        default:
            break;
    }
}

static const char *binop_name(TokenKind op) {
    switch (op) {
        case TOK_PLUS: return "add";
        case TOK_MINUS: return "sub";
        case TOK_STAR: return "mul";
        case TOK_SLASH: return "sdiv";
        case TOK_PERCENT: return "srem";
        case TOK_AMP: return "and";
        case TOK_PIPE: return "or";
        case TOK_CARET: return "xor";
        case TOK_SHL: return "shl";
        case TOK_SHR: return "shr";
        case TOK_EQEQ: return "cmp.eq";
        case TOK_NEQ: return "cmp.ne";
        case TOK_LT: return "cmp.lt";
        case TOK_LE: return "cmp.le";
        case TOK_GT: return "cmp.gt";
        case TOK_GE: return "cmp.ge";
        default: return "op";
    }
}

/* Pass 1: Constant Folding & Algebraic Simplification */
static void ir_pass_const_fold(IrFunc *fn) {
    int n = fn->next_vreg;
    if (n <= 0) return;
    unsigned char *is_const = xcalloc((size_t)n, 1);
    long long *cval = xcalloc((size_t)n, sizeof(long long));

    for (size_t bi = 0; bi < fn->block_count; bi++) {
        IrBlock *bb = &fn->blocks[bi];
        for (size_t ii = 0; ii < bb->count; ii++) {
            IrInst *in = &bb->insts[ii];
            if (in->op == IR_CONST && in->dst >= 0 && !in->sym) {
                is_const[in->dst] = 1;
                cval[in->dst] = in->imm;
            } else if (in->op == IR_BINOP && in->dst >= 0 && in->a >= 0 && in->b >= 0) {
                int ca = is_const[in->a];
                int cb = is_const[in->b];
                if (ca && cb) {
                    long long x = cval[in->a], y = cval[in->b], r = 0;
                    int ok = 1;
                    switch (in->tok) {
                        case TOK_PLUS: ok = !__builtin_add_overflow(x, y, &r); break;
                        case TOK_MINUS: ok = !__builtin_sub_overflow(x, y, &r); break;
                        case TOK_STAR: ok = !__builtin_mul_overflow(x, y, &r); break;
                        case TOK_SLASH:
                            if (y == 0 || (x == LLONG_MIN && y == -1)) ok = 0;
                            else r = x / y;
                            break;
                        case TOK_PERCENT:
                            if (y == 0 || (x == LLONG_MIN && y == -1)) ok = 0;
                            else r = x % y;
                            break;
                        case TOK_AMP: r = x & y; break;
                        case TOK_PIPE: r = x | y; break;
                        case TOK_CARET: r = x ^ y; break;
                        case TOK_SHL: r = (long long)((unsigned long long)x << (y & 63)); break;
                        case TOK_SHR: r = x >> (y & 63); break;
                        case TOK_EQEQ: r = (x == y); break;
                        case TOK_NEQ: r = (x != y); break;
                        case TOK_LT: r = (x < y); break;
                        case TOK_LE: r = (x <= y); break;
                        case TOK_GT: r = (x > y); break;
                        case TOK_GE: r = (x >= y); break;
                        default: ok = 0; break;
                    }
                    if (ok) {
                        in->op = IR_CONST;
                        in->a = -1;
                        in->b = -1;
                        in->imm = r;
                        in->sym = NULL;
                        is_const[in->dst] = 1;
                        cval[in->dst] = r;
                        fn->folded++;
                    }
                } else if (in->tok == TOK_PLUS && cb && cval[in->b] == 0) {
                    in->op = IR_COPY; in->b = -1; fn->folded++;
                } else if (in->tok == TOK_PLUS && ca && cval[in->a] == 0) {
                    in->op = IR_COPY; in->a = in->b; in->b = -1; fn->folded++;
                } else if (in->tok == TOK_STAR && cb && cval[in->b] == 1) {
                    in->op = IR_COPY; in->b = -1; fn->folded++;
                } else if (in->tok == TOK_STAR && ((cb && cval[in->b] == 0) || (ca && cval[in->a] == 0))) {
                    in->op = IR_CONST; in->a = -1; in->b = -1; in->imm = 0;
                    is_const[in->dst] = 1; cval[in->dst] = 0; fn->folded++;
                }
            }
        }
    }
    free(is_const);
    free(cval);
}

/* Pass 2: Dead Virtual Register Elimination (DCE) */
static void ir_pass_dce(IrFunc *fn) {
    int n = fn->next_vreg;
    if (n <= 0) return;
    unsigned char *used = xcalloc((size_t)n, 1);

    for (size_t bi = 0; bi < fn->block_count; bi++) {
        IrBlock *bb = &fn->blocks[bi];
        for (size_t ii = 0; ii < bb->count; ii++) {
            IrInst *in = &bb->insts[ii];
            if (in->op == IR_PHI) {
                for (int k = 0; k < in->arg_count; k++)
                    if (in->args[k] >= 0 && in->args[k] < n) used[in->args[k]] = 1;
            } else if (in->op == IR_BINOP || in->op == IR_UNOP || in->op == IR_COPY ||
                       in->op == IR_STORE_VAR || in->op == IR_CBR || in->op == IR_RET) {
                if (in->a >= 0 && in->a < n) used[in->a] = 1;
                if (in->op == IR_BINOP && in->b >= 0 && in->b < n) used[in->b] = 1;
            } else if (in->op == IR_CALL) {
                int ac = in->arg_count;
                for (int k = 0; k < ac; k++) {
                    if (in->args[k] >= 0 && in->args[k] < n) used[in->args[k]] = 1;
                }
            }
        }
    }

    for (size_t bi = 0; bi < fn->block_count; bi++) {
        IrBlock *bb = &fn->blocks[bi];
        for (size_t ii = 0; ii < bb->count; ii++) {
            IrInst *in = &bb->insts[ii];
            if ((in->op == IR_CONST || in->op == IR_COPY || in->op == IR_BINOP ||
                 in->op == IR_UNOP || in->op == IR_LOAD_VAR) &&
                in->dst >= 0 && in->dst < n && !used[in->dst]) {
                in->op = IR_NOP;
                fn->dce_removed++;
            }
        }
    }
    free(used);
}

/* Build CFG predecessors, Cooper-Harvey-Kennedy immediate dominators, and dominance-frontier phi nodes */
static void add_pred(IrBlock *bb, int from) {
    for (int i = 0; i < bb->pred_count; i++)
        if (bb->preds[i] == from) return;
    if (bb->pred_count == bb->pred_cap) {
        bb->pred_cap = bb->pred_cap ? bb->pred_cap * 2 : 4;
        bb->preds = xrealloc(bb->preds, (size_t)bb->pred_cap * sizeof(int));
    }
    bb->preds[bb->pred_count++] = from;
}


static void ir_prepend_phi(IrFunc *fn, int bb_id, const char *sym) {
    IrBlock *bb = &fn->blocks[bb_id];
    /* Avoid duplicate phi for the same symbol in this block */
    for (size_t i = 0; i < bb->count; i++) {
        if (bb->insts[i].op == IR_PHI && bb->insts[i].sym && strcmp(bb->insts[i].sym, sym) == 0)
            return;
    }
    if (bb->count == bb->cap) {
        bb->cap = bb->cap ? bb->cap * 2 : 16;
        bb->insts = xrealloc(bb->insts, bb->cap * sizeof(IrInst));
    }
    memmove(&bb->insts[1], &bb->insts[0], bb->count * sizeof(IrInst));
    bb->count++;
    IrInst *in = &bb->insts[0];
    memset(in, 0, sizeof(*in));
    in->op = IR_PHI;
    in->dst = fn->next_vreg++;
    in->a = -1;
    in->b = -1;
    in->sym = sym;
    in->arg_count = bb->pred_count;
    if (in->arg_count > 0) {
        in->args = xmalloc((size_t)in->arg_count * sizeof(int));
        for (int p = 0; p < in->arg_count; p++) in->args[p] = -1;
    }
    fn->phis_inserted++;
}

static void ir_build_cfg_dom_and_phi(IrFunc *fn) {
    int nb = (int)fn->block_count;
    if (nb <= 0) return;

    /* 1. Collect predecessor edges from each block's actual terminator. */
    for (int bi = 0; bi < nb; bi++) {
        IrBlock *bb = &fn->blocks[bi];
        if (bb->count == 0) continue;
        IrInst *term = &bb->insts[bb->count - 1];
        if (term->op == IR_BR && term->a >= 0 && term->a < nb) {
            add_pred(&fn->blocks[term->a], bi);
        } else if (term->op == IR_CBR) {
            if (term->b >= 0 && term->b < nb) add_pred(&fn->blocks[term->b], bi);
            if (term->imm >= 0 && term->imm < nb) add_pred(&fn->blocks[term->imm], bi);
        }
    }

    /* 2. Compute reachability and dominators with dynamically sized bitsets.
     * This avoids relying on block IDs being reverse-postorder numbers. */
    unsigned char *reachable = xcalloc((size_t)nb, 1);
    int *queue = xmalloc((size_t)nb * sizeof(int));
    int qhead = 0, qtail = 0;
    reachable[0] = 1;
    queue[qtail++] = 0;
    while (qhead < qtail) {
        int from = queue[qhead++];
        IrBlock *src = &fn->blocks[from];
        if (src->count == 0) continue;
        IrInst *term = &src->insts[src->count - 1];
        int succs[2] = {-1, -1};
        int succ_count = 0;
        if (term->op == IR_BR) succs[succ_count++] = term->a;
        else if (term->op == IR_CBR) {
            succs[succ_count++] = term->b;
            succs[succ_count++] = (int)term->imm;
        }
        for (int s = 0; s < succ_count; s++) {
            int to = succs[s];
            if (to >= 0 && to < nb && !reachable[to]) {
                reachable[to] = 1;
                queue[qtail++] = to;
            }
        }
    }

    size_t words = ((size_t)nb + 63u) / 64u;
    uint64_t *dom = xcalloc((size_t)nb * words, sizeof(uint64_t));
    uint64_t *next_dom = xcalloc(words, sizeof(uint64_t));
    for (int b = 0; b < nb; b++) {
        fn->blocks[b].idom = -1;
        if (!reachable[b]) continue;
        uint64_t *row = &dom[(size_t)b * words];
        if (b == 0) {
            row[0] |= UINT64_C(1);
        } else {
            for (int d = 0; d < nb; d++)
                if (reachable[d]) row[(size_t)d / 64u] |= UINT64_C(1) << ((unsigned)d % 64u);
        }
    }

    int changed = 1;
    while (changed) {
        changed = 0;
        for (int b = 1; b < nb; b++) {
            if (!reachable[b]) continue;
            int have_pred = 0;
            memset(next_dom, 0, words * sizeof(uint64_t));
            for (int p = 0; p < fn->blocks[b].pred_count; p++) {
                int pred = fn->blocks[b].preds[p];
                if (pred < 0 || pred >= nb || !reachable[pred]) continue;
                const uint64_t *pred_dom = &dom[(size_t)pred * words];
                if (!have_pred) {
                    memcpy(next_dom, pred_dom, words * sizeof(uint64_t));
                    have_pred = 1;
                } else {
                    for (size_t w = 0; w < words; w++) next_dom[w] &= pred_dom[w];
                }
            }
            if (!have_pred) continue;
            next_dom[(size_t)b / 64u] |= UINT64_C(1) << ((unsigned)b % 64u);
            uint64_t *row = &dom[(size_t)b * words];
            if (memcmp(row, next_dom, words * sizeof(uint64_t)) != 0) {
                memcpy(row, next_dom, words * sizeof(uint64_t));
                changed = 1;
            }
        }
    }

    /* The immediate dominator is the strict dominator with the deepest
     * dominator set (the largest number of dominators). */
    for (int b = 1; b < nb; b++) {
        if (!reachable[b]) continue;
        const uint64_t *row = &dom[(size_t)b * words];
        int best = -1;
        int best_depth = -1;
        for (int d = 0; d < nb; d++) {
            if (d == b || !((row[(size_t)d / 64u] >> ((unsigned)d % 64u)) & 1u))
                continue;
            const uint64_t *drow = &dom[(size_t)d * words];
            int depth = 0;
            for (size_t w = 0; w < words; w++) {
                uint64_t bits = drow[w];
                while (bits) { bits &= bits - 1; depth++; }
            }
            if (depth > best_depth) { best = d; best_depth = depth; }
        }
        fn->blocks[b].idom = best;
    }
    fn->blocks[0].idom = 0;

    /* 3. Compute full dominance frontiers for reachable CFG nodes. */
    for (int b = 0; b < nb; b++)
        fn->blocks[b].df = xcalloc((size_t)nb, 1);
    for (int b = 0; b < nb; b++) {
        if (!reachable[b]) continue;
        IrBlock *bb = &fn->blocks[b];
        int reachable_preds = 0;
        for (int p = 0; p < bb->pred_count; p++)
            if (reachable[bb->preds[p]]) reachable_preds++;
        if (reachable_preds < 2) continue;
        for (int p = 0; p < bb->pred_count; p++) {
            int runner = bb->preds[p];
            if (runner < 0 || runner >= nb || !reachable[runner]) continue;
            int guard = 0;
            while (runner >= 0 && runner != bb->idom && guard++ < nb) {
                fn->blocks[runner].df[b] = 1;
                runner = fn->blocks[runner].idom;
            }
        }
    }
    free(next_dom);
    free(dom);
    free(queue);
    free(reachable);
    int cap_nb = nb;

    /* 4. Insert PHIs at the iterated dominance frontier of each variable.
     * Newly inserted PHIs are definitions and can force downstream PHIs. */
    size_t store_capacity = 0;
    for (int b = 0; b < cap_nb; b++)
        for (size_t ii = 0; ii < fn->blocks[b].count; ii++)
            if (fn->blocks[b].insts[ii].op == IR_STORE_VAR)
                store_capacity++;

    const char **symbols = xmalloc((store_capacity ? store_capacity : 1) * sizeof(*symbols));
    int symbol_count = 0;
    for (int b = 0; b < cap_nb; b++) {
        IrBlock *bb = &fn->blocks[b];
        for (size_t ii = 0; ii < bb->count; ii++) {
            IrInst *in = &bb->insts[ii];
            if (in->op != IR_STORE_VAR || !in->sym ||
                strcmp(in->sym, "<mem>") == 0)
                continue;
            int found = 0;
            for (int s = 0; s < symbol_count; s++)
                if (strcmp(symbols[s], in->sym) == 0) { found = 1; break; }
            if (!found) symbols[symbol_count++] = in->sym;
        }
    }

    for (int s = 0; s < symbol_count; s++) {
        unsigned char *has_def = xcalloc((size_t)cap_nb, 1);
        unsigned char *has_phi = xcalloc((size_t)cap_nb, 1);
        unsigned char *queued = xcalloc((size_t)cap_nb, 1);
        int *worklist = xmalloc((size_t)cap_nb * sizeof(int));
        int head = 0, tail = 0;

        for (int b = 0; b < cap_nb; b++) {
            IrBlock *bb = &fn->blocks[b];
            for (size_t ii = 0; ii < bb->count; ii++) {
                IrInst *in = &bb->insts[ii];
                if (in->op == IR_STORE_VAR && in->sym &&
                    strcmp(in->sym, symbols[s]) == 0) {
                    has_def[b] = 1;
                    break;
                }
            }
            if (has_def[b]) {
                worklist[tail++] = b;
                queued[b] = 1;
            }
        }

        while (head < tail) {
            int x = worklist[head++];
            for (int y = 0; y < cap_nb; y++) {
                if (!fn->blocks[x].df[y] ||
                    fn->blocks[y].pred_count < 2 || has_phi[y])
                    continue;

                ir_prepend_phi(fn, y, symbols[s]);
                has_phi[y] = 1;
                if (!has_def[y] && !queued[y]) {
                    worklist[tail++] = y;
                    queued[y] = 1;
                }
            }
        }
        free(worklist);
        free(queued);
        free(has_phi);
        free(has_def);
    }
    free(symbols);
}

/* Pass 3: SSA Variable Value Renaming.
 * Values flow down the dominator tree; PHIs collect the reaching value from
 * each CFG predecessor, and local loads become copies of their SSA value. */
static int ir_ssa_symbol_index(const char **names, int nsym, const char *sym) {
    if (!sym || strcmp(sym, "<mem>") == 0) return -1;
    for (int i = 0; i < nsym; i++)
        if (strcmp(names[i], sym) == 0) return i;
    return -1;
}

typedef struct {
    int bb_id;
    int next_child;
    int *saved_values;
    int *saved_versions;
} IrRenameFrame;

static void ir_ssa_process_block(IrFunc *fn, int bb_id,
                                 const char **names, int nsym,
                                 int *current, int *versions) {
    int nb = (int)fn->block_count;
    IrBlock *bb = &fn->blocks[bb_id];

    for (size_t ii = 0; ii < bb->count; ii++) {
        IrInst *in = &bb->insts[ii];
        if (in->op == IR_PHI) {
            int idx = ir_ssa_symbol_index(names, nsym, in->sym);
            if (idx >= 0) {
                current[idx] = in->dst;
                in->ssa_ver = ++versions[idx];
            }
        }
    }

    for (size_t ii = 0; ii < bb->count; ii++) {
        IrInst *in = &bb->insts[ii];
        if (!in->sym) continue;
        int idx = ir_ssa_symbol_index(names, nsym, in->sym);
        if (idx < 0) continue;
        if (in->op == IR_PARAM && in->dst >= 0) {
            current[idx] = in->dst;
            in->ssa_ver = ++versions[idx];
        } else if (in->op == IR_STORE_VAR && in->a >= 0) {
            current[idx] = in->a;
            in->ssa_ver = ++versions[idx];
            in->op = IR_NOP;
        } else if (in->op == IR_LOAD_VAR && current[idx] >= 0) {
            in->op = IR_COPY;
            in->a = current[idx];
            in->b = -1;
            in->sym = NULL;
            in->ssa_ver = versions[idx];
        }
    }

    int successors[2] = {-1, -1}, succ_count = 0;
    if (bb->count > 0) {
        IrInst *term = &bb->insts[bb->count - 1];
        if (term->op == IR_BR) successors[succ_count++] = term->a;
        else if (term->op == IR_CBR) {
            successors[succ_count++] = term->b;
            successors[succ_count++] = (int)term->imm;
        }
    }
    for (int s = 0; s < succ_count; s++) {
        int succ_id = successors[s];
        if (succ_id < 0 || succ_id >= nb) continue;
        IrBlock *succ = &fn->blocks[succ_id];
        int pred_index = -1;
        for (int p = 0; p < succ->pred_count; p++)
            if (succ->preds[p] == bb_id) { pred_index = p; break; }
        if (pred_index < 0) continue;
        for (size_t ii = 0; ii < succ->count; ii++) {
            IrInst *phi = &succ->insts[ii];
            if (phi->op != IR_PHI) continue;
            int idx = ir_ssa_symbol_index(names, nsym, phi->sym);
            if (idx >= 0 && pred_index < phi->arg_count)
                phi->args[pred_index] = current[idx];
        }
    }
}

/* Iterative dominator-tree traversal avoids C call-stack growth on deep CFGs. */
static void ir_ssa_rename_root(IrFunc *fn, int root,
                              const char **names, int nsym,
                              int *current, int *versions,
                              unsigned char *visited) {
    int nb = (int)fn->block_count;
    IrRenameFrame *stack = xcalloc((size_t)nb, sizeof(IrRenameFrame));
    int top = 0;

    stack[0].bb_id = root;
    stack[0].next_child = 0;
    stack[0].saved_values = xmalloc((size_t)(nsym ? nsym : 1) * sizeof(int));
    stack[0].saved_versions = xmalloc((size_t)(nsym ? nsym : 1) * sizeof(int));
    memcpy(stack[0].saved_values, current, (size_t)nsym * sizeof(int));
    memcpy(stack[0].saved_versions, versions, (size_t)nsym * sizeof(int));
    visited[root] = 1;
    ir_ssa_process_block(fn, root, names, nsym, current, versions);

    while (top >= 0) {
        IrRenameFrame *frame = &stack[top];
        int child = -1;
        while (frame->next_child < nb) {
            int candidate = frame->next_child++;
            if (candidate != frame->bb_id && !visited[candidate] &&
                fn->blocks[candidate].idom == frame->bb_id) {
                child = candidate;
                break;
            }
        }

        if (child >= 0) {
            top++;
            stack[top].bb_id = child;
            stack[top].next_child = 0;
            stack[top].saved_values = xmalloc((size_t)(nsym ? nsym : 1) * sizeof(int));
            stack[top].saved_versions = xmalloc((size_t)(nsym ? nsym : 1) * sizeof(int));
            memcpy(stack[top].saved_values, current, (size_t)nsym * sizeof(int));
            memcpy(stack[top].saved_versions, versions, (size_t)nsym * sizeof(int));
            visited[child] = 1;
            ir_ssa_process_block(fn, child, names, nsym, current, versions);
        } else {
            memcpy(current, frame->saved_values, (size_t)nsym * sizeof(int));
            memcpy(versions, frame->saved_versions, (size_t)nsym * sizeof(int));
            free(frame->saved_versions);
            free(frame->saved_values);
            top--;
        }
    }
    free(stack);
}

static void ir_pass_ssa_rename(IrFunc *fn) {
    size_t symbol_capacity = 0;
    for (size_t bi = 0; bi < fn->block_count; bi++)
        for (size_t ii = 0; ii < fn->blocks[bi].count; ii++) {
            IrInst *in = &fn->blocks[bi].insts[ii];
            if (in->sym && (in->op == IR_PHI || in->op == IR_PARAM ||
                            in->op == IR_STORE_VAR || in->op == IR_LOAD_VAR) &&
                strcmp(in->sym, "<mem>") != 0)
                symbol_capacity++;
        }
    if (symbol_capacity == 0 || fn->block_count == 0) return;

    const char **names = xmalloc(symbol_capacity * sizeof(*names));
    int nsym = 0;
    for (size_t bi = 0; bi < fn->block_count; bi++) {
        IrBlock *bb = &fn->blocks[bi];
        for (size_t ii = 0; ii < bb->count; ii++) {
            IrInst *in = &bb->insts[ii];
            if (!in->sym || (in->op != IR_PHI && in->op != IR_PARAM &&
                             in->op != IR_STORE_VAR && in->op != IR_LOAD_VAR)) continue;
            if (ir_ssa_symbol_index(names, nsym, in->sym) < 0 &&
                strcmp(in->sym, "<mem>") != 0)
                names[nsym++] = in->sym;
        }
    }

    int *current = xmalloc((size_t)nsym * sizeof(int));
    int *versions = xcalloc((size_t)nsym, sizeof(int));
    for (int k = 0; k < nsym; k++) current[k] = -1;

    unsigned char *visited = xcalloc(fn->block_count, 1);
    ir_ssa_rename_root(fn, 0, names, nsym, current, versions, visited);
    for (size_t bi = 1; bi < fn->block_count; bi++) {
        if (!visited[bi] && fn->blocks[bi].idom < 0) {
            for (int k = 0; k < nsym; k++) {
                current[k] = -1;
                versions[k] = 0;
            }
            ir_ssa_rename_root(fn, (int)bi, names, nsym, current,
                               versions, visited);
        }
    }
    free(visited);
    free(versions);
    free(current);
    free(names);
}
/* Pass 4: Greedy Graph-Coloring Register Allocation (5 callee-saved GPRs: rbx, r12-r15) */
static const char *g_phys_regs[5] = {"rbx", "r12", "r13", "r14", "r15"};

static int ir_bit_test(const uint64_t *bits, int reg) {
    return (int)((bits[(size_t)reg / 64u] >> ((unsigned)reg % 64u)) & 1u);
}

static void ir_bit_set(uint64_t *bits, int reg) {
    bits[(size_t)reg / 64u] |= UINT64_C(1) << ((unsigned)reg % 64u);
}

static void ir_mark_use(uint64_t *set, const uint64_t *defined, int reg, int nv) {
    if (reg < 0 || reg >= nv) return;
    if (!defined || !ir_bit_test(defined, reg)) ir_bit_set(set, reg);
}

static void ir_collect_uses(const IrInst *in, uint64_t *set,
                            const uint64_t *defined, int nv) {
    switch (in->op) {
        case IR_COPY:
        case IR_UNOP:
        case IR_STORE_VAR:
        case IR_CBR:
        case IR_RET:
            ir_mark_use(set, defined, in->a, nv);
            break;
        case IR_BINOP:
            ir_mark_use(set, defined, in->a, nv);
            ir_mark_use(set, defined, in->b, nv);
            break;
        case IR_CALL:
            for (int k = 0; k < in->arg_count; k++)
                ir_mark_use(set, defined, in->args[k], nv);
            break;
        case IR_PHI:
            /* PHI inputs are edge uses and are added to predecessor live-out. */
            break;
        default:
            break;
    }
}

/* CFG-aware liveness and interference-based greedy coloring.
 * PHI operands are conservatively treated as block uses; this can increase
 * spills, but it cannot incorrectly reuse a register across a live value. */
#include "worst.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <limits.h>
#include <stdint.h>

typedef enum {
    IR_CONST,
    IR_PARAM,
    IR_COPY,
    IR_BINOP,
    IR_UNOP,
    IR_CALL,
    IR_LOAD_VAR,
    IR_STORE_VAR,
    IR_BR,
    IR_CBR,
    IR_RET,
    IR_PHI,
    IR_NOP
} IrOp;

typedef struct {
    IrOp op;
    int dst;       /* -1 if none */
    int a;         /* operand 1 vreg or target bb */
    int b;         /* operand 2 vreg or else bb */
    long long imm; /* constant value */
    TokenKind tok; /* operator for BINOP/UNOP */
    const char *sym;
    int arg_count;
    int *args;
    int ssa_ver;
} IrInst;

typedef struct {
    int id;
    IrInst *insts;
    size_t count;
    size_t cap;
    int *preds;
    int pred_count;
    int pred_cap;
    int idom;
    unsigned char *df;
} IrBlock;

typedef struct {
    const char *name;
    IrBlock *blocks;
    size_t block_count;
    size_t block_cap;
    int cur_bb;
    int next_vreg;
    int folded;
    int dce_removed;
    int phis_inserted;
    int regs_used;
    int spills;
    int licm_hoisted;
    int cse_elim;
    int inline_sites;
    int is_inline_leaf;
    int verified;
    int alloc_verified;
    int *vreg_color;
} IrFunc;

static int new_bb(IrFunc *fn) {
    if (fn->block_count == fn->block_cap) {
        fn->block_cap = fn->block_cap ? fn->block_cap * 2 : 8;
        fn->blocks = xrealloc(fn->blocks, fn->block_cap * sizeof(IrBlock));
    }
    int id = (int)fn->block_count;
    IrBlock *bb = &fn->blocks[fn->block_count++];
    bb->id = id;
    bb->insts = NULL;
    bb->count = 0;
    bb->cap = 0;
    bb->preds = NULL;
    bb->pred_count = 0;
    bb->pred_cap = 0;
    bb->idom = -1;
    bb->df = NULL;
    return id;
}

static IrInst *emit_ir(IrFunc *fn, IrOp op, int dst, int a, int b, long long imm, TokenKind tok, const char *sym) {
    IrBlock *bb = &fn->blocks[fn->cur_bb];
    if (bb->count == bb->cap) {
        bb->cap = bb->cap ? bb->cap * 2 : 16;
        bb->insts = xrealloc(bb->insts, bb->cap * sizeof(IrInst));
    }
    IrInst *in = &bb->insts[bb->count++];
    in->op = op;
    in->dst = dst;
    in->a = a;
    in->b = b;
    in->imm = imm;
    in->tok = tok;
    in->sym = sym;
    in->arg_count = 0;
    in->args = NULL;
    in->ssa_ver = 0;
    return in;
}

static int ir_current_block_terminated(const IrFunc *fn);

static int lower_expr(IrFunc *fn, const Expr *e) {
    if (!e) return -1;
    switch (e->kind) {
        case EXPR_INT: {
            int d = fn->next_vreg++;
            emit_ir(fn, IR_CONST, d, -1, -1, e->u.int_val, TOK_EOF, NULL);
            return d;
        }
        case EXPR_BOOL: {
            int d = fn->next_vreg++;
            emit_ir(fn, IR_CONST, d, -1, -1, e->u.bool_val ? 1 : 0, TOK_EOF, NULL);
            return d;
        }
        case EXPR_FLOAT: {
            union { double d; unsigned long long u; } bits;
            bits.d = e->u.float_val;
            int d = fn->next_vreg++;
            emit_ir(fn, IR_CONST, d, -1, -1, (long long)bits.u, TOK_EOF, "<f64>");
            return d;
        }
        case EXPR_IDENT: {
            int d = fn->next_vreg++;
            emit_ir(fn, IR_LOAD_VAR, d, -1, -1, 0, TOK_EOF, e->u.ident.name);
            return d;
        }
        case EXPR_UNARY: {
            int a = lower_expr(fn, e->u.unary.rhs);
            int d = fn->next_vreg++;
            emit_ir(fn, IR_UNOP, d, a, -1, 0, e->u.unary.op, NULL);
            return d;
        }
        case EXPR_BINARY: {
            if (e->u.binary.op == TOK_ANDAND || e->u.binary.op == TOK_OROR) {
                int lhs = lower_expr(fn, e->u.binary.lhs);
                int rhs_bb = new_bb(fn);
                int short_bb = new_bb(fn);
                int merge_bb = new_bb(fn);
                if (e->u.binary.op == TOK_ANDAND)
                    emit_ir(fn, IR_CBR, -1, lhs, rhs_bb, short_bb, TOK_EOF, NULL);
                else
                    emit_ir(fn, IR_CBR, -1, lhs, short_bb, rhs_bb, TOK_EOF, NULL);

                fn->cur_bb = short_bb;
                int short_value = fn->next_vreg++;
                emit_ir(fn, IR_CONST, short_value, -1, -1,
                        e->u.binary.op == TOK_OROR ? 1 : 0, TOK_EOF, NULL);
                emit_ir(fn, IR_BR, -1, merge_bb, -1, 0, TOK_EOF, NULL);

                fn->cur_bb = rhs_bb;
                int rhs_value = lower_expr(fn, e->u.binary.rhs);
                int rhs_pred = fn->cur_bb;
                if (!ir_current_block_terminated(fn))
                    emit_ir(fn, IR_BR, -1, merge_bb, -1, 0, TOK_EOF, NULL);

                fn->cur_bb = merge_bb;
                int d = fn->next_vreg++;
                IrInst *phi = emit_ir(fn, IR_PHI, d, -1, -1, 0, TOK_EOF, NULL);
                phi->arg_count = 2;
                phi->args = xmalloc(2 * sizeof(int));
                if (rhs_pred < short_bb) {
                    phi->args[0] = rhs_value;
                    phi->args[1] = short_value;
                } else {
                    phi->args[0] = short_value;
                    phi->args[1] = rhs_value;
                }
                return d;
            }
            int a = lower_expr(fn, e->u.binary.lhs);
            int b = lower_expr(fn, e->u.binary.rhs);
            int d = fn->next_vreg++;
            emit_ir(fn, IR_BINOP, d, a, b, 0, e->u.binary.op, NULL);
            return d;
        }
        case EXPR_ASSIGN: {
            const char *name = (e->u.assign.lhs && e->u.assign.lhs->kind == EXPR_IDENT)
                                   ? e->u.assign.lhs->u.ident.name
                                   : "<mem>";
            int old_value = -1;
            TokenKind op = e->u.assign.op;
            if (op != TOK_EQ && strcmp(name, "<mem>") != 0) {
                old_value = fn->next_vreg++;
                emit_ir(fn, IR_LOAD_VAR, old_value, -1, -1, 0, TOK_EOF, name);
            }
            int val = lower_expr(fn, e->u.assign.rhs);
            if (op != TOK_EQ && old_value >= 0) {
                TokenKind binop = TOK_EOF;
                if (op == TOK_PLUSEQ) binop = TOK_PLUS;
                else if (op == TOK_MINUSEQ) binop = TOK_MINUS;
                else if (op == TOK_STAREQ) binop = TOK_STAR;
                else if (op == TOK_SLASHEQ) binop = TOK_SLASH;
                if (binop != TOK_EOF) {
                    int combined = fn->next_vreg++;
                    emit_ir(fn, IR_BINOP, combined, old_value, val, 0, binop, NULL);
                    val = combined;
                }
            }
            emit_ir(fn, IR_STORE_VAR, -1, val, -1, 0, TOK_EOF, name);
            return val;
        }
        case EXPR_CALL: {
            size_t ac = e->u.call.arg_count;
            int *arg_regs = ac ? xmalloc(ac * sizeof(int)) : NULL;
            for (size_t i = 0; i < ac; i++)
                arg_regs[i] = lower_expr(fn, e->u.call.args[i]);
            int d = fn->next_vreg++;
            const char *cname = e->u.call.resolved_name
                                    ? e->u.call.resolved_name
                                    : (e->u.call.callee && e->u.call.callee->kind == EXPR_IDENT
                                           ? e->u.call.callee->u.ident.name
                                           : "<fn>");
            IrInst *in = emit_ir(fn, IR_CALL, d, -1, -1, 0, TOK_EOF, cname);
            in->arg_count = (int)ac;
            in->args = arg_regs;
            return d;
        }
        case EXPR_CAST: {
            return lower_expr(fn, e->u.cast.expr);
        }
        default: {
            int d = fn->next_vreg++;
            emit_ir(fn, IR_CONST, d, -1, -1, 0, TOK_EOF, "<expr>");
            return d;
        }
    }
}

static int ir_current_block_terminated(const IrFunc *fn) {
    if (fn->cur_bb < 0 || (size_t)fn->cur_bb >= fn->block_count) return 1;
    const IrBlock *bb = &fn->blocks[fn->cur_bb];
    if (bb->count == 0) return 0;
    IrOp op = bb->insts[bb->count - 1].op;
    return op == IR_BR || op == IR_CBR || op == IR_RET;
}

static void lower_stmt(IrFunc *fn, const Stmt *st) {
    if (!st || ir_current_block_terminated(fn)) return;
    switch (st->kind) {
        case STMT_BLOCK:
            for (size_t i = 0; i < st->u.block.count; i++) {
                lower_stmt(fn, st->u.block.stmts[i]);
            }
            break;
        case STMT_LET: {
            int v = st->u.let.init ? lower_expr(fn, st->u.let.init) : -1;
            if (v >= 0) {
                emit_ir(fn, IR_STORE_VAR, -1, v, -1, 0, TOK_EOF, st->u.let.name);
            }
            break;
        }
        case STMT_EXPR:
            (void)lower_expr(fn, st->u.expr.expr);
            break;
        case STMT_RETURN: {
            int v = st->u.ret.expr ? lower_expr(fn, st->u.ret.expr) : -1;
            emit_ir(fn, IR_RET, -1, v, -1, 0, TOK_EOF, NULL);
            break;
        }
        case STMT_IF: {
            int cond = lower_expr(fn, st->u.ifs.cond);
            int then_bb = new_bb(fn);
            int else_bb = st->u.ifs.else_br ? new_bb(fn) : -1;
            int merge_bb = new_bb(fn);
            emit_ir(fn, IR_CBR, -1, cond, then_bb, else_bb >= 0 ? else_bb : merge_bb, TOK_EOF, NULL);

            fn->cur_bb = then_bb;
            lower_stmt(fn, st->u.ifs.then_br);
            if (!ir_current_block_terminated(fn))
                emit_ir(fn, IR_BR, -1, merge_bb, -1, 0, TOK_EOF, NULL);

            if (else_bb >= 0) {
                fn->cur_bb = else_bb;
                lower_stmt(fn, st->u.ifs.else_br);
                if (!ir_current_block_terminated(fn))
                    emit_ir(fn, IR_BR, -1, merge_bb, -1, 0, TOK_EOF, NULL);
            }
            fn->cur_bb = merge_bb;
            break;
        }
        case STMT_WHILE: {
            int hdr_bb = new_bb(fn);
            int body_bb = new_bb(fn);
            int exit_bb = new_bb(fn);
            emit_ir(fn, IR_BR, -1, hdr_bb, -1, 0, TOK_EOF, NULL);

            fn->cur_bb = hdr_bb;
            int cond = lower_expr(fn, st->u.whiles.cond);
            emit_ir(fn, IR_CBR, -1, cond, body_bb, exit_bb, TOK_EOF, NULL);

            fn->cur_bb = body_bb;
            lower_stmt(fn, st->u.whiles.body);
            if (!ir_current_block_terminated(fn))
                emit_ir(fn, IR_BR, -1, hdr_bb, -1, 0, TOK_EOF, NULL);

            fn->cur_bb = exit_bb;
            break;
        }
        case STMT_FOR: {
            int lo = lower_expr(fn, st->u.fors.lo);
            int hi = lower_expr(fn, st->u.fors.hi);
            emit_ir(fn, IR_STORE_VAR, -1, lo, -1, 0, TOK_EOF, st->u.fors.var);
            int hdr_bb = new_bb(fn);
            int body_bb = new_bb(fn);
            int exit_bb = new_bb(fn);
            emit_ir(fn, IR_BR, -1, hdr_bb, -1, 0, TOK_EOF, NULL);

            fn->cur_bb = hdr_bb;
            int iv = fn->next_vreg++;
            emit_ir(fn, IR_LOAD_VAR, iv, -1, -1, 0, TOK_EOF, st->u.fors.var);
            int cond = fn->next_vreg++;
            emit_ir(fn, IR_BINOP, cond, iv, hi, 0, TOK_LT, NULL);
            emit_ir(fn, IR_CBR, -1, cond, body_bb, exit_bb, TOK_EOF, NULL);

            fn->cur_bb = body_bb;
            lower_stmt(fn, st->u.fors.body);
            if (!ir_current_block_terminated(fn)) {
                int current = fn->next_vreg++;
                emit_ir(fn, IR_LOAD_VAR, current, -1, -1, 0, TOK_EOF, st->u.fors.var);
                int one = fn->next_vreg++;
                emit_ir(fn, IR_CONST, one, -1, -1, 1, TOK_EOF, NULL);
                int next = fn->next_vreg++;
                emit_ir(fn, IR_BINOP, next, current, one, 0, TOK_PLUS, NULL);
                emit_ir(fn, IR_STORE_VAR, -1, next, -1, 0, TOK_EOF, st->u.fors.var);
                emit_ir(fn, IR_BR, -1, hdr_bb, -1, 0, TOK_EOF, NULL);
            }

            fn->cur_bb = exit_bb;
            break;
        }
        case STMT_UNSAFE:
            lower_stmt(fn, st->u.unsafe_blk.body);
            break;
        default:
            break;
    }
}

static const char *binop_name(TokenKind op) {
    switch (op) {
        case TOK_PLUS: return "add";
        case TOK_MINUS: return "sub";
        case TOK_STAR: return "mul";
        case TOK_SLASH: return "sdiv";
        case TOK_PERCENT: return "srem";
        case TOK_AMP: return "and";
        case TOK_PIPE: return "or";
        case TOK_CARET: return "xor";
        case TOK_SHL: return "shl";
        case TOK_SHR: return "shr";
        case TOK_EQEQ: return "cmp.eq";
        case TOK_NEQ: return "cmp.ne";
        case TOK_LT: return "cmp.lt";
        case TOK_LE: return "cmp.le";
        case TOK_GT: return "cmp.gt";
        case TOK_GE: return "cmp.ge";
        default: return "op";
    }
}

/* Pass 1: Constant Folding & Algebraic Simplification */
static void ir_pass_const_fold(IrFunc *fn) {
    int n = fn->next_vreg;
    if (n <= 0) return;
    unsigned char *is_const = xcalloc((size_t)n, 1);
    long long *cval = xcalloc((size_t)n, sizeof(long long));

    for (size_t bi = 0; bi < fn->block_count; bi++) {
        IrBlock *bb = &fn->blocks[bi];
        for (size_t ii = 0; ii < bb->count; ii++) {
            IrInst *in = &bb->insts[ii];
            if (in->op == IR_CONST && in->dst >= 0 && !in->sym) {
                is_const[in->dst] = 1;
                cval[in->dst] = in->imm;
            } else if (in->op == IR_BINOP && in->dst >= 0 && in->a >= 0 && in->b >= 0) {
                int ca = is_const[in->a];
                int cb = is_const[in->b];
                if (ca && cb) {
                    long long x = cval[in->a], y = cval[in->b], r = 0;
                    int ok = 1;
                    switch (in->tok) {
                        case TOK_PLUS: ok = !__builtin_add_overflow(x, y, &r); break;
                        case TOK_MINUS: ok = !__builtin_sub_overflow(x, y, &r); break;
                        case TOK_STAR: ok = !__builtin_mul_overflow(x, y, &r); break;
                        case TOK_SLASH:
                            if (y == 0 || (x == LLONG_MIN && y == -1)) ok = 0;
                            else r = x / y;
                            break;
                        case TOK_PERCENT:
                            if (y == 0 || (x == LLONG_MIN && y == -1)) ok = 0;
                            else r = x % y;
                            break;
                        case TOK_AMP: r = x & y; break;
                        case TOK_PIPE: r = x | y; break;
                        case TOK_CARET: r = x ^ y; break;
                        case TOK_SHL: r = (long long)((unsigned long long)x << (y & 63)); break;
                        case TOK_SHR: r = x >> (y & 63); break;
                        case TOK_EQEQ: r = (x == y); break;
                        case TOK_NEQ: r = (x != y); break;
                        case TOK_LT: r = (x < y); break;
                        case TOK_LE: r = (x <= y); break;
                        case TOK_GT: r = (x > y); break;
                        case TOK_GE: r = (x >= y); break;
                        default: ok = 0; break;
                    }
                    if (ok) {
                        in->op = IR_CONST;
                        in->a = -1;
                        in->b = -1;
                        in->imm = r;
                        in->sym = NULL;
                        is_const[in->dst] = 1;
                        cval[in->dst] = r;
                        fn->folded++;
                    }
                } else if (in->tok == TOK_PLUS && cb && cval[in->b] == 0) {
                    in->op = IR_COPY; in->b = -1; fn->folded++;
                } else if (in->tok == TOK_PLUS && ca && cval[in->a] == 0) {
                    in->op = IR_COPY; in->a = in->b; in->b = -1; fn->folded++;
                } else if (in->tok == TOK_STAR && cb && cval[in->b] == 1) {
                    in->op = IR_COPY; in->b = -1; fn->folded++;
                } else if (in->tok == TOK_STAR && ((cb && cval[in->b] == 0) || (ca && cval[in->a] == 0))) {
                    in->op = IR_CONST; in->a = -1; in->b = -1; in->imm = 0;
                    is_const[in->dst] = 1; cval[in->dst] = 0; fn->folded++;
                }
            }
        }
    }
    free(is_const);
    free(cval);
}

/* Pass 2: Dead Virtual Register Elimination (DCE) */
static void ir_pass_dce(IrFunc *fn) {
    int n = fn->next_vreg;
    if (n <= 0) return;
    unsigned char *used = xcalloc((size_t)n, 1);

    for (size_t bi = 0; bi < fn->block_count; bi++) {
        IrBlock *bb = &fn->blocks[bi];
        for (size_t ii = 0; ii < bb->count; ii++) {
            IrInst *in = &bb->insts[ii];
            if (in->op == IR_PHI) {
                for (int k = 0; k < in->arg_count; k++)
                    if (in->args[k] >= 0 && in->args[k] < n) used[in->args[k]] = 1;
            } else if (in->op == IR_BINOP || in->op == IR_UNOP || in->op == IR_COPY ||
                       in->op == IR_STORE_VAR || in->op == IR_CBR || in->op == IR_RET) {
                if (in->a >= 0 && in->a < n) used[in->a] = 1;
                if (in->op == IR_BINOP && in->b >= 0 && in->b < n) used[in->b] = 1;
            } else if (in->op == IR_CALL) {
                int ac = in->arg_count;
                for (int k = 0; k < ac; k++) {
                    if (in->args[k] >= 0 && in->args[k] < n) used[in->args[k]] = 1;
                }
            }
        }
    }

    for (size_t bi = 0; bi < fn->block_count; bi++) {
        IrBlock *bb = &fn->blocks[bi];
        for (size_t ii = 0; ii < bb->count; ii++) {
            IrInst *in = &bb->insts[ii];
            if ((in->op == IR_CONST || in->op == IR_COPY || in->op == IR_BINOP ||
                 in->op == IR_UNOP || in->op == IR_LOAD_VAR) &&
                in->dst >= 0 && in->dst < n && !used[in->dst]) {
                in->op = IR_NOP;
                fn->dce_removed++;
            }
        }
    }
    free(used);
}

/* Build CFG predecessors, Cooper-Harvey-Kennedy immediate dominators, and dominance-frontier phi nodes */
static void add_pred(IrBlock *bb, int from) {
    for (int i = 0; i < bb->pred_count; i++)
        if (bb->preds[i] == from) return;
    if (bb->pred_count == bb->pred_cap) {
        bb->pred_cap = bb->pred_cap ? bb->pred_cap * 2 : 4;
        bb->preds = xrealloc(bb->preds, (size_t)bb->pred_cap * sizeof(int));
    }
    bb->preds[bb->pred_count++] = from;
}


static void ir_prepend_phi(IrFunc *fn, int bb_id, const char *sym) {
    IrBlock *bb = &fn->blocks[bb_id];
    /* Avoid duplicate phi for the same symbol in this block */
    for (size_t i = 0; i < bb->count; i++) {
        if (bb->insts[i].op == IR_PHI && bb->insts[i].sym && strcmp(bb->insts[i].sym, sym) == 0)
            return;
    }
    if (bb->count == bb->cap) {
        bb->cap = bb->cap ? bb->cap * 2 : 16;
        bb->insts = xrealloc(bb->insts, bb->cap * sizeof(IrInst));
    }
    memmove(&bb->insts[1], &bb->insts[0], bb->count * sizeof(IrInst));
    bb->count++;
    IrInst *in = &bb->insts[0];
    memset(in, 0, sizeof(*in));
    in->op = IR_PHI;
    in->dst = fn->next_vreg++;
    in->a = -1;
    in->b = -1;
    in->sym = sym;
    in->arg_count = bb->pred_count;
    if (in->arg_count > 0) {
        in->args = xmalloc((size_t)in->arg_count * sizeof(int));
        for (int p = 0; p < in->arg_count; p++) in->args[p] = -1;
    }
    fn->phis_inserted++;
}

static void ir_build_cfg_dom_and_phi(IrFunc *fn) {
    int nb = (int)fn->block_count;
    if (nb <= 0) return;

    /* 1. Collect predecessor edges from each block's actual terminator. */
    for (int bi = 0; bi < nb; bi++) {
        IrBlock *bb = &fn->blocks[bi];
        if (bb->count == 0) continue;
        IrInst *term = &bb->insts[bb->count - 1];
        if (term->op == IR_BR && term->a >= 0 && term->a < nb) {
            add_pred(&fn->blocks[term->a], bi);
        } else if (term->op == IR_CBR) {
            if (term->b >= 0 && term->b < nb) add_pred(&fn->blocks[term->b], bi);
            if (term->imm >= 0 && term->imm < nb) add_pred(&fn->blocks[term->imm], bi);
        }
    }

    /* 2. Compute reachability and dominators with dynamically sized bitsets.
     * This avoids relying on block IDs being reverse-postorder numbers. */
    unsigned char *reachable = xcalloc((size_t)nb, 1);
    int *queue = xmalloc((size_t)nb * sizeof(int));
    int qhead = 0, qtail = 0;
    reachable[0] = 1;
    queue[qtail++] = 0;
    while (qhead < qtail) {
        int from = queue[qhead++];
        IrBlock *src = &fn->blocks[from];
        if (src->count == 0) continue;
        IrInst *term = &src->insts[src->count - 1];
        int succs[2] = {-1, -1};
        int succ_count = 0;
        if (term->op == IR_BR) succs[succ_count++] = term->a;
        else if (term->op == IR_CBR) {
            succs[succ_count++] = term->b;
            succs[succ_count++] = (int)term->imm;
        }
        for (int s = 0; s < succ_count; s++) {
            int to = succs[s];
            if (to >= 0 && to < nb && !reachable[to]) {
                reachable[to] = 1;
                queue[qtail++] = to;
            }
        }
    }

    size_t words = ((size_t)nb + 63u) / 64u;
    uint64_t *dom = xcalloc((size_t)nb * words, sizeof(uint64_t));
    uint64_t *next_dom = xcalloc(words, sizeof(uint64_t));
    for (int b = 0; b < nb; b++) {
        fn->blocks[b].idom = -1;
        if (!reachable[b]) continue;
        uint64_t *row = &dom[(size_t)b * words];
        if (b == 0) {
            row[0] |= UINT64_C(1);
        } else {
            for (int d = 0; d < nb; d++)
                if (reachable[d]) row[(size_t)d / 64u] |= UINT64_C(1) << ((unsigned)d % 64u);
        }
    }

    int changed = 1;
    while (changed) {
        changed = 0;
        for (int b = 1; b < nb; b++) {
            if (!reachable[b]) continue;
            int have_pred = 0;
            memset(next_dom, 0, words * sizeof(uint64_t));
            for (int p = 0; p < fn->blocks[b].pred_count; p++) {
                int pred = fn->blocks[b].preds[p];
                if (pred < 0 || pred >= nb || !reachable[pred]) continue;
                const uint64_t *pred_dom = &dom[(size_t)pred * words];
                if (!have_pred) {
                    memcpy(next_dom, pred_dom, words * sizeof(uint64_t));
                    have_pred = 1;
                } else {
                    for (size_t w = 0; w < words; w++) next_dom[w] &= pred_dom[w];
                }
            }
            if (!have_pred) continue;
            next_dom[(size_t)b / 64u] |= UINT64_C(1) << ((unsigned)b % 64u);
            uint64_t *row = &dom[(size_t)b * words];
            if (memcmp(row, next_dom, words * sizeof(uint64_t)) != 0) {
                memcpy(row, next_dom, words * sizeof(uint64_t));
                changed = 1;
            }
        }
    }

    /* The immediate dominator is the strict dominator with the deepest
     * dominator set (the largest number of dominators). */
    for (int b = 1; b < nb; b++) {
        if (!reachable[b]) continue;
        const uint64_t *row = &dom[(size_t)b * words];
        int best = -1;
        int best_depth = -1;
        for (int d = 0; d < nb; d++) {
            if (d == b || !((row[(size_t)d / 64u] >> ((unsigned)d % 64u)) & 1u))
                continue;
            const uint64_t *drow = &dom[(size_t)d * words];
            int depth = 0;
            for (size_t w = 0; w < words; w++) {
                uint64_t bits = drow[w];
                while (bits) { bits &= bits - 1; depth++; }
            }
            if (depth > best_depth) { best = d; best_depth = depth; }
        }
        fn->blocks[b].idom = best;
    }
    fn->blocks[0].idom = 0;

    /* 3. Compute full dominance frontiers for reachable CFG nodes. */
    for (int b = 0; b < nb; b++)
        fn->blocks[b].df = xcalloc((size_t)nb, 1);
    for (int b = 0; b < nb; b++) {
        if (!reachable[b]) continue;
        IrBlock *bb = &fn->blocks[b];
        int reachable_preds = 0;
        for (int p = 0; p < bb->pred_count; p++)
            if (reachable[bb->preds[p]]) reachable_preds++;
        if (reachable_preds < 2) continue;
        for (int p = 0; p < bb->pred_count; p++) {
            int runner = bb->preds[p];
            if (runner < 0 || runner >= nb || !reachable[runner]) continue;
            int guard = 0;
            while (runner >= 0 && runner != bb->idom && guard++ < nb) {
                fn->blocks[runner].df[b] = 1;
                runner = fn->blocks[runner].idom;
            }
        }
    }
    free(next_dom);
    free(dom);
    free(queue);
    free(reachable);
    int cap_nb = nb;

    /* 4. Insert PHIs at the iterated dominance frontier of each variable.
     * Newly inserted PHIs are definitions and can force downstream PHIs. */
    size_t store_capacity = 0;
    for (int b = 0; b < cap_nb; b++)
        for (size_t ii = 0; ii < fn->blocks[b].count; ii++)
            if (fn->blocks[b].insts[ii].op == IR_STORE_VAR)
                store_capacity++;

    const char **symbols = xmalloc((store_capacity ? store_capacity : 1) * sizeof(*symbols));
    int symbol_count = 0;
    for (int b = 0; b < cap_nb; b++) {
        IrBlock *bb = &fn->blocks[b];
        for (size_t ii = 0; ii < bb->count; ii++) {
            IrInst *in = &bb->insts[ii];
            if (in->op != IR_STORE_VAR || !in->sym ||
                strcmp(in->sym, "<mem>") == 0)
                continue;
            int found = 0;
            for (int s = 0; s < symbol_count; s++)
                if (strcmp(symbols[s], in->sym) == 0) { found = 1; break; }
            if (!found) symbols[symbol_count++] = in->sym;
        }
    }

    for (int s = 0; s < symbol_count; s++) {
        unsigned char *has_def = xcalloc((size_t)cap_nb, 1);
        unsigned char *has_phi = xcalloc((size_t)cap_nb, 1);
        unsigned char *queued = xcalloc((size_t)cap_nb, 1);
        int *worklist = xmalloc((size_t)cap_nb * sizeof(int));
        int head = 0, tail = 0;

        for (int b = 0; b < cap_nb; b++) {
            IrBlock *bb = &fn->blocks[b];
            for (size_t ii = 0; ii < bb->count; ii++) {
                IrInst *in = &bb->insts[ii];
                if (in->op == IR_STORE_VAR && in->sym &&
                    strcmp(in->sym, symbols[s]) == 0) {
                    has_def[b] = 1;
                    break;
                }
            }
            if (has_def[b]) {
                worklist[tail++] = b;
                queued[b] = 1;
            }
        }

        while (head < tail) {
            int x = worklist[head++];
            for (int y = 0; y < cap_nb; y++) {
                if (!fn->blocks[x].df[y] ||
                    fn->blocks[y].pred_count < 2 || has_phi[y])
                    continue;

                ir_prepend_phi(fn, y, symbols[s]);
                has_phi[y] = 1;
                if (!has_def[y] && !queued[y]) {
                    worklist[tail++] = y;
                    queued[y] = 1;
                }
            }
        }
        free(worklist);
        free(queued);
        free(has_phi);
        free(has_def);
    }
    free(symbols);
}

/* Pass 3: SSA Variable Value Renaming.
 * Values flow down the dominator tree; PHIs collect the reaching value from
 * each CFG predecessor, and local loads become copies of their SSA value. */
static int ir_ssa_symbol_index(const char **names, int nsym, const char *sym) {
    if (!sym || strcmp(sym, "<mem>") == 0) return -1;
    for (int i = 0; i < nsym; i++)
        if (strcmp(names[i], sym) == 0) return i;
    return -1;
}

typedef struct {
    int bb_id;
    int next_child;
    int *saved_values;
    int *saved_versions;
} IrRenameFrame;

static void ir_ssa_process_block(IrFunc *fn, int bb_id,
                                 const char **names, int nsym,
                                 int *current, int *versions) {
    int nb = (int)fn->block_count;
    IrBlock *bb = &fn->blocks[bb_id];

    for (size_t ii = 0; ii < bb->count; ii++) {
        IrInst *in = &bb->insts[ii];
        if (in->op == IR_PHI) {
            int idx = ir_ssa_symbol_index(names, nsym, in->sym);
            if (idx >= 0) {
                current[idx] = in->dst;
                in->ssa_ver = ++versions[idx];
            }
        }
    }

    for (size_t ii = 0; ii < bb->count; ii++) {
        IrInst *in = &bb->insts[ii];
        if (!in->sym) continue;
        int idx = ir_ssa_symbol_index(names, nsym, in->sym);
        if (idx < 0) continue;
        if (in->op == IR_PARAM && in->dst >= 0) {
            current[idx] = in->dst;
            in->ssa_ver = ++versions[idx];
        } else if (in->op == IR_STORE_VAR && in->a >= 0) {
            current[idx] = in->a;
            in->ssa_ver = ++versions[idx];
            in->op = IR_NOP;
        } else if (in->op == IR_LOAD_VAR && current[idx] >= 0) {
            in->op = IR_COPY;
            in->a = current[idx];
            in->b = -1;
            in->sym = NULL;
            in->ssa_ver = versions[idx];
        }
    }

    int successors[2] = {-1, -1}, succ_count = 0;
    if (bb->count > 0) {
        IrInst *term = &bb->insts[bb->count - 1];
        if (term->op == IR_BR) successors[succ_count++] = term->a;
        else if (term->op == IR_CBR) {
            successors[succ_count++] = term->b;
            successors[succ_count++] = (int)term->imm;
        }
    }
    for (int s = 0; s < succ_count; s++) {
        int succ_id = successors[s];
        if (succ_id < 0 || succ_id >= nb) continue;
        IrBlock *succ = &fn->blocks[succ_id];
        int pred_index = -1;
        for (int p = 0; p < succ->pred_count; p++)
            if (succ->preds[p] == bb_id) { pred_index = p; break; }
        if (pred_index < 0) continue;
        for (size_t ii = 0; ii < succ->count; ii++) {
            IrInst *phi = &succ->insts[ii];
            if (phi->op != IR_PHI) continue;
            int idx = ir_ssa_symbol_index(names, nsym, phi->sym);
            if (idx >= 0 && pred_index < phi->arg_count)
                phi->args[pred_index] = current[idx];
        }
    }
}

/* Iterative dominator-tree traversal avoids C call-stack growth on deep CFGs. */
static void ir_ssa_rename_root(IrFunc *fn, int root,
                              const char **names, int nsym,
                              int *current, int *versions,
                              unsigned char *visited) {
    int nb = (int)fn->block_count;
    IrRenameFrame *stack = xcalloc((size_t)nb, sizeof(IrRenameFrame));
    int top = 0;

    stack[0].bb_id = root;
    stack[0].next_child = 0;
    stack[0].saved_values = xmalloc((size_t)(nsym ? nsym : 1) * sizeof(int));
    stack[0].saved_versions = xmalloc((size_t)(nsym ? nsym : 1) * sizeof(int));
    memcpy(stack[0].saved_values, current, (size_t)nsym * sizeof(int));
    memcpy(stack[0].saved_versions, versions, (size_t)nsym * sizeof(int));
    visited[root] = 1;
    ir_ssa_process_block(fn, root, names, nsym, current, versions);

    while (top >= 0) {
        IrRenameFrame *frame = &stack[top];
        int child = -1;
        while (frame->next_child < nb) {
            int candidate = frame->next_child++;
            if (candidate != frame->bb_id && !visited[candidate] &&
                fn->blocks[candidate].idom == frame->bb_id) {
                child = candidate;
                break;
            }
        }

        if (child >= 0) {
            top++;
            stack[top].bb_id = child;
            stack[top].next_child = 0;
            stack[top].saved_values = xmalloc((size_t)(nsym ? nsym : 1) * sizeof(int));
            stack[top].saved_versions = xmalloc((size_t)(nsym ? nsym : 1) * sizeof(int));
            memcpy(stack[top].saved_values, current, (size_t)nsym * sizeof(int));
            memcpy(stack[top].saved_versions, versions, (size_t)nsym * sizeof(int));
            visited[child] = 1;
            ir_ssa_process_block(fn, child, names, nsym, current, versions);
        } else {
            memcpy(current, frame->saved_values, (size_t)nsym * sizeof(int));
            memcpy(versions, frame->saved_versions, (size_t)nsym * sizeof(int));
            free(frame->saved_versions);
            free(frame->saved_values);
            top--;
        }
    }
    free(stack);
}

static void ir_pass_ssa_rename(IrFunc *fn) {
    size_t symbol_capacity = 0;
    for (size_t bi = 0; bi < fn->block_count; bi++)
        for (size_t ii = 0; ii < fn->blocks[bi].count; ii++) {
            IrInst *in = &fn->blocks[bi].insts[ii];
            if (in->sym && (in->op == IR_PHI || in->op == IR_PARAM ||
                            in->op == IR_STORE_VAR || in->op == IR_LOAD_VAR) &&
                strcmp(in->sym, "<mem>") != 0)
                symbol_capacity++;
        }
    if (symbol_capacity == 0 || fn->block_count == 0) return;

    const char **names = xmalloc(symbol_capacity * sizeof(*names));
    int nsym = 0;
    for (size_t bi = 0; bi < fn->block_count; bi++) {
        IrBlock *bb = &fn->blocks[bi];
        for (size_t ii = 0; ii < bb->count; ii++) {
            IrInst *in = &bb->insts[ii];
            if (!in->sym || (in->op != IR_PHI && in->op != IR_PARAM &&
                             in->op != IR_STORE_VAR && in->op != IR_LOAD_VAR)) continue;
            if (ir_ssa_symbol_index(names, nsym, in->sym) < 0 &&
                strcmp(in->sym, "<mem>") != 0)
                names[nsym++] = in->sym;
        }
    }

    int *current = xmalloc((size_t)nsym * sizeof(int));
    int *versions = xcalloc((size_t)nsym, sizeof(int));
    for (int k = 0; k < nsym; k++) current[k] = -1;

    unsigned char *visited = xcalloc(fn->block_count, 1);
    ir_ssa_rename_root(fn, 0, names, nsym, current, versions, visited);
    for (size_t bi = 1; bi < fn->block_count; bi++) {
        if (!visited[bi] && fn->blocks[bi].idom < 0) {
            for (int k = 0; k < nsym; k++) {
                current[k] = -1;
                versions[k] = 0;
            }
            ir_ssa_rename_root(fn, (int)bi, names, nsym, current,
                               versions, visited);
        }
    }
    free(visited);
    free(versions);
    free(current);
    free(names);
}
/* Pass 4: Greedy Graph-Coloring Register Allocation (5 callee-saved GPRs: rbx, r12-r15) */
static const char *g_phys_regs[5] = {"rbx", "r12", "r13", "r14", "r15"};

static int ir_bit_test(const uint64_t *bits, int reg) {
    return (int)((bits[(size_t)reg / 64u] >> ((unsigned)reg % 64u)) & 1u);
}

static void ir_bit_set(uint64_t *bits, int reg) {
    bits[(size_t)reg / 64u] |= UINT64_C(1) << ((unsigned)reg % 64u);
}

static void ir_mark_use(uint64_t *set, const uint64_t *defined, int reg, int nv) {
    if (reg < 0 || reg >= nv) return;
    if (!defined || !ir_bit_test(defined, reg)) ir_bit_set(set, reg);
}

static void ir_collect_uses(const IrInst *in, uint64_t *set,
                            const uint64_t *defined, int nv) {
    switch (in->op) {
        case IR_COPY:
        case IR_UNOP:
        case IR_STORE_VAR:
        case IR_CBR:
        case IR_RET:
            ir_mark_use(set, defined, in->a, nv);
            break;
        case IR_BINOP:
            ir_mark_use(set, defined, in->a, nv);
            ir_mark_use(set, defined, in->b, nv);
            break;
        case IR_CALL:
            for (int k = 0; k < in->arg_count; k++)
                ir_mark_use(set, defined, in->args[k], nv);
            break;
        case IR_PHI:
            /* PHI inputs are edge uses and are added to predecessor live-out. */
            break;
        default:
            break;
    }
}

/* CFG-aware liveness and interference-based greedy coloring.
 * PHI operands are conservatively treated as block uses; this can increase
 * spills, but it cannot incorrectly reuse a register across a live value. */
static void ir_pass_graph_color_regalloc(IrFunc *fn) {
    int nv = fn->next_vreg;
    int nb = (int)fn->block_count;
    if (nv <= 0 || nb <= 0) {
        fn->alloc_verified = 1;
        return;
    }

    size_t words = ((size_t)nv + 63u) / 64u;
    if (words == 0 || (size_t)nb > SIZE_MAX / words ||
        (size_t)nv > SIZE_MAX / words)
        return;

    size_t block_words = (size_t)nb * words;
    size_t interference_words = (size_t)nv * words;
    if (block_words > SIZE_MAX / sizeof(uint64_t) ||
        interference_words > SIZE_MAX / sizeof(uint64_t) ||
        words > SIZE_MAX / sizeof(uint64_t) ||
        (size_t)nv > SIZE_MAX / sizeof(int))
        return;
    uint64_t *use = xcalloc(block_words, sizeof(uint64_t));
    uint64_t *def = xcalloc(block_words, sizeof(uint64_t));
    uint64_t *live_in = xcalloc(block_words, sizeof(uint64_t));
    uint64_t *live_out = xcalloc(block_words, sizeof(uint64_t));
    uint64_t *active_bits = xcalloc(words, sizeof(uint64_t));

    for (int bi = 0; bi < nb; bi++) {
        uint64_t *block_use = &use[(size_t)bi * words];
        uint64_t *block_def = &def[(size_t)bi * words];
        IrBlock *bb = &fn->blocks[bi];
        for (size_t ii = 0; ii < bb->count; ii++) {
            IrInst *in = &bb->insts[ii];
            if (in->op == IR_NOP) continue;
            ir_collect_uses(in, block_use, block_def, nv);
            ir_collect_uses(in, active_bits, NULL, nv);
            if (in->op == IR_PHI) {
                for (int k = 0; k < in->arg_count; k++)
                    if (in->args[k] >= 0 && in->args[k] < nv)
                        ir_bit_set(active_bits, in->args[k]);
            }
            if (in->dst >= 0 && in->dst < nv) {
                ir_bit_set(block_def, in->dst);
                ir_bit_set(active_bits, in->dst);
            }
        }
    }

    uint64_t *next_in = xmalloc(words * sizeof(uint64_t));
    uint64_t *next_out = xmalloc(words * sizeof(uint64_t));
    int changed = 1;
    while (changed) {
        changed = 0;
        for (int bi = nb - 1; bi >= 0; bi--) {
            memset(next_out, 0, words * sizeof(uint64_t));
            IrBlock *bb = &fn->blocks[bi];
            if (bb->count > 0) {
                IrInst *term = &bb->insts[bb->count - 1];
                int succs[2] = {-1, -1}, count = 0;
                if (term->op == IR_BR) succs[count++] = term->a;
                else if (term->op == IR_CBR) {
                    succs[count++] = term->b;
                    succs[count++] = (int)term->imm;
                }
                for (int s = 0; s < count; s++) {
                    int succ = succs[s];
                    if (succ < 0 || succ >= nb) continue;
                    const uint64_t *succ_in = &live_in[(size_t)succ * words];
                    for (size_t w = 0; w < words; w++) next_out[w] |= succ_in[w];

                    /* PHI operands are live only on their corresponding incoming edge. */
                    int pred_index = -1;
                    for (int p = 0; p < fn->blocks[succ].pred_count; p++)
                        if (fn->blocks[succ].preds[p] == bi) {
                            pred_index = p;
                            break;
                        }
                    if (pred_index >= 0) {
                        IrBlock *succ_bb = &fn->blocks[succ];
                        for (size_t ii = 0; ii < succ_bb->count; ii++) {
                            IrInst *phi = &succ_bb->insts[ii];
                            if (phi->op != IR_PHI) continue;
                            if (pred_index < phi->arg_count)
                                ir_mark_use(next_out, NULL, phi->args[pred_index], nv);
                        }
                    }
                }
            }

            const uint64_t *block_use = &use[(size_t)bi * words];
            const uint64_t *block_def = &def[(size_t)bi * words];
            for (size_t w = 0; w < words; w++)
                next_in[w] = block_use[w] | (next_out[w] & ~block_def[w]);

            uint64_t *out_row = &live_out[(size_t)bi * words];
            uint64_t *in_row = &live_in[(size_t)bi * words];
            if (memcmp(out_row, next_out, words * sizeof(uint64_t)) != 0 ||
                memcmp(in_row, next_in, words * sizeof(uint64_t)) != 0) {
                memcpy(out_row, next_out, words * sizeof(uint64_t));
                memcpy(in_row, next_in, words * sizeof(uint64_t));
                changed = 1;
            }
        }
    }

    uint64_t *interference = xcalloc(interference_words, sizeof(uint64_t));
    uint64_t *live = xmalloc(words * sizeof(uint64_t));
    for (int bi = 0; bi < nb; bi++) {
        memcpy(live, &live_out[(size_t)bi * words], words * sizeof(uint64_t));
        IrBlock *bb = &fn->blocks[bi];
        for (size_t ii = bb->count; ii > 0; ii--) {
            IrInst *in = &bb->insts[ii - 1];
            if (in->op == IR_NOP) continue;
            int dst = in->dst;
            if (dst >= 0 && dst < nv) {
                uint64_t *edges = &interference[(size_t)dst * words];
                for (int r = 0; r < nv; r++) {
                    if (r == dst || !ir_bit_test(live, r)) continue;
                    ir_bit_set(edges, r);
                    ir_bit_set(&interference[(size_t)r * words], dst);
                }
                live[(size_t)dst / 64u] &=
                    ~(UINT64_C(1) << ((unsigned)dst % 64u));
            }
            ir_collect_uses(in, live, NULL, nv);
        }
    }

    fn->vreg_color = xmalloc((size_t)nv * sizeof(int));
    for (int i = 0; i < nv; i++) fn->vreg_color[i] = -1;
    int active_count = 0;
    for (int i = 0; i < nv; i++)
        if (ir_bit_test(active_bits, i)) active_count++;

    unsigned char *colored = xcalloc((size_t)nv, 1);
    unsigned char *saturation_masks = xcalloc((size_t)nv, 1);
    int *degrees = xcalloc((size_t)nv, sizeof(int));
    for (int i = 0; i < nv; i++) {
        if (!ir_bit_test(active_bits, i)) continue;
        const uint64_t *edges = &interference[(size_t)i * words];
        for (int j = 0; j < nv; j++)
            if (j != i && ir_bit_test(active_bits, j) && ir_bit_test(edges, j))
                degrees[i]++;
    }

    int max_color = -1;
    int spills = 0;
    for (int remaining = active_count; remaining > 0; remaining--) {
        int best = -1;
        int best_saturation = -1;
        int best_degree = -1;

        /* DSATUR ordering: color the most constrained value first. */
        for (int i = 0; i < nv; i++) {
            if (!ir_bit_test(active_bits, i) || colored[i]) continue;
            unsigned char mask = saturation_masks[i];
            int saturation = 0;
            while (mask) { mask &= (unsigned char)(mask - 1); saturation++; }
            if (saturation > best_saturation ||
                (saturation == best_saturation && degrees[i] > best_degree)) {
                best = i;
                best_saturation = saturation;
                best_degree = degrees[i];
            }
        }

        if (best < 0) break;
        int chosen = -1;
        for (int color = 0; color < 5; color++)
            if (!(saturation_masks[best] & (unsigned char)(1u << color))) {
                chosen = color;
                break;
            }
        if (chosen >= 0) {
            fn->vreg_color[best] = chosen;
            if (chosen > max_color) max_color = chosen;
        } else {
            fn->vreg_color[best] = -2;
            spills++;
        }
        colored[best] = 1;

        const uint64_t *edges = &interference[(size_t)best * words];
        for (int j = 0; j < nv; j++) {
            if (j == best || colored[j] || !ir_bit_test(active_bits, j) ||
                !ir_bit_test(edges, j)) continue;
            if (chosen >= 0)
                saturation_masks[j] |= (unsigned char)(1u << chosen);
            if (degrees[j] > 0) degrees[j]--;
        }
    }
    free(degrees);
    free(saturation_masks);
    free(colored);

    fn->alloc_verified = 1;
    int verified_spills = 0;
    for (int i = 0; i < nv; i++) {
        if (!ir_bit_test(active_bits, i)) continue;
        int color = fn->vreg_color[i];
        if (color == -2) verified_spills++;
        else if (color < 0 || color >= 5) fn->alloc_verified = 0;
        if (color >= 0) {
            const uint64_t *edges = &interference[(size_t)i * words];
            for (int j = i + 1; j < nv; j++)
                if (ir_bit_test(edges, j) && fn->vreg_color[j] == color)
                    fn->alloc_verified = 0;
        }
    }
    if (verified_spills != spills) fn->alloc_verified = 0;

    fn->regs_used = max_color + 1;
    fn->spills = spills;
    free(live);
    free(active_bits);
    free(interference);
    free(next_out);
    free(next_in);
    free(live_out);
    free(live_in);
    free(def);
    free(use);
}
/* Pass 2c: Local Common Subexpression Elimination (CSE) */
static void ir_pass_cse(IrFunc *fn) {
    for (size_t bi = 0; bi < fn->block_count; bi++) {
        IrBlock *bb = &fn->blocks[bi];
        for (size_t i = 0; i < bb->count; i++) {
            IrInst *cur = &bb->insts[i];
            if (cur->op != IR_BINOP || cur->dst < 0) continue;
            for (size_t j = 0; j < i; j++) {
                const IrInst *prev = &bb->insts[j];
                if (prev->op == IR_BINOP && prev->dst >= 0 &&
                    prev->tok == cur->tok && prev->a == cur->a && prev->b == cur->b) {
                    cur->op = IR_COPY;
                    cur->a = prev->dst;
                    cur->b = -1;
                    fn->cse_elim++;
                    break;
                }
            }
        }
    }
}

/* Return true when candidate is dominated by dom in the computed CFG tree. */
static int ir_block_dominated_by(const IrFunc *fn, int candidate, int dom) {
    int current = candidate;
    int guard = 0;
    while (current >= 0 && current < (int)fn->block_count && guard++ <= (int)fn->block_count) {
        if (current == dom) return 1;
        int parent = fn->blocks[current].idom;
        if (parent == current || parent < 0) break;
        current = parent;
    }
    return 0;
}

/* Pass 2b: Conservative LICM for single-latch natural loops. */
static void ir_pass_licm(IrFunc *fn) {
    int nb = (int)fn->block_count;
    for (int bi = 1; bi < nb; bi++) {
        IrBlock *latch = &fn->blocks[bi];
        if (latch->count == 0) continue;

        IrInst *backedge = &latch->insts[latch->count - 1];
        if (backedge->op != IR_BR || backedge->a < 0 || backedge->a >= nb)
            continue;

        int header_id = backedge->a;
        if (!ir_block_dominated_by(fn, bi, header_id))
            continue;

        IrBlock *header = &fn->blocks[header_id];
        int preheader_id = -1;
        int latch_count = 0;
        int valid = 1;

        /*
         * Classify predecessors by dominance, not block-number ordering.
         * A natural-loop backedge comes from a block dominated by its header;
         * the preheader is the unique predecessor not dominated by the header.
         * Multiple latches are conservatively skipped until we can combine
         * their invariant candidates safely.
         */
        for (int p = 0; p < header->pred_count; p++) {
            int pred_id = header->preds[p];
            if (ir_block_dominated_by(fn, pred_id, header_id)) {
                latch_count++;
                if (pred_id != bi) valid = 0;
            } else {
                if (preheader_id >= 0) valid = 0;
                preheader_id = pred_id;
            }
        }
        if (!valid || latch_count != 1 || preheader_id < 0)
            continue;

        IrBlock *preheader = &fn->blocks[preheader_id];
        if (preheader->count == 0) continue;
        IrInst *preheader_term = &preheader->insts[preheader->count - 1];
        if (preheader_term->op != IR_BR || preheader_term->a != header_id)
            continue;

        size_t ins_pos = preheader->count - 1;
        for (size_t ii = 0; ii < latch->count; ii++) {
            IrInst *in = &latch->insts[ii];
            if (in->op != IR_CONST || in->dst < 0 || in->sym)
                continue;
            if (preheader->count == preheader->cap) {
                preheader->cap = preheader->cap ? preheader->cap * 2 : 16;
                preheader->insts = xrealloc(preheader->insts,
                                            preheader->cap * sizeof(IrInst));
            }
            memmove(&preheader->insts[ins_pos + 1],
                    &preheader->insts[ins_pos],
                    (preheader->count - ins_pos) * sizeof(IrInst));
            preheader->insts[ins_pos] = *in;
            preheader->count++;
            ins_pos++;
            in->args = NULL; /* ownership moved with the instruction */
            in->arg_count = 0;
            in->op = IR_NOP;
            fn->licm_hoisted++;
        }
    }
}

/* Pass 2d: Small-Leaf Function Inlining Candidate Analysis */
static void ir_pass_inline_analysis(IrFunc *fn) {
    int has_call = 0;
    size_t live = 0;
    for (size_t bi = 0; bi < fn->block_count; bi++) {
        IrBlock *bb = &fn->blocks[bi];
        for (size_t ii = 0; ii < bb->count; ii++) {
            IrInst *in = &bb->insts[ii];
            if (in->op == IR_NOP) continue;
            live++;
            if (in->op == IR_CALL) has_call = 1;
        }
    }
    fn->is_inline_leaf = (fn->block_count == 1 && !has_call && live <= 12) ? 1 : 0;
}

static void ir_mark_inline_sites(IrFunc *fn, const char **leaf_names, int leaf_count) {
    for (size_t bi = 0; bi < fn->block_count; bi++) {
        IrBlock *bb = &fn->blocks[bi];
        for (size_t ii = 0; ii < bb->count; ii++) {
            IrInst *in = &bb->insts[ii];
            if (in->op == IR_CALL && in->sym) {
                for (int k = 0; k < leaf_count; k++) {
                    if (strcmp(in->sym, leaf_names[k]) == 0) {
                        fn->inline_sites++;
                        break;
                    }
                }
            }
        }
    }
}

static int ir_verify_cfg_ssa(const IrFunc *fn) {
    int ok = 1;
    if (!fn || fn->next_vreg < 0 || fn->block_count == 0 ||
        fn->block_count > (size_t)INT_MAX || !fn->blocks ||
        fn->block_count > fn->block_cap)
        return 0;

    /* Validate container invariants before any verifier traversal or allocation. */
    for (size_t bi = 0; bi < fn->block_count; bi++) {
        const IrBlock *bb = &fn->blocks[bi];
        if (bb->count > bb->cap || (bb->count > 0 && !bb->insts) ||
            bb->pred_count < 0 || bb->pred_count > bb->pred_cap ||
            (bb->pred_count > 0 && !bb->preds))
            return 0;
        for (size_t ii = 0; ii < bb->count; ii++) {
            const IrInst *in = &bb->insts[ii];
            if (in->op < IR_CONST || in->op > IR_NOP)
                return 0;
            if ((in->op == IR_CALL || in->op == IR_PHI) &&
                (in->arg_count < 0 ||
                 (in->arg_count > 0 && !in->args)))
                return 0;
            if ((in->op == IR_CALL || in->op == IR_LOAD_VAR ||
                 in->op == IR_STORE_VAR) && !in->sym)
                return 0;
        }
    }

    int nv = fn->next_vreg;
    int nb = (int)fn->block_count;
    if ((size_t)nv > SIZE_MAX / sizeof(int) || fn->blocks[0].idom != 0)
        return 0;

    int *def_block = xmalloc((size_t)(nv ? nv : 1) * sizeof(int));
    int *def_pos = xmalloc((size_t)(nv ? nv : 1) * sizeof(int));
    for (int r = 0; r < nv; r++) {
        def_block[r] = -1;
        def_pos[r] = -1;
    }

    /* Collect unique SSA definitions and validate block terminators. */
    for (int bi = 0; bi < nb; bi++) {
        const IrBlock *bb = &fn->blocks[bi];
        if (bb->id != bi || bb->pred_count < 0 ||
            (bb->pred_count > 0 && !bb->preds)) ok = 0;
        int seen_non_phi = 0;
        for (size_t ii = 0; ii < bb->count; ii++) {
            const IrInst *in = &bb->insts[ii];
            if (in->op == IR_NOP) continue;
            if (in->op == IR_PHI) {
                if (seen_non_phi) ok = 0;
            } else if (in->op != IR_NOP) {
                seen_non_phi = 1;
            }
            if (in->op == IR_BR || in->op == IR_CBR || in->op == IR_RET) {
                if (ii + 1 != bb->count) ok = 0;
                if (in->op == IR_BR && (in->a < 0 || in->a >= nb)) ok = 0;
                if (in->op == IR_CBR &&
                    (in->b < 0 || in->b >= nb || in->imm < 0 || in->imm >= nb))
                    ok = 0;
            }
            /* Definitions must have a destination; side-effect/control ops must not. */
            switch (in->op) {
                case IR_CONST:
                case IR_PARAM:
                case IR_COPY:
                case IR_BINOP:
                case IR_UNOP:
                case IR_CALL:
                case IR_LOAD_VAR:
                case IR_PHI:
                    if (in->dst < 0) ok = 0;
                    break;
                case IR_STORE_VAR:
                case IR_BR:
                case IR_CBR:
                case IR_RET:
                    if (in->dst != -1) ok = 0;
                    break;
                case IR_NOP:
                    break;
            }
            if (in->dst < -1) ok = 0;
            if (in->dst >= 0) {
                if (in->dst >= nv || def_block[in->dst] >= 0) {
                    ok = 0;
                } else {
                    def_block[in->dst] = bi;
                    def_pos[in->dst] = (int)ii;
                }
            }
            if (in->op == IR_CALL &&
                (in->arg_count < 0 || (in->arg_count > 0 && !in->args)))
                ok = 0;
            if (in->op == IR_PHI &&
                (in->arg_count != bb->pred_count ||
                 (in->arg_count > 0 && (!in->args || !bb->preds))))
                ok = 0;

            /* Reject missing or out-of-range operands before dominance checks. */
            switch (in->op) {
                case IR_COPY:
                case IR_UNOP:
                case IR_STORE_VAR:
                case IR_CBR:
                    if (in->a < 0 || in->a >= nv) ok = 0;
                    break;
                case IR_BINOP:
                    if (in->a < 0 || in->a >= nv ||
                        in->b < 0 || in->b >= nv) ok = 0;
                    break;
                case IR_RET:
                    if (in->a < -1 || in->a >= nv) ok = 0;
                    break;
                case IR_CALL:
                    if (in->arg_count > 0 && in->args) {
                        for (int k = 0; k < in->arg_count; k++)
                            if (in->args[k] < 0 || in->args[k] >= nv) ok = 0;
                    }
                    break;
                case IR_PHI:
                    if (in->arg_count > 0 && in->args) {
                        for (int k = 0; k < in->arg_count; k++)
                            if (in->args[k] < -1 || in->args[k] >= nv) ok = 0;
                    }
                    break;
                default:
                    break;
            }
        }
    }

    /* Every stored predecessor must correspond to one real terminator edge. */
    for (int bi = 0; bi < nb; bi++) {
        const IrBlock *bb = &fn->blocks[bi];
        if (bb->pred_count > 0 && !bb->preds) continue;
        for (int p = 0; p < bb->pred_count; p++) {
            int pred = bb->preds[p];
            if (pred < 0 || pred >= nb) { ok = 0; continue; }
            for (int q = p + 1; q < bb->pred_count; q++)
                if (bb->preds[q] == pred) ok = 0;
            const IrBlock *src = &fn->blocks[pred];
            if (src->count == 0) { ok = 0; continue; }
            const IrInst *term = &src->insts[src->count - 1];
            int has_edge = (term->op == IR_BR && term->a == bi) ||
                           (term->op == IR_CBR &&
                            (term->b == bi || term->imm == bi));
            if (!has_edge) ok = 0;
        }
    }
    for (int bi = 0; bi < nb; bi++) {
        const IrBlock *bb = &fn->blocks[bi];
        if (bb->count == 0) continue;
        const IrInst *term = &bb->insts[bb->count - 1];
        int succs[2] = {-1, -1}, count = 0;
        if (term->op == IR_BR) succs[count++] = term->a;
        else if (term->op == IR_CBR) {
            succs[count++] = term->b;
            succs[count++] = (int)term->imm;
        }
        for (int si = 0; si < count; si++) {
            int succ = succs[si];
            if (succ < 0 || succ >= nb) { ok = 0; continue; }
            int occurrences = 0;
            const IrBlock *succ_bb = &fn->blocks[succ];
            if (succ_bb->pred_count < 0 ||
                (succ_bb->pred_count > 0 && !succ_bb->preds)) {
                ok = 0;
                continue;
            }
            for (int p = 0; p < succ_bb->pred_count; p++)
                if (succ_bb->preds[p] == bi) occurrences++;
            if (occurrences != 1) ok = 0;
        }
    }

    /* Check ordinary SSA uses at their instruction position. */
    for (int bi = 0; bi < nb; bi++) {
        const IrBlock *bb = &fn->blocks[bi];
        for (size_t ii = 0; ii < bb->count; ii++) {
            const IrInst *in = &bb->insts[ii];
            if (in->op == IR_NOP || in->op == IR_PHI) continue;
            int uses[2] = {-1, -1}, use_count = 0;
            if (in->op == IR_COPY || in->op == IR_UNOP ||
                in->op == IR_STORE_VAR || in->op == IR_CBR ||
                in->op == IR_RET) {
                uses[use_count++] = in->a;
            } else if (in->op == IR_BINOP) {
                uses[use_count++] = in->a;
                uses[use_count++] = in->b;
            } else if (in->op == IR_CALL) {
                if (in->arg_count > 0 && !in->args) {
                    ok = 0;
                } else {
                    for (int k = 0; k < in->arg_count; k++) {
                        int reg = in->args[k];
                        if (reg < 0 || reg >= nv || def_block[reg] < 0) {
                            ok = 0;
                        } else if (def_block[reg] == bi) {
                            if (def_pos[reg] >= (int)ii) ok = 0;
                        } else if (!ir_block_dominated_by(fn, bi, def_block[reg])) {
                            ok = 0;
                        }
                    }
                }
            }
            for (int u = 0; u < use_count; u++) {
                int reg = uses[u];
                if (reg < 0) continue;
                if (reg >= nv || def_block[reg] < 0) {
                    ok = 0;
                } else if (def_block[reg] == bi) {
                    if (def_pos[reg] >= (int)ii) ok = 0;
                } else if (!ir_block_dominated_by(fn, bi, def_block[reg])) {
                    ok = 0;
                }
            }

            if (in->op == IR_PHI) continue;
        }
    }

    /* PHI inputs are uses on predecessor edges, not in the PHI block. */
    for (int bi = 0; bi < nb; bi++) {
        const IrBlock *bb = &fn->blocks[bi];
        for (size_t ii = 0; ii < bb->count; ii++) {
            const IrInst *phi = &bb->insts[ii];
            if (phi->op != IR_PHI) continue;
            if (phi->arg_count < 0 || phi->arg_count != bb->pred_count ||
                (phi->arg_count > 0 && (!phi->args || !bb->preds))) {
                ok = 0;
                continue;
            }
            for (int p = 0; p < phi->arg_count; p++) {
                int reg = phi->args[p];
                if (reg == -1) continue; /* Explicit undef input. */
                if (reg < 0 || reg >= nv || def_block[reg] < 0) {
                    ok = 0;
                    continue;
                }
                int pred = bb->preds[p];
                if (def_block[reg] == pred) {
                    if (def_pos[reg] >= (int)fn->blocks[pred].count) ok = 0;
                } else if (!ir_block_dominated_by(fn, pred, def_block[reg])) {
                    ok = 0;
                }
            }
        }
    }

    free(def_pos);
    free(def_block);
    return ok;
}

static void ir_print_func(const IrFunc *fn) {
    size_t live = 0;
    for (size_t bi = 0; bi < fn->block_count; bi++) {
        for (size_t ii = 0; ii < fn->blocks[bi].count; ii++) {
            if (fn->blocks[bi].insts[ii].op != IR_NOP) live++;
        }
    }
    printf("fn @%s  ; blocks=%zu insts=%zu phis=%d folded=%d dce=%d licm=%d cse=%d inline_leaf=%d inline_sites=%d regs=%d spills=%d verify=%s alloc=%s\n",
           fn->name, fn->block_count, live, fn->phis_inserted, fn->folded, fn->dce_removed, fn->licm_hoisted, fn->cse_elim, fn->is_inline_leaf, fn->inline_sites, fn->regs_used, fn->spills, fn->verified ? "ok" : "failed", fn->alloc_verified ? "ok" : "failed");
    for (size_t bi = 0; bi < fn->block_count; bi++) {
        const IrBlock *bb = &fn->blocks[bi];
        printf("  bb%d:  ; idom=bb%d preds=[", bb->id, bb->idom >= 0 ? bb->idom : 0);
        for (int p = 0; p < bb->pred_count; p++) {
            if (p > 0) printf(",");
            printf("bb%d", bb->preds[p]);
        }
        printf("]\n");
        for (size_t ii = 0; ii < bb->count; ii++) {
            const IrInst *in = &bb->insts[ii];
            switch (in->op) {
                case IR_PARAM:
                    printf("    %%v%d = param %lld @%s\n", in->dst, in->imm,
                           in->sym ? in->sym : "?");
                    break;
                case IR_CONST:
                    if (in->sym && strcmp(in->sym, "<f64>") == 0)
                        printf("    %%v%d = fconst 0x%016llx\n", in->dst,
                               (unsigned long long)in->imm);
                    else
                        printf("    %%v%d = const %lld\n", in->dst, in->imm);
                    break;
                case IR_COPY:
                    printf("    %%v%d = copy %%v%d\n", in->dst, in->a);
                    break;
                case IR_LOAD_VAR:
                    printf("    %%v%d = load @%s.%d  ; %s\n", in->dst, in->sym ? in->sym : "?", in->ssa_ver, (fn->vreg_color && in->dst >= 0 && fn->vreg_color[in->dst] >= 0) ? g_phys_regs[fn->vreg_color[in->dst]] : "spill");
                    break;
                case IR_STORE_VAR:
                    printf("    store @%s.%d, %%v%d\n", in->sym ? in->sym : "?", in->ssa_ver, in->a);
                    break;
                case IR_UNOP:
                    printf("    %%v%d = unop %d, %%v%d\n", in->dst, (int)in->tok, in->a);
                    break;
                case IR_BINOP:
                    printf("    %%v%d = %s %%v%d, %%v%d\n", in->dst, binop_name(in->tok), in->a, in->b);
                    break;
                case IR_CALL:
                    printf("    %%v%d = call @%s(", in->dst, in->sym ? in->sym : "?");
                    {
                        int ac = in->arg_count;
                        for (int k = 0; k < ac; k++) {
                            if (k > 0) printf(", ");
                            printf("%%v%d", in->args[k]);
                        }
                    }
                    printf(")\n");
                    break;
                case IR_BR:
                    printf("    br bb%d\n", in->a);
                    break;
                case IR_CBR:
                    printf("    cbr %%v%d, bb%d, bb%lld\n", in->a, in->b, in->imm);
                    break;
                case IR_RET:
                    if (in->a >= 0) printf("    ret %%v%d\n", in->a);
                    else printf("    ret void\n");
                    break;
                case IR_PHI:
                    printf("    %%v%d = phi @%s.%d (", in->dst, in->sym ? in->sym : "?", in->ssa_ver);
                    for (int k = 0; k < in->arg_count && k < bb->pred_count; k++) {
                        if (k) printf(", ");
                        if (in->args[k] >= 0) printf("[bb%d:%%v%d]", bb->preds[k], in->args[k]);
                        else printf("[bb%d:undef]", bb->preds[k]);
                    }
                    printf(")\n");
                    break;
                case IR_NOP:
                    break;
            }
        }
    }
    printf("\n");
}

static int ir_c_scalar_type(const Type *type) {
    return type && (type->kind == TY_I64 || type->kind == TY_BOOL);
}

static int ir_c_valid_ident(const char *name) {
    if (!name || !((*name >= 'A' && *name <= 'Z') ||
                   (*name >= 'a' && *name <= 'z') || *name == '_'))
        return 0;
    for (const char *p = name + 1; *p; p++)
        if (!((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') ||
              (*p >= '0' && *p <= '9') || *p == '_'))
            return 0;
    return 1;
}

static int ir_c_has_declared_call(const Program *prog, const Expr *expr) {
    const char *name = expr->u.call.resolved_name
                           ? expr->u.call.resolved_name
                           : expr->u.call.callee->u.ident.name;
    if (!ir_c_valid_ident(name)) return 0;
    for (size_t i = 0; i < prog->fn_count; i++) {
        const FnDecl *candidate = &prog->fns[i];
        if (!candidate->impl_type && strcmp(candidate->name, name) == 0)
            return 1;
    }
    return 0;
}

static int ir_c_supported_expr(const Program *prog, const Expr *expr) {
    if (!expr) return 1;
    switch (expr->kind) {
        case EXPR_INT:
        case EXPR_BOOL:
            return ir_c_scalar_type(expr->type);
        case EXPR_IDENT:
            return ir_c_scalar_type(expr->type);
        case EXPR_UNARY:
            if (!ir_c_scalar_type(expr->type) ||
                (expr->u.unary.op != TOK_MINUS &&
                 expr->u.unary.op != TOK_BANG &&
                 expr->u.unary.op != TOK_TILDE))
                return 0;
            return ir_c_supported_expr(prog, expr->u.unary.rhs);
        case EXPR_BINARY:
            if (!ir_c_scalar_type(expr->type) ||
                !ir_c_supported_expr(prog, expr->u.binary.lhs) ||
                !ir_c_supported_expr(prog, expr->u.binary.rhs))
                return 0;
            switch (expr->u.binary.op) {
                case TOK_PLUS: case TOK_MINUS: case TOK_STAR:
                case TOK_SLASH: case TOK_PERCENT: case TOK_AMP:
                case TOK_PIPE: case TOK_CARET: case TOK_SHL: case TOK_SHR:
                case TOK_EQEQ: case TOK_NEQ: case TOK_LT: case TOK_LE:
                case TOK_GT: case TOK_GE: case TOK_ANDAND: case TOK_OROR:
                    return 1;
                default:
                    return 0;
            }
        case EXPR_CALL:
            if (!ir_c_scalar_type(expr->type) ||
                !expr->u.call.callee ||
                expr->u.call.callee->kind != EXPR_IDENT ||
                !ir_c_has_declared_call(prog, expr))
                return 0;
            if (expr->u.call.resolved_name &&
                !ir_c_valid_ident(expr->u.call.resolved_name))
                return 0;
            for (size_t i = 0; i < expr->u.call.arg_count; i++)
                if (!ir_c_supported_expr(prog, expr->u.call.args[i])) return 0;
            return 1;
        case EXPR_CAST:
            return expr->u.cast.expr && ir_c_scalar_type(expr->type) &&
                   type_equals(expr->type, expr->u.cast.expr->type) &&
                   ir_c_supported_expr(prog, expr->u.cast.expr);
        case EXPR_ASSIGN:
            if (!expr->u.assign.lhs ||
                expr->u.assign.lhs->kind != EXPR_IDENT ||
                !ir_c_scalar_type(expr->type) ||
                !ir_c_supported_expr(prog, expr->u.assign.rhs))
                return 0;
            return expr->u.assign.op == TOK_EQ ||
                   expr->u.assign.op == TOK_PLUSEQ ||
                   expr->u.assign.op == TOK_MINUSEQ ||
                   expr->u.assign.op == TOK_STAREQ ||
                   expr->u.assign.op == TOK_SLASHEQ;
        default:
            return 0;
    }
}

static int ir_c_supported_stmt(const Program *prog, const Stmt *stmt, const Type *return_type) {
    if (!stmt) return 1;
    switch (stmt->kind) {
        case STMT_BLOCK:
            for (size_t i = 0; i < stmt->u.block.count; i++)
                if (!ir_c_supported_stmt(prog, stmt->u.block.stmts[i], return_type))
                    return 0;
            return 1;
        case STMT_LET:
            return ir_c_scalar_type(stmt->u.let.resolved_type) &&
                   ir_c_supported_expr(prog, stmt->u.let.init);
        case STMT_EXPR:
            return ir_c_supported_expr(prog, stmt->u.expr.expr);
        case STMT_RETURN:
            if (!stmt->u.ret.expr) return return_type && return_type->kind == TY_VOID;
            return ir_c_scalar_type(return_type) &&
                   ir_c_supported_expr(prog, stmt->u.ret.expr);
        case STMT_IF:
            return ir_c_supported_expr(prog, stmt->u.ifs.cond) &&
                   ir_c_supported_stmt(prog, stmt->u.ifs.then_br, return_type) &&
                   ir_c_supported_stmt(prog, stmt->u.ifs.else_br, return_type);
        case STMT_WHILE:
            return ir_c_supported_expr(prog, stmt->u.whiles.cond) &&
                   ir_c_supported_stmt(prog, stmt->u.whiles.body, return_type);
        case STMT_FOR:
            return stmt->u.fors.lo && stmt->u.fors.hi &&
                   stmt->u.fors.lo->type && stmt->u.fors.hi->type &&
                   stmt->u.fors.lo->type->kind == TY_I64 &&
                   stmt->u.fors.hi->type->kind == TY_I64 &&
                   ir_c_supported_expr(prog, stmt->u.fors.lo) &&
                   ir_c_supported_expr(prog, stmt->u.fors.hi) &&
                   ir_c_supported_stmt(prog, stmt->u.fors.body, return_type);
        case STMT_UNSAFE:
            return ir_c_supported_stmt(prog, stmt->u.unsafe_blk.body, return_type);
        default:
            return 0;
    }
}

static int ir_c_add_unique_name(char ***names, size_t *count,
                               size_t *capacity, const char *name) {
    if (!name) return 0;
    for (size_t i = 0; i < *count; i++)
        if (strcmp((*names)[i], name) == 0) return 0;
    if (*count == *capacity) {
        *capacity = *capacity ? *capacity * 2 : 16;
        *names = xrealloc(*names, *capacity * sizeof(**names));
    }
    (*names)[(*count)++] = (char *)name;
    return 1;
}

static int ir_c_collect_names(const Stmt *stmt, char ***names,
                              size_t *count, size_t *capacity) {
    if (!stmt) return 1;
    switch (stmt->kind) {
        case STMT_BLOCK:
            for (size_t i = 0; i < stmt->u.block.count; i++)
                if (!ir_c_collect_names(stmt->u.block.stmts[i], names,
                                        count, capacity)) return 0;
            return 1;
        case STMT_LET:
            return ir_c_add_unique_name(names, count, capacity,
                                        stmt->u.let.name);
        case STMT_IF:
            return ir_c_collect_names(stmt->u.ifs.then_br, names, count, capacity) &&
                   ir_c_collect_names(stmt->u.ifs.else_br, names, count, capacity);
        case STMT_WHILE:
            return ir_c_collect_names(stmt->u.whiles.body, names, count, capacity);
        case STMT_FOR:
            return ir_c_add_unique_name(names, count, capacity, stmt->u.fors.var) &&
                   ir_c_collect_names(stmt->u.fors.body, names, count, capacity);
        case STMT_UNSAFE:
            return ir_c_collect_names(stmt->u.unsafe_blk.body, names,
                                      count, capacity);
        default:
            return 1;
    }
}

static int ir_c_function_supported(const Program *prog, const FnDecl *decl) {
    if (!decl || !decl->body || decl->is_extern || decl->impl_type)
        return 0;
    if ((!ir_c_scalar_type(decl->ret_type)) &&
        (!decl->ret_type || decl->ret_type->kind != TY_VOID))
        return 0;
    for (size_t p = 0; p < decl->param_count; p++)
        if (!ir_c_scalar_type(decl->params[p].resolved_type)) return 0;
    if (!ir_c_supported_stmt(prog, decl->body, decl->ret_type)) return 0;

    char **names = NULL;
    size_t count = 0, capacity = 0;
    int unique = 1;
    for (size_t p = 0; p < decl->param_count; p++)
        if (!ir_c_add_unique_name(&names, &count, &capacity,
                                  decl->params[p].name)) unique = 0;
    if (unique)
        unique = ir_c_collect_names(decl->body, &names, &count, &capacity);
    free(names);
    return unique;
}

static const char *ir_c_binop(TokenKind op) {
    switch (op) {
        case TOK_PLUS: return "+";
        case TOK_MINUS: return "-";
        case TOK_STAR: return "*";
        case TOK_SLASH: return "/";
        case TOK_PERCENT: return "%";
        case TOK_AMP: return "&";
        case TOK_PIPE: return "|";
        case TOK_CARET: return "^";
        case TOK_SHL: return "<<";
        case TOK_SHR: return ">>";
        case TOK_EQEQ: return "==";
        case TOK_NEQ: return "!=";
        case TOK_LT: return "<";
        case TOK_LE: return "<=";
        case TOK_GT: return ">";
        case TOK_GE: return ">=";
        default: return NULL;
    }
}

static void ir_c_emit_phi_edge(FILE *out, const IrFunc *fn,
                               int pred, int succ, const char *indent) {
    const IrBlock *to = &fn->blocks[succ];
    int pred_index = -1;
    for (int p = 0; p < to->pred_count; p++)
        if (to->preds[p] == pred) { pred_index = p; break; }
    if (pred_index < 0) return;

    for (size_t ii = 0; ii < to->count; ii++) {
        const IrInst *phi = &to->insts[ii];
        if (phi->op != IR_PHI) continue;
        int arg = pred_index < phi->arg_count ? phi->args[pred_index] : -1;
        if (arg >= 0)
            fprintf(out, "%sptmp[%d] = v[%d];\n", indent, phi->dst, arg);
        else
            fprintf(out, "%sptmp[%d] = 0;\n", indent, phi->dst);
    }
    for (size_t ii = 0; ii < to->count; ii++) {
        const IrInst *phi = &to->insts[ii];
        if (phi->op == IR_PHI)
            fprintf(out, "%sv[%d] = ptmp[%d];\n", indent, phi->dst, phi->dst);
    }
}

char *ir_codegen_c_body(const Program *prog, const FnDecl *decl) {
    if (!ir_c_function_supported(prog, decl)) return NULL;

    IrFunc fn;
    memset(&fn, 0, sizeof(fn));
    fn.name = decl->name;
    fn.cur_bb = new_bb(&fn);
    for (size_t p = 0; p < decl->param_count; p++) {
        int value = fn.next_vreg++;
        emit_ir(&fn, IR_PARAM, value, -1, -1, (long long)p,
                TOK_EOF, decl->params[p].name);
    }
    lower_stmt(&fn, decl->body);
    ir_pass_const_fold(&fn);
    ir_pass_dce(&fn);
    ir_build_cfg_dom_and_phi(&fn);
    ir_pass_cse(&fn);
    ir_pass_licm(&fn);
    ir_pass_ssa_rename(&fn);
    fn.verified = ir_verify_cfg_ssa(&fn);
    ir_pass_graph_color_regalloc(&fn);
    if (!fn.verified || !fn.alloc_verified) {
        for (size_t bi = 0; bi < fn.block_count; bi++) {
            for (size_t ii = 0; ii < fn.blocks[bi].count; ii++)
                free(fn.blocks[bi].insts[ii].args);
            free(fn.blocks[bi].df);
            free(fn.blocks[bi].preds);
            free(fn.blocks[bi].insts);
        }
        free(fn.vreg_color);
        free(fn.blocks);
        return NULL;
    }

    int nv = fn.next_vreg;
    int supported = 1;
    for (size_t bi = 0; bi < fn.block_count; bi++) {
        const IrBlock *bb = &fn.blocks[bi];
        if (bb->count == 0 ||
            (bb->insts[bb->count - 1].op != IR_BR &&
             bb->insts[bb->count - 1].op != IR_CBR &&
             bb->insts[bb->count - 1].op != IR_RET)) {
            if (decl->ret_type && decl->ret_type->kind != TY_VOID)
                supported = 0;
        }
        for (size_t ii = 0; ii < bb->count; ii++) {
            const IrInst *in = &bb->insts[ii];
            if (in->op == IR_LOAD_VAR || in->op == IR_STORE_VAR ||
                (in->op == IR_CONST && in->sym) ||
                (in->op == IR_CALL && (!ir_c_valid_ident(in->sym) || in->dst < 0)) ||
                (in->op == IR_BINOP && !ir_c_binop(in->tok)) ||
                (in->op == IR_UNOP && in->tok != TOK_MINUS &&
                 in->tok != TOK_BANG && in->tok != TOK_TILDE))
                supported = 0;
        }
    }
    if (!supported) {
        for (size_t bi = 0; bi < fn.block_count; bi++) {
            for (size_t ii = 0; ii < fn.blocks[bi].count; ii++)
                free(fn.blocks[bi].insts[ii].args);
            free(fn.blocks[bi].df);
            free(fn.blocks[bi].preds);
            free(fn.blocks[bi].insts);
        }
        free(fn.vreg_color);
        free(fn.blocks);
        return NULL;
    }

    FILE *out = tmpfile();
    if (!out) supported = 0;
    if (supported) {
        fprintf(out, "{\n    int64_t v[%d] = {0};\n    int64_t ptmp[%d] = {0};\n",
                nv > 0 ? nv : 1, nv > 0 ? nv : 1);
        fputs("    goto bb0;\n", out);
        for (size_t bi = 0; bi < fn.block_count; bi++) {
            const IrBlock *bb = &fn.blocks[bi];
            fprintf(out, "bb%zu: ;\n", bi);
            for (size_t ii = 0; ii < bb->count; ii++) {
                const IrInst *in = &bb->insts[ii];
                switch (in->op) {
                    case IR_PARAM:
                        fprintf(out, "    v[%d] = %s;\n", in->dst, in->sym);
                        break;
                    case IR_CONST:
                        if (in->imm == LLONG_MIN)
                            fprintf(out, "    v[%d] = INT64_MIN;\n", in->dst);
                        else
                            fprintf(out, "    v[%d] = %lldLL;\n", in->dst, in->imm);
                        break;
                    case IR_COPY:
                        fprintf(out, "    v[%d] = v[%d];\n", in->dst, in->a);
                        break;
                    case IR_BINOP:
                        fprintf(out, "    v[%d] = v[%d] %s v[%d];\n",
                                in->dst, in->a, ir_c_binop(in->tok), in->b);
                        break;
                    case IR_UNOP:
                        fprintf(out, "    v[%d] = %s v[%d];\n",
                                in->dst, in->tok == TOK_MINUS ? "-" :
                                         in->tok == TOK_BANG ? "!" : "~",
                                in->a);
                        break;
                    case IR_CALL:
                        fprintf(out, "    v[%d] = %s(", in->dst, in->sym);
                        for (int k = 0; k < in->arg_count; k++) {
                            if (k) fputs(", ", out);
                            fprintf(out, "v[%d]", in->args[k]);
                        }
                        fputs(");\n", out);
                        break;
                    case IR_BR:
                        ir_c_emit_phi_edge(out, &fn, (int)bi, in->a, "    ");
                        fprintf(out, "    goto bb%d;\n", in->a);
                        break;
                    case IR_CBR:
                        fprintf(out, "    if (v[%d] != 0) {\n", in->a);
                        ir_c_emit_phi_edge(out, &fn, (int)bi, in->b, "        ");
                        fprintf(out, "        goto bb%d;\n    } else {\n", in->b);
                        ir_c_emit_phi_edge(out, &fn, (int)bi, (int)in->imm, "        ");
                        fprintf(out, "        goto bb%lld;\n    }\n", in->imm);
                        break;
                    case IR_RET:
                        if (in->a >= 0) fprintf(out, "    return v[%d];\n", in->a);
                        else fputs("    return;\n", out);
                        break;
                    case IR_PHI:
                    case IR_NOP:
                        break;
                    case IR_LOAD_VAR:
                    case IR_STORE_VAR:
                        supported = 0;
                        break;
                }
            }
            if (bb->count == 0 ||
                (bb->insts[bb->count - 1].op != IR_BR &&
                 bb->insts[bb->count - 1].op != IR_CBR &&
                 bb->insts[bb->count - 1].op != IR_RET)) {
                if (decl->ret_type && decl->ret_type->kind == TY_VOID)
                    fputs("    return;\n", out);
                else
                    fputs("    return 0;\n", out);
            }
        }
        fputs("}\n", out);
        fflush(out);
    }

    char *body = NULL;
    if (supported) {
        if (fseek(out, 0, SEEK_END) == 0) {
            long size = ftell(out);
            if (size >= 0 && fseek(out, 0, SEEK_SET) == 0) {
                body = xmalloc((size_t)size + 1);
                size_t got = fread(body, 1, (size_t)size, out);
                body[got] = '\0';
                if (got != (size_t)size) { free(body); body = NULL; }
            }
        }
    }
    if (out) fclose(out);

    for (size_t bi = 0; bi < fn.block_count; bi++) {
        for (size_t ii = 0; ii < fn.blocks[bi].count; ii++)
            free(fn.blocks[bi].insts[ii].args);
        free(fn.blocks[bi].df);
        free(fn.blocks[bi].preds);
        free(fn.blocks[bi].insts);
    }
    free(fn.vreg_color);
    free(fn.blocks);
    return body;
}

static const char *ir_x86_callee_regs[5] = {
    "rbx", "r12", "r13", "r14", "r15"
};

static int ir_x86_spill_offset(int save_count, int reg) {
    return (save_count + reg + 1) * 8;
}

static int ir_x86_tmp_offset(int save_count, int nv, int reg) {
    return (save_count + nv + reg + 1) * 8;
}

static int ir_x86_emit_load_to(FILE *out, const IrFunc *fn, int reg,
                               int save_count, const char *target) {
    if (reg < 0 || reg >= fn->next_vreg || !fn->vreg_color) return 0;
    int color = fn->vreg_color[reg];
    if (color >= 0 && color < 5) {
        fprintf(out, "    mov %s, %s\n", target, ir_x86_callee_regs[color]);
        return 1;
    }
    if (color == -2) {
        fprintf(out, "    mov %s, QWORD PTR [rbp - %d]\n",
                target, ir_x86_spill_offset(save_count, reg));
        return 1;
    }
    return 0;
}

static int ir_x86_emit_store_rax(FILE *out, const IrFunc *fn, int reg,
                                 int save_count) {
    if (reg < 0 || reg >= fn->next_vreg || !fn->vreg_color) return 0;
    int color = fn->vreg_color[reg];
    if (color >= 0 && color < 5) {
        fprintf(out, "    mov %s, rax\n", ir_x86_callee_regs[color]);
        return 1;
    }
    if (color == -2) {
        fprintf(out, "    mov QWORD PTR [rbp - %d], rax\n",
                ir_x86_spill_offset(save_count, reg));
        return 1;
    }
    return color == -1; /* A dead result needs no storage. */
}

static int ir_x86_emit_phi_edge(FILE *out, const IrFunc *fn,
                                int nv, int save_count, int pred, int succ) {
    const IrBlock *to = &fn->blocks[succ];
    int pred_index = -1;
    for (int p = 0; p < to->pred_count; p++)
        if (to->preds[p] == pred) { pred_index = p; break; }
    if (pred_index < 0) return 0;

    for (size_t ii = 0; ii < to->count; ii++) {
        const IrInst *phi = &to->insts[ii];
        if (phi->op != IR_PHI || phi->dst < 0 ||
            phi->dst >= fn->next_vreg || !fn->vreg_color)
            continue;
        if (fn->vreg_color[phi->dst] == -1) continue;
        int arg = pred_index < phi->arg_count ? phi->args[pred_index] : -1;
        int tmp_off = ir_x86_tmp_offset(save_count, nv, phi->dst);
        if (arg >= 0) {
            if (!ir_x86_emit_load_to(out, fn, arg, save_count, "rax")) return 0;
            fprintf(out, "    mov QWORD PTR [rbp - %d], rax\n", tmp_off);
        } else {
            fprintf(out, "    mov QWORD PTR [rbp - %d], 0\n", tmp_off);
        }
    }
    for (size_t ii = 0; ii < to->count; ii++) {
        const IrInst *phi = &to->insts[ii];
        if (phi->op != IR_PHI || phi->dst < 0 ||
            phi->dst >= fn->next_vreg || !fn->vreg_color ||
            fn->vreg_color[phi->dst] == -1)
            continue;
        int tmp_off = ir_x86_tmp_offset(save_count, nv, phi->dst);
        fprintf(out, "    mov rax, QWORD PTR [rbp - %d]\n", tmp_off);
        if (!ir_x86_emit_store_rax(out, fn, phi->dst, save_count)) return 0;
    }
    return 1;
}

static void ir_x86_emit_epilogue(FILE *out, int save_count) {
    for (int c = 0; c < save_count && c < 5; c++)
        fprintf(out, "    mov %s, QWORD PTR [rbp - %d]\n",
                ir_x86_callee_regs[c], (c + 1) * 8);
    fputs("    mov rsp, rbp\n    pop rbp\n    ret\n", out);
}

char *ir_codegen_x86_64_function(const Program *prog, const FnDecl *decl,
                                 const char *fname) {
    if (!ir_c_function_supported(prog, decl) ||
        !ir_c_valid_ident(fname) || decl->param_count > 6)
        return NULL;

    IrFunc fn;
    memset(&fn, 0, sizeof(fn));
    fn.name = decl->name;
    fn.cur_bb = new_bb(&fn);
    for (size_t p = 0; p < decl->param_count; p++) {
        int value = fn.next_vreg++;
        emit_ir(&fn, IR_PARAM, value, -1, -1, (long long)p,
                TOK_EOF, decl->params[p].name);
    }
    lower_stmt(&fn, decl->body);
    ir_pass_const_fold(&fn);
    ir_pass_dce(&fn);
    ir_build_cfg_dom_and_phi(&fn);
    ir_pass_cse(&fn);
    ir_pass_licm(&fn);
    ir_pass_ssa_rename(&fn);
    fn.verified = ir_verify_cfg_ssa(&fn);
    ir_pass_graph_color_regalloc(&fn);

    int nv = fn.next_vreg;
    int save_count = fn.regs_used;
    int supported = fn.verified && fn.alloc_verified &&
                    save_count >= 0 && save_count <= 5;
    const char *require_spill = getenv("WORST_SSA_X86_REQUIRE_SPILL");
    if (require_spill && strcmp(require_spill, decl->name) == 0 &&
        fn.spills == 0)
        supported = 0;
    for (size_t bi = 0; bi < fn.block_count; bi++) {
        const IrBlock *bb = &fn.blocks[bi];
        if (bb->count == 0 ||
            (bb->insts[bb->count - 1].op != IR_BR &&
             bb->insts[bb->count - 1].op != IR_CBR &&
             bb->insts[bb->count - 1].op != IR_RET)) {
            if (!decl->ret_type || decl->ret_type->kind != TY_VOID)
                supported = 0;
        }
        for (size_t ii = 0; ii < bb->count; ii++) {
            const IrInst *in = &bb->insts[ii];
            if (in->op == IR_LOAD_VAR || in->op == IR_STORE_VAR ||
                (in->op == IR_CONST && in->sym) ||
                (in->op == IR_CALL &&
                 (!ir_c_valid_ident(in->sym) || in->dst < 0 ||
                  in->arg_count > 6 ||
                  (in->sym && strcmp(in->sym, decl->name) == 0))) ||
                (in->op == IR_BINOP && !ir_c_binop(in->tok)) ||
                (in->op == IR_UNOP && in->tok != TOK_MINUS &&
                 in->tok != TOK_BANG && in->tok != TOK_TILDE))
                supported = 0;
        }
    }

    FILE *out = supported ? tmpfile() : NULL;
    if (!out) supported = 0;
    if (supported) {
        size_t raw_frame = ((size_t)save_count + 2u * (size_t)(nv > 0 ? nv : 1) + 1u) * 8u;
        size_t frame_size = (raw_frame + 15u) & ~(size_t)15u;
        static const char *arg_regs[6] = {
            "rdi", "rsi", "rdx", "rcx", "r8", "r9"
        };
        static const char *arg_bytes[6] = {
            "dil", "sil", "dl", "cl", "r8b", "r9b"
        };

        fprintf(out, ".globl %s\n.type %s, @function\n%s:\n",
                fname, fname, fname);
        fprintf(out, "    push rbp\n    mov rbp, rsp\n    sub rsp, %zu\n",
                frame_size);
        for (int c = 0; c < save_count; c++)
            fprintf(out, "    mov QWORD PTR [rbp - %d], %s\n",
                    (c + 1) * 8, ir_x86_callee_regs[c]);

        for (size_t p = 0; p < decl->param_count; p++) {
            if (decl->params[p].resolved_type &&
                decl->params[p].resolved_type->kind == TY_BOOL)
                fprintf(out, "    movzx eax, %s\n", arg_bytes[p]);
            else
                fprintf(out, "    mov rax, %s\n", arg_regs[p]);
            if (!ir_x86_emit_store_rax(out, &fn, (int)p, save_count))
                supported = 0;
        }
        fprintf(out, "    jmp .Lssa_%s_bb0\n", fname);

        for (size_t bi = 0; bi < fn.block_count; bi++) {
            const IrBlock *bb = &fn.blocks[bi];
            fprintf(out, ".Lssa_%s_bb%zu:\n", fname, bi);
            for (size_t ii = 0; ii < bb->count; ii++) {
                const IrInst *in = &bb->insts[ii];
                switch (in->op) {
                    case IR_PARAM:
                        break;
                    case IR_CONST:
                        if (fn.vreg_color && in->dst >= 0 &&
                            fn.vreg_color[in->dst] != -1) {
                            fprintf(out, "    movabs rax, 0x%016llx\n",
                                    (unsigned long long)in->imm);
                            if (!ir_x86_emit_store_rax(out, &fn, in->dst, save_count))
                                supported = 0;
                        }
                        break;
                    case IR_COPY:
                        if (fn.vreg_color && in->dst >= 0 &&
                            fn.vreg_color[in->dst] != -1) {
                            if (!ir_x86_emit_load_to(out, &fn, in->a,
                                                     save_count, "rax") ||
                                !ir_x86_emit_store_rax(out, &fn, in->dst, save_count))
                                supported = 0;
                        }
                        break;
                    case IR_BINOP:
                        if (fn.vreg_color && in->dst >= 0 &&
                            fn.vreg_color[in->dst] != -1) {
                            if (!ir_x86_emit_load_to(out, &fn, in->a,
                                                     save_count, "rax") ||
                                !ir_x86_emit_load_to(out, &fn, in->b,
                                                     save_count, "rcx")) {
                                supported = 0;
                                break;
                            }
                            switch (in->tok) {
                                case TOK_PLUS: fputs("    add rax, rcx\n", out); break;
                                case TOK_MINUS: fputs("    sub rax, rcx\n", out); break;
                                case TOK_STAR: fputs("    imul rax, rcx\n", out); break;
                                case TOK_SLASH:
                                    fputs("    cqo\n    idiv rcx\n", out);
                                    break;
                                case TOK_PERCENT:
                                    fputs("    cqo\n    idiv rcx\n    mov rax, rdx\n", out);
                                    break;
                                case TOK_AMP: fputs("    and rax, rcx\n", out); break;
                                case TOK_PIPE: fputs("    or rax, rcx\n", out); break;
                                case TOK_CARET: fputs("    xor rax, rcx\n", out); break;
                                case TOK_SHL: fputs("    sal rax, cl\n", out); break;
                                case TOK_SHR: fputs("    sar rax, cl\n", out); break;
                                case TOK_EQEQ:
                                case TOK_NEQ:
                                case TOK_LT:
                                case TOK_LE:
                                case TOK_GT:
                                case TOK_GE: {
                                    const char *cc = in->tok == TOK_EQEQ ? "sete" :
                                                     in->tok == TOK_NEQ ? "setne" :
                                                     in->tok == TOK_LT ? "setl" :
                                                     in->tok == TOK_LE ? "setle" :
                                                     in->tok == TOK_GT ? "setg" : "setge";
                                    fputs("    cmp rax, rcx\n", out);
                                    fprintf(out, "    %s al\n    movzx rax, al\n", cc);
                                    break;
                                }
                                default:
                                    supported = 0;
                                    break;
                            }
                            if (!ir_x86_emit_store_rax(out, &fn, in->dst, save_count))
                                supported = 0;
                        }
                        break;
                    case IR_UNOP:
                        if (fn.vreg_color && in->dst >= 0 &&
                            fn.vreg_color[in->dst] != -1) {
                            if (!ir_x86_emit_load_to(out, &fn, in->a,
                                                     save_count, "rax")) {
                                supported = 0;
                                break;
                            }
                            if (in->tok == TOK_MINUS) fputs("    neg rax\n", out);
                            else if (in->tok == TOK_TILDE) fputs("    not rax\n", out);
                            else fputs("    test rax, rax\n    sete al\n    movzx rax, al\n", out);
                            if (!ir_x86_emit_store_rax(out, &fn, in->dst, save_count))
                                supported = 0;
                        }
                        break;
                    case IR_CALL:
                        for (int k = 0; k < in->arg_count; k++) {
                            if (!ir_x86_emit_load_to(out, &fn, in->args[k],
                                                     save_count, "rax")) {
                                supported = 0;
                                break;
                            }
                            fprintf(out, "    mov %s, rax\n", arg_regs[k]);
                        }
                        fprintf(out, "    call %s\n", in->sym);
                        if (!ir_x86_emit_store_rax(out, &fn, in->dst, save_count))
                            supported = 0;
                        break;
                    case IR_BR:
                        if (!ir_x86_emit_phi_edge(out, &fn, nv, save_count,
                                                  (int)bi, in->a))
                            supported = 0;
                        fprintf(out, "    jmp .Lssa_%s_bb%d\n", fname, in->a);
                        break;
                    case IR_CBR:
                        if (!ir_x86_emit_load_to(out, &fn, in->a,
                                                 save_count, "rax")) {
                            supported = 0;
                            break;
                        }
                        fputs("    test rax, rax\n", out);
                        fprintf(out, "    jne .Lssa_%s_true_%zu\n", fname, bi);
                        if (!ir_x86_emit_phi_edge(out, &fn, nv, save_count,
                                                  (int)bi, (int)in->imm))
                            supported = 0;
                        fprintf(out, "    jmp .Lssa_%s_bb%lld\n", fname, in->imm);
                        fprintf(out, ".Lssa_%s_true_%zu:\n", fname, bi);
                        if (!ir_x86_emit_phi_edge(out, &fn, nv, save_count,
                                                  (int)bi, in->b))
                            supported = 0;
                        fprintf(out, "    jmp .Lssa_%s_bb%d\n", fname, in->b);
                        break;
                    case IR_RET:
                        if (in->a >= 0) {
                            if (!ir_x86_emit_load_to(out, &fn, in->a,
                                                     save_count, "rax"))
                                supported = 0;
                        } else {
                            fputs("    xor eax, eax\n", out);
                        }
                        ir_x86_emit_epilogue(out, save_count);
                        break;
                    case IR_PHI:
                    case IR_NOP:
                        break;
                    case IR_LOAD_VAR:
                    case IR_STORE_VAR:
                        supported = 0;
                        break;
                }
            }
            if (bb->count == 0 ||
                (bb->insts[bb->count - 1].op != IR_BR &&
                 bb->insts[bb->count - 1].op != IR_CBR &&
                 bb->insts[bb->count - 1].op != IR_RET)) {
                if (decl->ret_type && decl->ret_type->kind == TY_VOID) {
                    fputs("    xor eax, eax\n", out);
                    ir_x86_emit_epilogue(out, save_count);
                } else {
                    supported = 0;
                }
            }
        }
        fprintf(out, ".size %s, .-%s\n", fname, fname);
        fflush(out);
    }

    char *result = NULL;
    if (supported) {
        if (fseek(out, 0, SEEK_END) == 0) {
            long size = ftell(out);
            if (size >= 0 && fseek(out, 0, SEEK_SET) == 0) {
                result = xmalloc((size_t)size + 1);
                size_t got = fread(result, 1, (size_t)size, out);
                result[got] = '\0';
                if (got != (size_t)size) { free(result); result = NULL; }
            }
        }
    }
    if (out) fclose(out);

    for (size_t bi = 0; bi < fn.block_count; bi++) {
        for (size_t ii = 0; ii < fn.blocks[bi].count; ii++)
            free(fn.blocks[bi].insts[ii].args);
        free(fn.blocks[bi].df);
        free(fn.blocks[bi].preds);
        free(fn.blocks[bi].insts);
    }
    free(fn.vreg_color);
    free(fn.blocks);
    return result;
}

int ir_dump_program(const Program *prog) {
    int all_verified = 1;
    const char *leaf_names[64];
    int leaf_count = 0;
    for (size_t i = 0; i < prog->fn_count; i++) {
        const FnDecl *d = &prog->fns[i];
        if (d->is_extern || !d->body) continue;
        IrFunc fn;
        memset(&fn, 0, sizeof(fn));
        fn.name = d->name;
        fn.cur_bb = new_bb(&fn);
        for (size_t p = 0; p < d->param_count; p++) {
            int value = fn.next_vreg++;
            emit_ir(&fn, IR_PARAM, value, -1, -1, (long long)p,
                    TOK_EOF, d->params[p].name);
        }
        lower_stmt(&fn, d->body);
        ir_pass_const_fold(&fn);
        ir_pass_dce(&fn);
        ir_build_cfg_dom_and_phi(&fn);
        ir_pass_cse(&fn);
        ir_pass_licm(&fn);
        ir_pass_inline_analysis(&fn);
        if (fn.is_inline_leaf && leaf_count < 64) {
            leaf_names[leaf_count++] = d->name;
        }
        ir_mark_inline_sites(&fn, leaf_names, leaf_count);
        ir_pass_ssa_rename(&fn);
        fn.verified = ir_verify_cfg_ssa(&fn);
        if (!fn.verified)
            fprintf(stderr, "worst: IR verifier failed in function %s\n", fn.name);
        ir_pass_graph_color_regalloc(&fn);
        if (!fn.verified || !fn.alloc_verified) all_verified = 0;
        ir_print_func(&fn);
        free(fn.vreg_color);
        for (size_t bi = 0; bi < fn.block_count; bi++) {
            for (size_t ii = 0; ii < fn.blocks[bi].count; ii++)
                free(fn.blocks[bi].insts[ii].args);
            free(fn.blocks[bi].df);
            free(fn.blocks[bi].preds);
            free(fn.blocks[bi].insts);
        }
        free(fn.blocks);
    }
    return all_verified;
}
static void ir_pass_cse(IrFunc *fn) {
    for (size_t bi = 0; bi < fn->block_count; bi++) {
        IrBlock *bb = &fn->blocks[bi];
        for (size_t i = 0; i < bb->count; i++) {
            IrInst *cur = &bb->insts[i];
            if (cur->op != IR_BINOP || cur->dst < 0) continue;
            for (size_t j = 0; j < i; j++) {
                const IrInst *prev = &bb->insts[j];
                if (prev->op == IR_BINOP && prev->dst >= 0 &&
                    prev->tok == cur->tok && prev->a == cur->a && prev->b == cur->b) {
                    cur->op = IR_COPY;
                    cur->a = prev->dst;
                    cur->b = -1;
                    fn->cse_elim++;
                    break;
                }
            }
        }
    }
}

/* Return true when candidate is dominated by dom in the computed CFG tree. */
static int ir_block_dominated_by(const IrFunc *fn, int candidate, int dom) {
    int current = candidate;
    int guard = 0;
    while (current >= 0 && current < (int)fn->block_count && guard++ <= (int)fn->block_count) {
        if (current == dom) return 1;
        int parent = fn->blocks[current].idom;
        if (parent == current || parent < 0) break;
        current = parent;
    }
    return 0;
}

/* Pass 2b: Conservative LICM for single-latch natural loops. */
static void ir_pass_licm(IrFunc *fn) {
    int nb = (int)fn->block_count;
    for (int bi = 1; bi < nb; bi++) {
        IrBlock *latch = &fn->blocks[bi];
        if (latch->count == 0) continue;

        IrInst *backedge = &latch->insts[latch->count - 1];
        if (backedge->op != IR_BR || backedge->a < 0 || backedge->a >= nb)
            continue;

        int header_id = backedge->a;
        if (!ir_block_dominated_by(fn, bi, header_id))
            continue;

        IrBlock *header = &fn->blocks[header_id];
        int preheader_id = -1;
        int latch_count = 0;
        int valid = 1;

        /*
         * Classify predecessors by dominance, not block-number ordering.
         * A natural-loop backedge comes from a block dominated by its header;
         * the preheader is the unique predecessor not dominated by the header.
         * Multiple latches are conservatively skipped until we can combine
         * their invariant candidates safely.
         */
        for (int p = 0; p < header->pred_count; p++) {
            int pred_id = header->preds[p];
            if (ir_block_dominated_by(fn, pred_id, header_id)) {
                latch_count++;
                if (pred_id != bi) valid = 0;
            } else {
                if (preheader_id >= 0) valid = 0;
                preheader_id = pred_id;
            }
        }
        if (!valid || latch_count != 1 || preheader_id < 0)
            continue;

        IrBlock *preheader = &fn->blocks[preheader_id];
        if (preheader->count == 0) continue;
        IrInst *preheader_term = &preheader->insts[preheader->count - 1];
        if (preheader_term->op != IR_BR || preheader_term->a != header_id)
            continue;

        size_t ins_pos = preheader->count - 1;
        for (size_t ii = 0; ii < latch->count; ii++) {
            IrInst *in = &latch->insts[ii];
            if (in->op != IR_CONST || in->dst < 0 || in->sym)
                continue;
            if (preheader->count == preheader->cap) {
                preheader->cap = preheader->cap ? preheader->cap * 2 : 16;
                preheader->insts = xrealloc(preheader->insts,
                                            preheader->cap * sizeof(IrInst));
            }
            memmove(&preheader->insts[ins_pos + 1],
                    &preheader->insts[ins_pos],
                    (preheader->count - ins_pos) * sizeof(IrInst));
            preheader->insts[ins_pos] = *in;
            preheader->count++;
            ins_pos++;
            in->args = NULL; /* ownership moved with the instruction */
            in->arg_count = 0;
            in->op = IR_NOP;
            fn->licm_hoisted++;
        }
    }
}

/* Pass 2d: Small-Leaf Function Inlining Candidate Analysis */
static void ir_pass_inline_analysis(IrFunc *fn) {
    int has_call = 0;
    size_t live = 0;
    for (size_t bi = 0; bi < fn->block_count; bi++) {
        IrBlock *bb = &fn->blocks[bi];
        for (size_t ii = 0; ii < bb->count; ii++) {
            IrInst *in = &bb->insts[ii];
            if (in->op == IR_NOP) continue;
            live++;
            if (in->op == IR_CALL) has_call = 1;
        }
    }
    fn->is_inline_leaf = (fn->block_count == 1 && !has_call && live <= 12) ? 1 : 0;
}

static void ir_mark_inline_sites(IrFunc *fn, const char **leaf_names, int leaf_count) {
    for (size_t bi = 0; bi < fn->block_count; bi++) {
        IrBlock *bb = &fn->blocks[bi];
        for (size_t ii = 0; ii < bb->count; ii++) {
            IrInst *in = &bb->insts[ii];
            if (in->op == IR_CALL && in->sym) {
                for (int k = 0; k < leaf_count; k++) {
                    if (strcmp(in->sym, leaf_names[k]) == 0) {
                        fn->inline_sites++;
                        break;
                    }
                }
            }
        }
    }
}

static int ir_verify_cfg_ssa(const IrFunc *fn) {
    int ok = 1;
    if (!fn || fn->next_vreg < 0 || fn->block_count == 0 ||
        fn->block_count > (size_t)INT_MAX || !fn->blocks ||
        fn->block_count > fn->block_cap)
        return 0;

    /* Validate container invariants before any verifier traversal or allocation. */
    for (size_t bi = 0; bi < fn->block_count; bi++) {
        const IrBlock *bb = &fn->blocks[bi];
        if (bb->count > bb->cap || (bb->count > 0 && !bb->insts) ||
            bb->pred_count < 0 || bb->pred_count > bb->pred_cap ||
            (bb->pred_count > 0 && !bb->preds))
            return 0;
        for (size_t ii = 0; ii < bb->count; ii++) {
            const IrInst *in = &bb->insts[ii];
            if (in->op < IR_CONST || in->op > IR_NOP)
                return 0;
            if ((in->op == IR_CALL || in->op == IR_PHI) &&
                (in->arg_count < 0 ||
                 (in->arg_count > 0 && !in->args)))
                return 0;
        }
    }

    int nv = fn->next_vreg;
    int nb = (int)fn->block_count;
    if ((size_t)nv > SIZE_MAX / sizeof(int) || fn->blocks[0].idom != 0)
        return 0;

    int *def_block = xmalloc((size_t)(nv ? nv : 1) * sizeof(int));
    int *def_pos = xmalloc((size_t)(nv ? nv : 1) * sizeof(int));
    for (int r = 0; r < nv; r++) {
        def_block[r] = -1;
        def_pos[r] = -1;
    }

    /* Collect unique SSA definitions and validate block terminators. */
    for (int bi = 0; bi < nb; bi++) {
        const IrBlock *bb = &fn->blocks[bi];
        if (bb->id != bi || bb->pred_count < 0 ||
            (bb->pred_count > 0 && !bb->preds)) ok = 0;
        int seen_non_phi = 0;
        for (size_t ii = 0; ii < bb->count; ii++) {
            const IrInst *in = &bb->insts[ii];
            if (in->op == IR_NOP) continue;
            if (in->op == IR_PHI) {
                if (seen_non_phi) ok = 0;
            } else if (in->op != IR_NOP) {
                seen_non_phi = 1;
            }
            if (in->op == IR_BR || in->op == IR_CBR || in->op == IR_RET) {
                if (ii + 1 != bb->count) ok = 0;
                if (in->op == IR_BR && (in->a < 0 || in->a >= nb)) ok = 0;
                if (in->op == IR_CBR &&
                    (in->b < 0 || in->b >= nb || in->imm < 0 || in->imm >= nb))
                    ok = 0;
            }
            /* Definitions must have a destination; side-effect/control ops must not. */
            switch (in->op) {
                case IR_CONST:
                case IR_PARAM:
                case IR_COPY:
                case IR_BINOP:
                case IR_UNOP:
                case IR_CALL:
                case IR_LOAD_VAR:
                case IR_PHI:
                    if (in->dst < 0) ok = 0;
                    break;
                case IR_STORE_VAR:
                case IR_BR:
                case IR_CBR:
                case IR_RET:
                    if (in->dst != -1) ok = 0;
                    break;
                case IR_NOP:
                    break;
            }
            if (in->dst < -1) ok = 0;
            if (in->dst >= 0) {
                if (in->dst >= nv || def_block[in->dst] >= 0) {
                    ok = 0;
                } else {
                    def_block[in->dst] = bi;
                    def_pos[in->dst] = (int)ii;
                }
            }
            if (in->op == IR_CALL &&
                (in->arg_count < 0 || (in->arg_count > 0 && !in->args)))
                ok = 0;
            if (in->op == IR_PHI &&
                (in->arg_count != bb->pred_count ||
                 (in->arg_count > 0 && (!in->args || !bb->preds))))
                ok = 0;

            /* Reject missing or out-of-range operands before dominance checks. */
            switch (in->op) {
                case IR_COPY:
                case IR_UNOP:
                case IR_STORE_VAR:
                case IR_CBR:
                    if (in->a < 0 || in->a >= nv) ok = 0;
                    break;
                case IR_BINOP:
                    if (in->a < 0 || in->a >= nv ||
                        in->b < 0 || in->b >= nv) ok = 0;
                    break;
                case IR_RET:
                    if (in->a < -1 || in->a >= nv) ok = 0;
                    break;
                case IR_CALL:
                    if (in->arg_count > 0 && in->args) {
                        for (int k = 0; k < in->arg_count; k++)
                            if (in->args[k] < 0 || in->args[k] >= nv) ok = 0;
                    }
                    break;
                case IR_PHI:
                    if (in->arg_count > 0 && in->args) {
                        for (int k = 0; k < in->arg_count; k++)
                            if (in->args[k] < -1 || in->args[k] >= nv) ok = 0;
                    }
                    break;
                default:
                    break;
            }
        }
    }

    /* Every stored predecessor must correspond to one real terminator edge. */
    for (int bi = 0; bi < nb; bi++) {
        const IrBlock *bb = &fn->blocks[bi];
        if (bb->pred_count > 0 && !bb->preds) continue;
        for (int p = 0; p < bb->pred_count; p++) {
            int pred = bb->preds[p];
            if (pred < 0 || pred >= nb) { ok = 0; continue; }
            for (int q = p + 1; q < bb->pred_count; q++)
                if (bb->preds[q] == pred) ok = 0;
            const IrBlock *src = &fn->blocks[pred];
            if (src->count == 0) { ok = 0; continue; }
            const IrInst *term = &src->insts[src->count - 1];
            int has_edge = (term->op == IR_BR && term->a == bi) ||
                           (term->op == IR_CBR &&
                            (term->b == bi || term->imm == bi));
            if (!has_edge) ok = 0;
        }
    }
    for (int bi = 0; bi < nb; bi++) {
        const IrBlock *bb = &fn->blocks[bi];
        if (bb->count == 0) continue;
        const IrInst *term = &bb->insts[bb->count - 1];
        int succs[2] = {-1, -1}, count = 0;
        if (term->op == IR_BR) succs[count++] = term->a;
        else if (term->op == IR_CBR) {
            succs[count++] = term->b;
            succs[count++] = (int)term->imm;
        }
        for (int si = 0; si < count; si++) {
            int succ = succs[si];
            if (succ < 0 || succ >= nb) { ok = 0; continue; }
            int occurrences = 0;
            const IrBlock *succ_bb = &fn->blocks[succ];
            if (succ_bb->pred_count < 0 ||
                (succ_bb->pred_count > 0 && !succ_bb->preds)) {
                ok = 0;
                continue;
            }
            for (int p = 0; p < succ_bb->pred_count; p++)
                if (succ_bb->preds[p] == bi) occurrences++;
            if (occurrences != 1) ok = 0;
        }
    }

    /* Check ordinary SSA uses at their instruction position. */
    for (int bi = 0; bi < nb; bi++) {
        const IrBlock *bb = &fn->blocks[bi];
        for (size_t ii = 0; ii < bb->count; ii++) {
            const IrInst *in = &bb->insts[ii];
            if (in->op == IR_NOP || in->op == IR_PHI) continue;
            int uses[2] = {-1, -1}, use_count = 0;
            if (in->op == IR_COPY || in->op == IR_UNOP ||
                in->op == IR_STORE_VAR || in->op == IR_CBR ||
                in->op == IR_RET) {
                uses[use_count++] = in->a;
            } else if (in->op == IR_BINOP) {
                uses[use_count++] = in->a;
                uses[use_count++] = in->b;
            } else if (in->op == IR_CALL) {
                if (in->arg_count > 0 && !in->args) {
                    ok = 0;
                } else {
                    for (int k = 0; k < in->arg_count; k++) {
                        int reg = in->args[k];
                        if (reg < 0 || reg >= nv || def_block[reg] < 0) {
                            ok = 0;
                        } else if (def_block[reg] == bi) {
                            if (def_pos[reg] >= (int)ii) ok = 0;
                        } else if (!ir_block_dominated_by(fn, bi, def_block[reg])) {
                            ok = 0;
                        }
                    }
                }
            }
            for (int u = 0; u < use_count; u++) {
                int reg = uses[u];
                if (reg < 0) continue;
                if (reg >= nv || def_block[reg] < 0) {
                    ok = 0;
                } else if (def_block[reg] == bi) {
                    if (def_pos[reg] >= (int)ii) ok = 0;
                } else if (!ir_block_dominated_by(fn, bi, def_block[reg])) {
                    ok = 0;
                }
            }

            if (in->op == IR_PHI) continue;
        }
    }

    /* PHI inputs are uses on predecessor edges, not in the PHI block. */
    for (int bi = 0; bi < nb; bi++) {
        const IrBlock *bb = &fn->blocks[bi];
        for (size_t ii = 0; ii < bb->count; ii++) {
            const IrInst *phi = &bb->insts[ii];
            if (phi->op != IR_PHI) continue;
            if (phi->arg_count < 0 || phi->arg_count != bb->pred_count ||
                (phi->arg_count > 0 && (!phi->args || !bb->preds))) {
                ok = 0;
                continue;
            }
            for (int p = 0; p < phi->arg_count; p++) {
                int reg = phi->args[p];
                if (reg == -1) continue; /* Explicit undef input. */
                if (reg < 0 || reg >= nv || def_block[reg] < 0) {
                    ok = 0;
                    continue;
                }
                int pred = bb->preds[p];
                if (def_block[reg] == pred) {
                    if (def_pos[reg] >= (int)fn->blocks[pred].count) ok = 0;
                } else if (!ir_block_dominated_by(fn, pred, def_block[reg])) {
                    ok = 0;
                }
            }
        }
    }

    free(def_pos);
    free(def_block);
    return ok;
}

static void ir_print_func(const IrFunc *fn) {
    size_t live = 0;
    for (size_t bi = 0; bi < fn->block_count; bi++) {
        for (size_t ii = 0; ii < fn->blocks[bi].count; ii++) {
            if (fn->blocks[bi].insts[ii].op != IR_NOP) live++;
        }
    }
    printf("fn @%s  ; blocks=%zu insts=%zu phis=%d folded=%d dce=%d licm=%d cse=%d inline_leaf=%d inline_sites=%d regs=%d spills=%d verify=%s alloc=%s\n",
           fn->name, fn->block_count, live, fn->phis_inserted, fn->folded, fn->dce_removed, fn->licm_hoisted, fn->cse_elim, fn->is_inline_leaf, fn->inline_sites, fn->regs_used, fn->spills, fn->verified ? "ok" : "failed", fn->alloc_verified ? "ok" : "failed");
    for (size_t bi = 0; bi < fn->block_count; bi++) {
        const IrBlock *bb = &fn->blocks[bi];
        printf("  bb%d:  ; idom=bb%d preds=[", bb->id, bb->idom >= 0 ? bb->idom : 0);
        for (int p = 0; p < bb->pred_count; p++) {
            if (p > 0) printf(",");
            printf("bb%d", bb->preds[p]);
        }
        printf("]\n");
        for (size_t ii = 0; ii < bb->count; ii++) {
            const IrInst *in = &bb->insts[ii];
            switch (in->op) {
                case IR_PARAM:
                    printf("    %%v%d = param %lld @%s\n", in->dst, in->imm,
                           in->sym ? in->sym : "?");
                    break;
                case IR_CONST:
                    if (in->sym && strcmp(in->sym, "<f64>") == 0)
                        printf("    %%v%d = fconst 0x%016llx\n", in->dst,
                               (unsigned long long)in->imm);
                    else
                        printf("    %%v%d = const %lld\n", in->dst, in->imm);
                    break;
                case IR_COPY:
                    printf("    %%v%d = copy %%v%d\n", in->dst, in->a);
                    break;
                case IR_LOAD_VAR:
                    printf("    %%v%d = load @%s.%d  ; %s\n", in->dst, in->sym ? in->sym : "?", in->ssa_ver, (fn->vreg_color && in->dst >= 0 && fn->vreg_color[in->dst] >= 0) ? g_phys_regs[fn->vreg_color[in->dst]] : "spill");
                    break;
                case IR_STORE_VAR:
                    printf("    store @%s.%d, %%v%d\n", in->sym ? in->sym : "?", in->ssa_ver, in->a);
                    break;
                case IR_UNOP:
                    printf("    %%v%d = unop %d, %%v%d\n", in->dst, (int)in->tok, in->a);
                    break;
                case IR_BINOP:
                    printf("    %%v%d = %s %%v%d, %%v%d\n", in->dst, binop_name(in->tok), in->a, in->b);
                    break;
                case IR_CALL:
                    printf("    %%v%d = call @%s(", in->dst, in->sym ? in->sym : "?");
                    {
                        int ac = in->arg_count;
                        for (int k = 0; k < ac; k++) {
                            if (k > 0) printf(", ");
                            printf("%%v%d", in->args[k]);
                        }
                    }
                    printf(")\n");
                    break;
                case IR_BR:
                    printf("    br bb%d\n", in->a);
                    break;
                case IR_CBR:
                    printf("    cbr %%v%d, bb%d, bb%lld\n", in->a, in->b, in->imm);
                    break;
                case IR_RET:
                    if (in->a >= 0) printf("    ret %%v%d\n", in->a);
                    else printf("    ret void\n");
                    break;
                case IR_PHI:
                    printf("    %%v%d = phi @%s.%d (", in->dst, in->sym ? in->sym : "?", in->ssa_ver);
                    for (int k = 0; k < in->arg_count && k < bb->pred_count; k++) {
                        if (k) printf(", ");
                        if (in->args[k] >= 0) printf("[bb%d:%%v%d]", bb->preds[k], in->args[k]);
                        else printf("[bb%d:undef]", bb->preds[k]);
                    }
                    printf(")\n");
                    break;
                case IR_NOP:
                    break;
            }
        }
    }
    printf("\n");
}

static int ir_c_scalar_type(const Type *type) {
    return type && (type->kind == TY_I64 || type->kind == TY_BOOL);
}

static int ir_c_valid_ident(const char *name) {
    if (!name || !((*name >= 'A' && *name <= 'Z') ||
                   (*name >= 'a' && *name <= 'z') || *name == '_'))
        return 0;
    for (const char *p = name + 1; *p; p++)
        if (!((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') ||
              (*p >= '0' && *p <= '9') || *p == '_'))
            return 0;
    return 1;
}

static int ir_c_has_declared_call(const Program *prog, const Expr *expr) {
    const char *name = expr->u.call.resolved_name
                           ? expr->u.call.resolved_name
                           : expr->u.call.callee->u.ident.name;
    if (!ir_c_valid_ident(name)) return 0;
    for (size_t i = 0; i < prog->fn_count; i++) {
        const FnDecl *candidate = &prog->fns[i];
        if (!candidate->impl_type && strcmp(candidate->name, name) == 0)
            return 1;
    }
    return 0;
}

static int ir_c_supported_expr(const Program *prog, const Expr *expr) {
    if (!expr) return 1;
    switch (expr->kind) {
        case EXPR_INT:
        case EXPR_BOOL:
            return ir_c_scalar_type(expr->type);
        case EXPR_IDENT:
            return ir_c_scalar_type(expr->type);
        case EXPR_UNARY:
            if (!ir_c_scalar_type(expr->type) ||
                (expr->u.unary.op != TOK_MINUS &&
                 expr->u.unary.op != TOK_BANG &&
                 expr->u.unary.op != TOK_TILDE))
                return 0;
            return ir_c_supported_expr(prog, expr->u.unary.rhs);
        case EXPR_BINARY:
            if (!ir_c_scalar_type(expr->type) ||
                !ir_c_supported_expr(prog, expr->u.binary.lhs) ||
                !ir_c_supported_expr(prog, expr->u.binary.rhs))
                return 0;
            switch (expr->u.binary.op) {
                case TOK_PLUS: case TOK_MINUS: case TOK_STAR:
                case TOK_SLASH: case TOK_PERCENT: case TOK_AMP:
                case TOK_PIPE: case TOK_CARET: case TOK_SHL: case TOK_SHR:
                case TOK_EQEQ: case TOK_NEQ: case TOK_LT: case TOK_LE:
                case TOK_GT: case TOK_GE: case TOK_ANDAND: case TOK_OROR:
                    return 1;
                default:
                    return 0;
            }
        case EXPR_CALL:
            if (!ir_c_scalar_type(expr->type) ||
                !expr->u.call.callee ||
                expr->u.call.callee->kind != EXPR_IDENT ||
                !ir_c_has_declared_call(prog, expr))
                return 0;
            if (expr->u.call.resolved_name &&
                !ir_c_valid_ident(expr->u.call.resolved_name))
                return 0;
            for (size_t i = 0; i < expr->u.call.arg_count; i++)
                if (!ir_c_supported_expr(prog, expr->u.call.args[i])) return 0;
            return 1;
        case EXPR_CAST:
            return expr->u.cast.expr && ir_c_scalar_type(expr->type) &&
                   type_equals(expr->type, expr->u.cast.expr->type) &&
                   ir_c_supported_expr(prog, expr->u.cast.expr);
        case EXPR_ASSIGN:
            if (!expr->u.assign.lhs ||
                expr->u.assign.lhs->kind != EXPR_IDENT ||
                !ir_c_scalar_type(expr->type) ||
                !ir_c_supported_expr(prog, expr->u.assign.rhs))
                return 0;
            return expr->u.assign.op == TOK_EQ ||
                   expr->u.assign.op == TOK_PLUSEQ ||
                   expr->u.assign.op == TOK_MINUSEQ ||
                   expr->u.assign.op == TOK_STAREQ ||
                   expr->u.assign.op == TOK_SLASHEQ;
        default:
            return 0;
    }
}

static int ir_c_supported_stmt(const Program *prog, const Stmt *stmt, const Type *return_type) {
    if (!stmt) return 1;
    switch (stmt->kind) {
        case STMT_BLOCK:
            for (size_t i = 0; i < stmt->u.block.count; i++)
                if (!ir_c_supported_stmt(prog, stmt->u.block.stmts[i], return_type))
                    return 0;
            return 1;
        case STMT_LET:
            return ir_c_scalar_type(stmt->u.let.resolved_type) &&
                   ir_c_supported_expr(prog, stmt->u.let.init);
        case STMT_EXPR:
            return ir_c_supported_expr(prog, stmt->u.expr.expr);
        case STMT_RETURN:
            if (!stmt->u.ret.expr) return return_type && return_type->kind == TY_VOID;
            return ir_c_scalar_type(return_type) &&
                   ir_c_supported_expr(prog, stmt->u.ret.expr);
        case STMT_IF:
            return ir_c_supported_expr(prog, stmt->u.ifs.cond) &&
                   ir_c_supported_stmt(prog, stmt->u.ifs.then_br, return_type) &&
                   ir_c_supported_stmt(prog, stmt->u.ifs.else_br, return_type);
        case STMT_WHILE:
            return ir_c_supported_expr(prog, stmt->u.whiles.cond) &&
                   ir_c_supported_stmt(prog, stmt->u.whiles.body, return_type);
        case STMT_FOR:
            return stmt->u.fors.lo && stmt->u.fors.hi &&
                   stmt->u.fors.lo->type && stmt->u.fors.hi->type &&
                   stmt->u.fors.lo->type->kind == TY_I64 &&
                   stmt->u.fors.hi->type->kind == TY_I64 &&
                   ir_c_supported_expr(prog, stmt->u.fors.lo) &&
                   ir_c_supported_expr(prog, stmt->u.fors.hi) &&
                   ir_c_supported_stmt(prog, stmt->u.fors.body, return_type);
        case STMT_UNSAFE:
            return ir_c_supported_stmt(prog, stmt->u.unsafe_blk.body, return_type);
        default:
            return 0;
    }
}

static int ir_c_add_unique_name(char ***names, size_t *count,
                               size_t *capacity, const char *name) {
    if (!name) return 0;
    for (size_t i = 0; i < *count; i++)
        if (strcmp((*names)[i], name) == 0) return 0;
    if (*count == *capacity) {
        *capacity = *capacity ? *capacity * 2 : 16;
        *names = xrealloc(*names, *capacity * sizeof(**names));
    }
    (*names)[(*count)++] = (char *)name;
    return 1;
}

static int ir_c_collect_names(const Stmt *stmt, char ***names,
                              size_t *count, size_t *capacity) {
    if (!stmt) return 1;
    switch (stmt->kind) {
        case STMT_BLOCK:
            for (size_t i = 0; i < stmt->u.block.count; i++)
                if (!ir_c_collect_names(stmt->u.block.stmts[i], names,
                                        count, capacity)) return 0;
            return 1;
        case STMT_LET:
            return ir_c_add_unique_name(names, count, capacity,
                                        stmt->u.let.name);
        case STMT_IF:
            return ir_c_collect_names(stmt->u.ifs.then_br, names, count, capacity) &&
                   ir_c_collect_names(stmt->u.ifs.else_br, names, count, capacity);
        case STMT_WHILE:
            return ir_c_collect_names(stmt->u.whiles.body, names, count, capacity);
        case STMT_FOR:
            return ir_c_add_unique_name(names, count, capacity, stmt->u.fors.var) &&
                   ir_c_collect_names(stmt->u.fors.body, names, count, capacity);
        case STMT_UNSAFE:
            return ir_c_collect_names(stmt->u.unsafe_blk.body, names,
                                      count, capacity);
        default:
            return 1;
    }
}

static int ir_c_function_supported(const Program *prog, const FnDecl *decl) {
    if (!decl || !decl->body || decl->is_extern || decl->impl_type)
        return 0;
    if ((!ir_c_scalar_type(decl->ret_type)) &&
        (!decl->ret_type || decl->ret_type->kind != TY_VOID))
        return 0;
    for (size_t p = 0; p < decl->param_count; p++)
        if (!ir_c_scalar_type(decl->params[p].resolved_type)) return 0;
    if (!ir_c_supported_stmt(prog, decl->body, decl->ret_type)) return 0;

    char **names = NULL;
    size_t count = 0, capacity = 0;
    int unique = 1;
    for (size_t p = 0; p < decl->param_count; p++)
        if (!ir_c_add_unique_name(&names, &count, &capacity,
                                  decl->params[p].name)) unique = 0;
    if (unique)
        unique = ir_c_collect_names(decl->body, &names, &count, &capacity);
    free(names);
    return unique;
}

static const char *ir_c_binop(TokenKind op) {
    switch (op) {
        case TOK_PLUS: return "+";
        case TOK_MINUS: return "-";
        case TOK_STAR: return "*";
        case TOK_SLASH: return "/";
        case TOK_PERCENT: return "%";
        case TOK_AMP: return "&";
        case TOK_PIPE: return "|";
        case TOK_CARET: return "^";
        case TOK_SHL: return "<<";
        case TOK_SHR: return ">>";
        case TOK_EQEQ: return "==";
        case TOK_NEQ: return "!=";
        case TOK_LT: return "<";
        case TOK_LE: return "<=";
        case TOK_GT: return ">";
        case TOK_GE: return ">=";
        default: return NULL;
    }
}

static void ir_c_emit_phi_edge(FILE *out, const IrFunc *fn,
                               int pred, int succ, const char *indent) {
    const IrBlock *to = &fn->blocks[succ];
    int pred_index = -1;
    for (int p = 0; p < to->pred_count; p++)
        if (to->preds[p] == pred) { pred_index = p; break; }
    if (pred_index < 0) return;

    for (size_t ii = 0; ii < to->count; ii++) {
        const IrInst *phi = &to->insts[ii];
        if (phi->op != IR_PHI) continue;
        int arg = pred_index < phi->arg_count ? phi->args[pred_index] : -1;
        if (arg >= 0)
            fprintf(out, "%sptmp[%d] = v[%d];\n", indent, phi->dst, arg);
        else
            fprintf(out, "%sptmp[%d] = 0;\n", indent, phi->dst);
    }
    for (size_t ii = 0; ii < to->count; ii++) {
        const IrInst *phi = &to->insts[ii];
        if (phi->op == IR_PHI)
            fprintf(out, "%sv[%d] = ptmp[%d];\n", indent, phi->dst, phi->dst);
    }
}

char *ir_codegen_c_body(const Program *prog, const FnDecl *decl) {
    if (!ir_c_function_supported(prog, decl)) return NULL;

    IrFunc fn;
    memset(&fn, 0, sizeof(fn));
    fn.name = decl->name;
    fn.cur_bb = new_bb(&fn);
    for (size_t p = 0; p < decl->param_count; p++) {
        int value = fn.next_vreg++;
        emit_ir(&fn, IR_PARAM, value, -1, -1, (long long)p,
                TOK_EOF, decl->params[p].name);
    }
    lower_stmt(&fn, decl->body);
    ir_pass_const_fold(&fn);
    ir_pass_dce(&fn);
    ir_build_cfg_dom_and_phi(&fn);
    ir_pass_cse(&fn);
    ir_pass_licm(&fn);
    ir_pass_ssa_rename(&fn);
    fn.verified = ir_verify_cfg_ssa(&fn);
    ir_pass_graph_color_regalloc(&fn);
    if (!fn.verified || !fn.alloc_verified) {
        for (size_t bi = 0; bi < fn.block_count; bi++) {
            for (size_t ii = 0; ii < fn.blocks[bi].count; ii++)
                free(fn.blocks[bi].insts[ii].args);
            free(fn.blocks[bi].df);
            free(fn.blocks[bi].preds);
            free(fn.blocks[bi].insts);
        }
        free(fn.vreg_color);
        free(fn.blocks);
        return NULL;
    }

    int nv = fn.next_vreg;
    int supported = 1;
    for (size_t bi = 0; bi < fn.block_count; bi++) {
        const IrBlock *bb = &fn.blocks[bi];
        if (bb->count == 0 ||
            (bb->insts[bb->count - 1].op != IR_BR &&
             bb->insts[bb->count - 1].op != IR_CBR &&
             bb->insts[bb->count - 1].op != IR_RET)) {
            if (decl->ret_type && decl->ret_type->kind != TY_VOID)
                supported = 0;
        }
        for (size_t ii = 0; ii < bb->count; ii++) {
            const IrInst *in = &bb->insts[ii];
            if (in->op == IR_LOAD_VAR || in->op == IR_STORE_VAR ||
                (in->op == IR_CONST && in->sym) ||
                (in->op == IR_CALL && (!ir_c_valid_ident(in->sym) || in->dst < 0)) ||
                (in->op == IR_BINOP && !ir_c_binop(in->tok)) ||
                (in->op == IR_UNOP && in->tok != TOK_MINUS &&
                 in->tok != TOK_BANG && in->tok != TOK_TILDE))
                supported = 0;
        }
    }
    if (!supported) {
        for (size_t bi = 0; bi < fn.block_count; bi++) {
            for (size_t ii = 0; ii < fn.blocks[bi].count; ii++)
                free(fn.blocks[bi].insts[ii].args);
            free(fn.blocks[bi].df);
            free(fn.blocks[bi].preds);
            free(fn.blocks[bi].insts);
        }
        free(fn.vreg_color);
        free(fn.blocks);
        return NULL;
    }

    FILE *out = tmpfile();
    if (!out) supported = 0;
    if (supported) {
        fprintf(out, "{\n    int64_t v[%d] = {0};\n    int64_t ptmp[%d] = {0};\n",
                nv > 0 ? nv : 1, nv > 0 ? nv : 1);
        fputs("    goto bb0;\n", out);
        for (size_t bi = 0; bi < fn.block_count; bi++) {
            const IrBlock *bb = &fn.blocks[bi];
            fprintf(out, "bb%zu: ;\n", bi);
            for (size_t ii = 0; ii < bb->count; ii++) {
                const IrInst *in = &bb->insts[ii];
                switch (in->op) {
                    case IR_PARAM:
                        fprintf(out, "    v[%d] = %s;\n", in->dst, in->sym);
                        break;
                    case IR_CONST:
                        if (in->imm == LLONG_MIN)
                            fprintf(out, "    v[%d] = INT64_MIN;\n", in->dst);
                        else
                            fprintf(out, "    v[%d] = %lldLL;\n", in->dst, in->imm);
                        break;
                    case IR_COPY:
                        fprintf(out, "    v[%d] = v[%d];\n", in->dst, in->a);
                        break;
                    case IR_BINOP:
                        fprintf(out, "    v[%d] = v[%d] %s v[%d];\n",
                                in->dst, in->a, ir_c_binop(in->tok), in->b);
                        break;
                    case IR_UNOP:
                        fprintf(out, "    v[%d] = %s v[%d];\n",
                                in->dst, in->tok == TOK_MINUS ? "-" :
                                         in->tok == TOK_BANG ? "!" : "~",
                                in->a);
                        break;
                    case IR_CALL:
                        fprintf(out, "    v[%d] = %s(", in->dst, in->sym);
                        for (int k = 0; k < in->arg_count; k++) {
                            if (k) fputs(", ", out);
                            fprintf(out, "v[%d]", in->args[k]);
                        }
                        fputs(");\n", out);
                        break;
                    case IR_BR:
                        ir_c_emit_phi_edge(out, &fn, (int)bi, in->a, "    ");
                        fprintf(out, "    goto bb%d;\n", in->a);
                        break;
                    case IR_CBR:
                        fprintf(out, "    if (v[%d] != 0) {\n", in->a);
                        ir_c_emit_phi_edge(out, &fn, (int)bi, in->b, "        ");
                        fprintf(out, "        goto bb%d;\n    } else {\n", in->b);
                        ir_c_emit_phi_edge(out, &fn, (int)bi, (int)in->imm, "        ");
                        fprintf(out, "        goto bb%lld;\n    }\n", in->imm);
                        break;
                    case IR_RET:
                        if (in->a >= 0) fprintf(out, "    return v[%d];\n", in->a);
                        else fputs("    return;\n", out);
                        break;
                    case IR_PHI:
                    case IR_NOP:
                        break;
                    case IR_LOAD_VAR:
                    case IR_STORE_VAR:
                        supported = 0;
                        break;
                }
            }
            if (bb->count == 0 ||
                (bb->insts[bb->count - 1].op != IR_BR &&
                 bb->insts[bb->count - 1].op != IR_CBR &&
                 bb->insts[bb->count - 1].op != IR_RET)) {
                if (decl->ret_type && decl->ret_type->kind == TY_VOID)
                    fputs("    return;\n", out);
                else
                    fputs("    return 0;\n", out);
            }
        }
        fputs("}\n", out);
        fflush(out);
    }

    char *body = NULL;
    if (supported) {
        if (fseek(out, 0, SEEK_END) == 0) {
            long size = ftell(out);
            if (size >= 0 && fseek(out, 0, SEEK_SET) == 0) {
                body = xmalloc((size_t)size + 1);
                size_t got = fread(body, 1, (size_t)size, out);
                body[got] = '\0';
                if (got != (size_t)size) { free(body); body = NULL; }
            }
        }
    }
    if (out) fclose(out);

    for (size_t bi = 0; bi < fn.block_count; bi++) {
        for (size_t ii = 0; ii < fn.blocks[bi].count; ii++)
            free(fn.blocks[bi].insts[ii].args);
        free(fn.blocks[bi].df);
        free(fn.blocks[bi].preds);
        free(fn.blocks[bi].insts);
    }
    free(fn.vreg_color);
    free(fn.blocks);
    return body;
}

static const char *ir_x86_callee_regs[5] = {
    "rbx", "r12", "r13", "r14", "r15"
};

static int ir_x86_spill_offset(int save_count, int reg) {
    return (save_count + reg + 1) * 8;
}

static int ir_x86_tmp_offset(int save_count, int nv, int reg) {
    return (save_count + nv + reg + 1) * 8;
}

static int ir_x86_emit_load_to(FILE *out, const IrFunc *fn, int reg,
                               int save_count, const char *target) {
    if (reg < 0 || reg >= fn->next_vreg || !fn->vreg_color) return 0;
    int color = fn->vreg_color[reg];
    if (color >= 0 && color < 5) {
        fprintf(out, "    mov %s, %s\n", target, ir_x86_callee_regs[color]);
        return 1;
    }
    if (color == -2) {
        fprintf(out, "    mov %s, QWORD PTR [rbp - %d]\n",
                target, ir_x86_spill_offset(save_count, reg));
        return 1;
    }
    return 0;
}

static int ir_x86_emit_store_rax(FILE *out, const IrFunc *fn, int reg,
                                 int save_count) {
    if (reg < 0 || reg >= fn->next_vreg || !fn->vreg_color) return 0;
    int color = fn->vreg_color[reg];
    if (color >= 0 && color < 5) {
        fprintf(out, "    mov %s, rax\n", ir_x86_callee_regs[color]);
        return 1;
    }
    if (color == -2) {
        fprintf(out, "    mov QWORD PTR [rbp - %d], rax\n",
                ir_x86_spill_offset(save_count, reg));
        return 1;
    }
    return color == -1; /* A dead result needs no storage. */
}

static int ir_x86_emit_phi_edge(FILE *out, const IrFunc *fn,
                                int nv, int save_count, int pred, int succ) {
    const IrBlock *to = &fn->blocks[succ];
    int pred_index = -1;
    for (int p = 0; p < to->pred_count; p++)
        if (to->preds[p] == pred) { pred_index = p; break; }
    if (pred_index < 0) return 0;

    for (size_t ii = 0; ii < to->count; ii++) {
        const IrInst *phi = &to->insts[ii];
        if (phi->op != IR_PHI || phi->dst < 0 ||
            phi->dst >= fn->next_vreg || !fn->vreg_color)
            continue;
        if (fn->vreg_color[phi->dst] == -1) continue;
        int arg = pred_index < phi->arg_count ? phi->args[pred_index] : -1;
        int tmp_off = ir_x86_tmp_offset(save_count, nv, phi->dst);
        if (arg >= 0) {
            if (!ir_x86_emit_load_to(out, fn, arg, save_count, "rax")) return 0;
            fprintf(out, "    mov QWORD PTR [rbp - %d], rax\n", tmp_off);
        } else {
            fprintf(out, "    mov QWORD PTR [rbp - %d], 0\n", tmp_off);
        }
    }
    for (size_t ii = 0; ii < to->count; ii++) {
        const IrInst *phi = &to->insts[ii];
        if (phi->op != IR_PHI || phi->dst < 0 ||
            phi->dst >= fn->next_vreg || !fn->vreg_color ||
            fn->vreg_color[phi->dst] == -1)
            continue;
        int tmp_off = ir_x86_tmp_offset(save_count, nv, phi->dst);
        fprintf(out, "    mov rax, QWORD PTR [rbp - %d]\n", tmp_off);
        if (!ir_x86_emit_store_rax(out, fn, phi->dst, save_count)) return 0;
    }
    return 1;
}

static void ir_x86_emit_epilogue(FILE *out, int save_count) {
    for (int c = 0; c < save_count && c < 5; c++)
        fprintf(out, "    mov %s, QWORD PTR [rbp - %d]\n",
                ir_x86_callee_regs[c], (c + 1) * 8);
    fputs("    mov rsp, rbp\n    pop rbp\n    ret\n", out);
}

char *ir_codegen_x86_64_function(const Program *prog, const FnDecl *decl,
                                 const char *fname) {
    if (!ir_c_function_supported(prog, decl) ||
        !ir_c_valid_ident(fname) || decl->param_count > 6)
        return NULL;

    IrFunc fn;
    memset(&fn, 0, sizeof(fn));
    fn.name = decl->name;
    fn.cur_bb = new_bb(&fn);
    for (size_t p = 0; p < decl->param_count; p++) {
        int value = fn.next_vreg++;
        emit_ir(&fn, IR_PARAM, value, -1, -1, (long long)p,
                TOK_EOF, decl->params[p].name);
    }
    lower_stmt(&fn, decl->body);
    ir_pass_const_fold(&fn);
    ir_pass_dce(&fn);
    ir_build_cfg_dom_and_phi(&fn);
    ir_pass_cse(&fn);
    ir_pass_licm(&fn);
    ir_pass_ssa_rename(&fn);
    fn.verified = ir_verify_cfg_ssa(&fn);
    ir_pass_graph_color_regalloc(&fn);

    int nv = fn.next_vreg;
    int save_count = fn.regs_used;
    int supported = fn.verified && fn.alloc_verified &&
                    save_count >= 0 && save_count <= 5;
    const char *require_spill = getenv("WORST_SSA_X86_REQUIRE_SPILL");
    if (require_spill && strcmp(require_spill, decl->name) == 0 &&
        fn.spills == 0)
        supported = 0;
    for (size_t bi = 0; bi < fn.block_count; bi++) {
        const IrBlock *bb = &fn.blocks[bi];
        if (bb->count == 0 ||
            (bb->insts[bb->count - 1].op != IR_BR &&
             bb->insts[bb->count - 1].op != IR_CBR &&
             bb->insts[bb->count - 1].op != IR_RET)) {
            if (!decl->ret_type || decl->ret_type->kind != TY_VOID)
                supported = 0;
        }
        for (size_t ii = 0; ii < bb->count; ii++) {
            const IrInst *in = &bb->insts[ii];
            if (in->op == IR_LOAD_VAR || in->op == IR_STORE_VAR ||
                (in->op == IR_CONST && in->sym) ||
                (in->op == IR_CALL &&
                 (!ir_c_valid_ident(in->sym) || in->dst < 0 ||
                  in->arg_count > 6 ||
                  (in->sym && strcmp(in->sym, decl->name) == 0))) ||
                (in->op == IR_BINOP && !ir_c_binop(in->tok)) ||
                (in->op == IR_UNOP && in->tok != TOK_MINUS &&
                 in->tok != TOK_BANG && in->tok != TOK_TILDE))
                supported = 0;
        }
    }

    FILE *out = supported ? tmpfile() : NULL;
    if (!out) supported = 0;
    if (supported) {
        size_t raw_frame = ((size_t)save_count + 2u * (size_t)(nv > 0 ? nv : 1) + 1u) * 8u;
        size_t frame_size = (raw_frame + 15u) & ~(size_t)15u;
        static const char *arg_regs[6] = {
            "rdi", "rsi", "rdx", "rcx", "r8", "r9"
        };
        static const char *arg_bytes[6] = {
            "dil", "sil", "dl", "cl", "r8b", "r9b"
        };

        fprintf(out, ".globl %s\n.type %s, @function\n%s:\n",
                fname, fname, fname);
        fprintf(out, "    push rbp\n    mov rbp, rsp\n    sub rsp, %zu\n",
                frame_size);
        for (int c = 0; c < save_count; c++)
            fprintf(out, "    mov QWORD PTR [rbp - %d], %s\n",
                    (c + 1) * 8, ir_x86_callee_regs[c]);

        for (size_t p = 0; p < decl->param_count; p++) {
            if (decl->params[p].resolved_type &&
                decl->params[p].resolved_type->kind == TY_BOOL)
                fprintf(out, "    movzx eax, %s\n", arg_bytes[p]);
            else
                fprintf(out, "    mov rax, %s\n", arg_regs[p]);
            if (!ir_x86_emit_store_rax(out, &fn, (int)p, save_count))
                supported = 0;
        }
        fprintf(out, "    jmp .Lssa_%s_bb0\n", fname);

        for (size_t bi = 0; bi < fn.block_count; bi++) {
            const IrBlock *bb = &fn.blocks[bi];
            fprintf(out, ".Lssa_%s_bb%zu:\n", fname, bi);
            for (size_t ii = 0; ii < bb->count; ii++) {
                const IrInst *in = &bb->insts[ii];
                switch (in->op) {
                    case IR_PARAM:
                        break;
                    case IR_CONST:
                        if (fn.vreg_color && in->dst >= 0 &&
                            fn.vreg_color[in->dst] != -1) {
                            fprintf(out, "    movabs rax, 0x%016llx\n",
                                    (unsigned long long)in->imm);
                            if (!ir_x86_emit_store_rax(out, &fn, in->dst, save_count))
                                supported = 0;
                        }
                        break;
                    case IR_COPY:
                        if (fn.vreg_color && in->dst >= 0 &&
                            fn.vreg_color[in->dst] != -1) {
                            if (!ir_x86_emit_load_to(out, &fn, in->a,
                                                     save_count, "rax") ||
                                !ir_x86_emit_store_rax(out, &fn, in->dst, save_count))
                                supported = 0;
                        }
                        break;
                    case IR_BINOP:
                        if (fn.vreg_color && in->dst >= 0 &&
                            fn.vreg_color[in->dst] != -1) {
                            if (!ir_x86_emit_load_to(out, &fn, in->a,
                                                     save_count, "rax") ||
                                !ir_x86_emit_load_to(out, &fn, in->b,
                                                     save_count, "rcx")) {
                                supported = 0;
                                break;
                            }
                            switch (in->tok) {
                                case TOK_PLUS: fputs("    add rax, rcx\n", out); break;
                                case TOK_MINUS: fputs("    sub rax, rcx\n", out); break;
                                case TOK_STAR: fputs("    imul rax, rcx\n", out); break;
                                case TOK_SLASH:
                                    fputs("    cqo\n    idiv rcx\n", out);
                                    break;
                                case TOK_PERCENT:
                                    fputs("    cqo\n    idiv rcx\n    mov rax, rdx\n", out);
                                    break;
                                case TOK_AMP: fputs("    and rax, rcx\n", out); break;
                                case TOK_PIPE: fputs("    or rax, rcx\n", out); break;
                                case TOK_CARET: fputs("    xor rax, rcx\n", out); break;
                                case TOK_SHL: fputs("    sal rax, cl\n", out); break;
                                case TOK_SHR: fputs("    sar rax, cl\n", out); break;
                                case TOK_EQEQ:
                                case TOK_NEQ:
                                case TOK_LT:
                                case TOK_LE:
                                case TOK_GT:
                                case TOK_GE: {
                                    const char *cc = in->tok == TOK_EQEQ ? "sete" :
                                                     in->tok == TOK_NEQ ? "setne" :
                                                     in->tok == TOK_LT ? "setl" :
                                                     in->tok == TOK_LE ? "setle" :
                                                     in->tok == TOK_GT ? "setg" : "setge";
                                    fputs("    cmp rax, rcx\n", out);
                                    fprintf(out, "    %s al\n    movzx rax, al\n", cc);
                                    break;
                                }
                                default:
                                    supported = 0;
                                    break;
                            }
                            if (!ir_x86_emit_store_rax(out, &fn, in->dst, save_count))
                                supported = 0;
                        }
                        break;
                    case IR_UNOP:
                        if (fn.vreg_color && in->dst >= 0 &&
                            fn.vreg_color[in->dst] != -1) {
                            if (!ir_x86_emit_load_to(out, &fn, in->a,
                                                     save_count, "rax")) {
                                supported = 0;
                                break;
                            }
                            if (in->tok == TOK_MINUS) fputs("    neg rax\n", out);
                            else if (in->tok == TOK_TILDE) fputs("    not rax\n", out);
                            else fputs("    test rax, rax\n    sete al\n    movzx rax, al\n", out);
                            if (!ir_x86_emit_store_rax(out, &fn, in->dst, save_count))
                                supported = 0;
                        }
                        break;
                    case IR_CALL:
                        for (int k = 0; k < in->arg_count; k++) {
                            if (!ir_x86_emit_load_to(out, &fn, in->args[k],
                                                     save_count, "rax")) {
                                supported = 0;
                                break;
                            }
                            fprintf(out, "    mov %s, rax\n", arg_regs[k]);
                        }
                        fprintf(out, "    call %s\n", in->sym);
                        if (!ir_x86_emit_store_rax(out, &fn, in->dst, save_count))
                            supported = 0;
                        break;
                    case IR_BR:
                        if (!ir_x86_emit_phi_edge(out, &fn, nv, save_count,
                                                  (int)bi, in->a))
                            supported = 0;
                        fprintf(out, "    jmp .Lssa_%s_bb%d\n", fname, in->a);
                        break;
                    case IR_CBR:
                        if (!ir_x86_emit_load_to(out, &fn, in->a,
                                                 save_count, "rax")) {
                            supported = 0;
                            break;
                        }
                        fputs("    test rax, rax\n", out);
                        fprintf(out, "    jne .Lssa_%s_true_%zu\n", fname, bi);
                        if (!ir_x86_emit_phi_edge(out, &fn, nv, save_count,
                                                  (int)bi, (int)in->imm))
                            supported = 0;
                        fprintf(out, "    jmp .Lssa_%s_bb%lld\n", fname, in->imm);
                        fprintf(out, ".Lssa_%s_true_%zu:\n", fname, bi);
                        if (!ir_x86_emit_phi_edge(out, &fn, nv, save_count,
                                                  (int)bi, in->b))
                            supported = 0;
                        fprintf(out, "    jmp .Lssa_%s_bb%d\n", fname, in->b);
                        break;
                    case IR_RET:
                        if (in->a >= 0) {
                            if (!ir_x86_emit_load_to(out, &fn, in->a,
                                                     save_count, "rax"))
                                supported = 0;
                        } else {
                            fputs("    xor eax, eax\n", out);
                        }
                        ir_x86_emit_epilogue(out, save_count);
                        break;
                    case IR_PHI:
                    case IR_NOP:
                        break;
                    case IR_LOAD_VAR:
                    case IR_STORE_VAR:
                        supported = 0;
                        break;
                }
            }
            if (bb->count == 0 ||
                (bb->insts[bb->count - 1].op != IR_BR &&
                 bb->insts[bb->count - 1].op != IR_CBR &&
                 bb->insts[bb->count - 1].op != IR_RET)) {
                if (decl->ret_type && decl->ret_type->kind == TY_VOID) {
                    fputs("    xor eax, eax\n", out);
                    ir_x86_emit_epilogue(out, save_count);
                } else {
                    supported = 0;
                }
            }
        }
        fprintf(out, ".size %s, .-%s\n", fname, fname);
        fflush(out);
    }

    char *result = NULL;
    if (supported) {
        if (fseek(out, 0, SEEK_END) == 0) {
            long size = ftell(out);
            if (size >= 0 && fseek(out, 0, SEEK_SET) == 0) {
                result = xmalloc((size_t)size + 1);
                size_t got = fread(result, 1, (size_t)size, out);
                result[got] = '\0';
                if (got != (size_t)size) { free(result); result = NULL; }
            }
        }
    }
    if (out) fclose(out);

    for (size_t bi = 0; bi < fn.block_count; bi++) {
        for (size_t ii = 0; ii < fn.blocks[bi].count; ii++)
            free(fn.blocks[bi].insts[ii].args);
        free(fn.blocks[bi].df);
        free(fn.blocks[bi].preds);
        free(fn.blocks[bi].insts);
    }
    free(fn.vreg_color);
    free(fn.blocks);
    return result;
}

int ir_dump_program(const Program *prog) {
    int all_verified = 1;
    const char *leaf_names[64];
    int leaf_count = 0;
    for (size_t i = 0; i < prog->fn_count; i++) {
        const FnDecl *d = &prog->fns[i];
        if (d->is_extern || !d->body) continue;
        IrFunc fn;
        memset(&fn, 0, sizeof(fn));
        fn.name = d->name;
        fn.cur_bb = new_bb(&fn);
        for (size_t p = 0; p < d->param_count; p++) {
            int value = fn.next_vreg++;
            emit_ir(&fn, IR_PARAM, value, -1, -1, (long long)p,
                    TOK_EOF, d->params[p].name);
        }
        lower_stmt(&fn, d->body);
        ir_pass_const_fold(&fn);
        ir_pass_dce(&fn);
        ir_build_cfg_dom_and_phi(&fn);
        ir_pass_cse(&fn);
        ir_pass_licm(&fn);
        ir_pass_inline_analysis(&fn);
        if (fn.is_inline_leaf && leaf_count < 64) {
            leaf_names[leaf_count++] = d->name;
        }
        ir_mark_inline_sites(&fn, leaf_names, leaf_count);
        ir_pass_ssa_rename(&fn);
        fn.verified = ir_verify_cfg_ssa(&fn);
        if (!fn.verified)
            fprintf(stderr, "worst: IR verifier failed in function %s\n", fn.name);
        ir_pass_graph_color_regalloc(&fn);
        if (!fn.verified || !fn.alloc_verified) all_verified = 0;
        ir_print_func(&fn);
        free(fn.vreg_color);
        for (size_t bi = 0; bi < fn.block_count; bi++) {
            for (size_t ii = 0; ii < fn.blocks[bi].count; ii++)
                free(fn.blocks[bi].insts[ii].args);
            free(fn.blocks[bi].df);
            free(fn.blocks[bi].preds);
            free(fn.blocks[bi].insts);
        }
        free(fn.blocks);
    }
    return all_verified;
}
