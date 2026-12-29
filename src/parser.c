#include "worst.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_PARSE_DEPTH 256

static size_t parser_grow_capacity(size_t current, size_t element_size) {
    size_t next;
    if (element_size == 0 || current > SIZE_MAX / element_size ||
        (current != 0 && current > SIZE_MAX / 2)) {
        fprintf(stderr, "error: parser collection capacity overflow\n");
        exit(1);
    }
    next = current == 0 ? 8 : current * 2;
    if (next > SIZE_MAX / element_size) {
        fprintf(stderr, "error: parser collection capacity overflow\n");
        exit(1);
    }
    return next;
}

typedef struct {
    const Token *toks;
    size_t count;
    size_t pos;
    int depth;
} Parser;

static const Token *peek(Parser *p) {
    if (p->pos >= p->count) return &p->toks[p->count - 1];
    return &p->toks[p->pos];
}

static const Token *peek_n(Parser *p, size_t n) {
    if (p->pos + n >= p->count) return &p->toks[p->count - 1];
    return &p->toks[p->pos + n];
}

static const Token *advance(Parser *p) {
    const Token *t = peek(p);
    if (t->kind != TOK_EOF) p->pos++;
    return t;
}

static bool check(Parser *p, TokenKind k) {
    return peek(p)->kind == k;
}

static bool match_tok(Parser *p, TokenKind k) {
    if (check(p, k)) {
        advance(p);
        return true;
    }
    return false;
}

static const Token *expect(Parser *p, TokenKind k, const char *msg) {
    if (check(p, k)) return advance(p);
    worst_error(peek(p)->loc, "expected %s", msg);
    return peek(p);
}

static void sync_stmt(Parser *p) {
    while (!check(p, TOK_EOF)) {
        if (check(p, TOK_SEMI)) {
            advance(p);
            return;
        }
        if (check(p, TOK_RBRACE)) return;
        advance(p);
    }
}

static bool is_prim_type_tok(TokenKind k) {
    return k >= TOK_TY_VOID && k <= TOK_TY_STR;
}

static TypeKind tok_to_prim(TokenKind k) {
    switch (k) {
        case TOK_TY_VOID:  return TY_VOID;
        case TOK_TY_BOOL:  return TY_BOOL;
        case TOK_TY_I8:    return TY_I8;
        case TOK_TY_I16:   return TY_I16;
        case TOK_TY_I32:   return TY_I32;
        case TOK_TY_I64:   return TY_I64;
        case TOK_TY_U8:    return TY_U8;
        case TOK_TY_U16:   return TY_U16;
        case TOK_TY_U32:   return TY_U32;
        case TOK_TY_U64:   return TY_U64;
        case TOK_TY_USIZE: return TY_USIZE;
        case TOK_TY_F32:   return TY_F32;
        case TOK_TY_F64:   return TY_F64;
        case TOK_TY_STR:   return TY_STR;
        default:           return TY_ERROR;
    }
}

static TypeSpec *parse_typespec(Parser *p) {
    if (p->depth >= MAX_PARSE_DEPTH) {
        worst_error(peek(p)->loc, "maximum type nesting depth exceeded");
        return NULL;
    }
    p->depth++;
    TypeSpec *ts = xcalloc(1, sizeof(TypeSpec));
    ts->loc = peek(p)->loc;

    if (match_tok(p, TOK_AMP)) {
        ts->kind = TS_REF;
        ts->is_mut = match_tok(p, TOK_KW_MUT);
        ts->inner = parse_typespec(p);
    } else if (match_tok(p, TOK_STAR)) {
        ts->kind = TS_PTR;
        ts->is_mut = match_tok(p, TOK_KW_MUT);
        ts->inner = parse_typespec(p);
    } else if (match_tok(p, TOK_LBRACKET)) {
        if (match_tok(p, TOK_RBRACKET)) {
            ts->kind = TS_SLICE;
            ts->inner = parse_typespec(p);
        } else {
            const Token *len_tok = expect(p, TOK_INT_LIT, "array length");
            ts->kind = TS_ARRAY;
            ts->array_len = (size_t)len_tok->int_val;
            expect(p, TOK_RBRACKET, "']'");
            ts->inner = parse_typespec(p);
        }
    } else if (is_prim_type_tok(peek(p)->kind)) {
        const Token *t = advance(p);
        ts->kind = TS_PRIM;
        ts->prim = tok_to_prim(t->kind);
    } else if (check(p, TOK_IDENT)) {
        const Token *t = advance(p);
        ts->kind = TS_IDENT;
        ts->name = xstrndup(t->text, t->len);
        if (match_tok(p, TOK_LT)) {
            size_t cap = 4;
            ts->type_args = xmalloc(cap * sizeof(TypeSpec *));
            while (!check(p, TOK_GT) && !check(p, TOK_EOF)) {
                if (ts->type_arg_count >= cap) {
                    cap = parser_grow_capacity(cap, sizeof(TypeSpec *));
                    ts->type_args = xrealloc(ts->type_args, cap * sizeof(TypeSpec *));
                }
                ts->type_args[ts->type_arg_count++] = parse_typespec(p);
                if (!match_tok(p, TOK_COMMA)) break;
            }
            expect(p, TOK_GT, "'>'");
        }
    } else {
        worst_error(peek(p)->loc, "expected type");
        advance(p);
    }
    p->depth--;
    return ts;
}

static Expr *parse_expr(Parser *p);
static Stmt *parse_block(Parser *p);
static Stmt *parse_stmt(Parser *p);

static Expr *new_expr(ExprKind k, SrcLoc loc) {
    Expr *e = xcalloc(1, sizeof(Expr));
    e->kind = k;
    e->loc = loc;
    return e;
}

static bool looks_like_struct_lit(Parser *p) {
    /* Lookahead after IDENT `{`: either `}` or `IDENT :` */
    if (!check(p, TOK_LBRACE)) return false;
    const Token *t1 = peek_n(p, 1);
    if (t1->kind == TOK_RBRACE) return true;
    const Token *t2 = peek_n(p, 2);
    return (t1->kind == TOK_IDENT && t2->kind == TOK_COLON);
}

static Expr *parse_primary(Parser *p) {
    if (p->depth >= MAX_PARSE_DEPTH) {
        worst_error(peek(p)->loc, "maximum expression nesting depth exceeded");
        advance(p);
        return new_expr(EXPR_INT, peek(p)->loc);
    }
    p->depth++;
    const Token *t = peek(p);
    Expr *res = NULL;

    if (t->kind == TOK_INT_LIT) {
        advance(p);
        res = new_expr(EXPR_INT, t->loc);
        res->u.int_val = t->int_val;
    } else if (t->kind == TOK_FLOAT_LIT) {
        advance(p);
        res = new_expr(EXPR_FLOAT, t->loc);
        res->u.float_val = t->float_val;
    } else if (t->kind == TOK_KW_TRUE || t->kind == TOK_KW_FALSE) {
        advance(p);
        res = new_expr(EXPR_BOOL, t->loc);
        res->u.bool_val = (t->kind == TOK_KW_TRUE);
    } else if (t->kind == TOK_STR_LIT) {
        advance(p);
        res = new_expr(EXPR_STR, t->loc);
        res->u.str_val = xstrdup(t->str_val ? t->str_val : "");
    } else if (t->kind == TOK_KW_SIZEOF) {
        advance(p);
        expect(p, TOK_LPAREN, "'('");
        res = new_expr(EXPR_SIZEOF, t->loc);
        res->u.size_of.target = parse_typespec(p);
        expect(p, TOK_RPAREN, "')'");
    } else if (t->kind == TOK_LPAREN) {
        advance(p);
        res = parse_expr(p);
        expect(p, TOK_RPAREN, "')'");
    } else if (t->kind == TOK_LBRACKET) {
        advance(p);
        res = new_expr(EXPR_ARRAY_LIT, t->loc);
        size_t cap = 8;
        res->u.array_lit.elems = xmalloc(cap * sizeof(Expr *));
        while (!check(p, TOK_RBRACKET) && !check(p, TOK_EOF)) {
            if (res->u.array_lit.elem_count >= cap) {
                cap = parser_grow_capacity(cap, sizeof(Expr *));
                res->u.array_lit.elems = xrealloc(res->u.array_lit.elems, cap * sizeof(Expr *));
            }
            res->u.array_lit.elems[res->u.array_lit.elem_count++] = parse_expr(p);
            if (!match_tok(p, TOK_COMMA)) break;
        }
        expect(p, TOK_RBRACKET, "']'");
    } else if (t->kind == TOK_IDENT) {
        advance(p);
        char *name = xstrndup(t->text, t->len);
        if (match_tok(p, TOK_COLONCOLON)) {
            const Token *v = expect(p, TOK_IDENT, "variant name");
            res = new_expr(EXPR_ENUM_INIT, t->loc);
            res->u.enum_init.enum_name = name;
            res->u.enum_init.variant_name = xstrndup(v->text, v->len);
            if (match_tok(p, TOK_LPAREN)) {
                res->u.enum_init.payload = parse_expr(p);
                expect(p, TOK_RPAREN, "')'");
            }
        } else if (looks_like_struct_lit(p)) {
            advance(p); /* { */
            res = new_expr(EXPR_STRUCT_LIT, t->loc);
            res->u.struct_lit.name = name;
            size_t cap = 8;
            res->u.struct_lit.fields = xmalloc(cap * sizeof(FieldInit));
            while (!check(p, TOK_RBRACE) && !check(p, TOK_EOF)) {
                const Token *fn = expect(p, TOK_IDENT, "field name");
                expect(p, TOK_COLON, "':'");
                Expr *fv = parse_expr(p);
                if (res->u.struct_lit.field_count >= cap) {
                    cap = parser_grow_capacity(cap, sizeof(FieldInit));
                    res->u.struct_lit.fields = xrealloc(res->u.struct_lit.fields, cap * sizeof(FieldInit));
                }
                res->u.struct_lit.fields[res->u.struct_lit.field_count].name = xstrndup(fn->text, fn->len);
                res->u.struct_lit.fields[res->u.struct_lit.field_count].val = fv;
                res->u.struct_lit.field_count++;
                if (!match_tok(p, TOK_COMMA)) break;
            }
            expect(p, TOK_RBRACE, "'}'");
        } else {
            res = new_expr(EXPR_IDENT, t->loc);
            res->u.ident.name = name;
        }
    } else {
        worst_error(t->loc, "unexpected token in expression");
        advance(p);
        res = new_expr(EXPR_INT, t->loc);
    }

    p->depth--;
    return res;
}

static Expr *parse_postfix(Parser *p) {
    Expr *e = parse_primary(p);
    for (;;) {
        SrcLoc loc = peek(p)->loc;
        if (match_tok(p, TOK_LPAREN)) {
            Expr *call = new_expr(EXPR_CALL, loc);
            call->u.call.callee = e;
            size_t cap = 8;
            call->u.call.args = xmalloc(cap * sizeof(Expr *));
            while (!check(p, TOK_RPAREN) && !check(p, TOK_EOF)) {
                if (call->u.call.arg_count >= cap) {
                    cap = parser_grow_capacity(cap, sizeof(Expr *));
                    call->u.call.args = xrealloc(call->u.call.args, cap * sizeof(Expr *));
                }
                call->u.call.args[call->u.call.arg_count++] = parse_expr(p);
                if (!match_tok(p, TOK_COMMA)) break;
            }
            expect(p, TOK_RPAREN, "')'");
            e = call;
        } else if (match_tok(p, TOK_DOT)) {
            const Token *fn = expect(p, TOK_IDENT, "field or method name");
            char *fname = xstrndup(fn->text, fn->len);
            if (match_tok(p, TOK_LPAREN)) {
                Expr *mc = new_expr(EXPR_METHOD_CALL, loc);
                mc->u.mcall.recv = e;
                mc->u.mcall.method = fname;
                size_t cap = 8;
                mc->u.mcall.args = xmalloc(cap * sizeof(Expr *));
                while (!check(p, TOK_RPAREN) && !check(p, TOK_EOF)) {
                    if (mc->u.mcall.arg_count >= cap) {
                        cap = parser_grow_capacity(cap, sizeof(Expr *));
                        mc->u.mcall.args = xrealloc(mc->u.mcall.args, cap * sizeof(Expr *));
                    }
                    mc->u.mcall.args[mc->u.mcall.arg_count++] = parse_expr(p);
                    if (!match_tok(p, TOK_COMMA)) break;
                }
                expect(p, TOK_RPAREN, "')'");
                e = mc;
            } else {
                Expr *fe = new_expr(EXPR_FIELD, loc);
                fe->u.field.obj = e;
                fe->u.field.field = fname;
                e = fe;
            }
        } else if (match_tok(p, TOK_LBRACKET)) {
            Expr *first = parse_expr(p);
            if (match_tok(p, TOK_DOTDOT)) {
                Expr *hi = parse_expr(p);
                expect(p, TOK_RBRACKET, "']'");
                Expr *sl = new_expr(EXPR_SLICE, loc);
                sl->u.slice.arr = e;
                sl->u.slice.lo = first;
                sl->u.slice.hi = hi;
                e = sl;
            } else {
                expect(p, TOK_RBRACKET, "']'");
                Expr *ix = new_expr(EXPR_INDEX, loc);
                ix->u.index.arr = e;
                ix->u.index.idx = first;
                e = ix;
            }
        } else if (match_tok(p, TOK_KW_AS)) {
            Expr *ce = new_expr(EXPR_CAST, loc);
            ce->u.cast.expr = e;
            ce->u.cast.target = parse_typespec(p);
            e = ce;
        } else {
            break;
        }
    }
    return e;
}

static Expr *parse_unary(Parser *p) {
    if (p->depth >= MAX_PARSE_DEPTH) {
        worst_error(peek(p)->loc, "maximum unary nesting depth exceeded");
        return parse_postfix(p);
    }
    const Token *t = peek(p);
    if (t->kind == TOK_MINUS || t->kind == TOK_BANG || t->kind == TOK_TILDE ||
        t->kind == TOK_STAR || t->kind == TOK_AMP) {
        advance(p);
        if (t->kind == TOK_AMP && match_tok(p, TOK_KW_MUT)) {
            Expr *u = new_expr(EXPR_UNARY, t->loc);
            u->u.unary.op = TOK_KW_MUT; /* &mut */
            p->depth++;
            u->u.unary.rhs = parse_unary(p);
            p->depth--;
            return u;
        }
        Expr *u = new_expr(EXPR_UNARY, t->loc);
        u->u.unary.op = t->kind;
        p->depth++;
        u->u.unary.rhs = parse_unary(p);
        p->depth--;
        return u;
    }
    return parse_postfix(p);
}

static int get_bin_prec(TokenKind k) {
    switch (k) {
        case TOK_OROR:    return 1;
        case TOK_ANDAND:  return 2;
        case TOK_PIPE:    return 3;
        case TOK_CARET:   return 4;
        case TOK_AMP:     return 5;
        case TOK_EQEQ:
        case TOK_NEQ:     return 6;
        case TOK_LT:
        case TOK_LE:
        case TOK_GT:
        case TOK_GE:      return 7;
        case TOK_SHL:
        case TOK_SHR:     return 8;
        case TOK_PLUS:
        case TOK_MINUS:   return 9;
        case TOK_STAR:
        case TOK_SLASH:
        case TOK_PERCENT: return 10;
        default:          return -1;
    }
}

static Expr *parse_binop(Parser *p, int min_prec) {
    Expr *lhs = parse_unary(p);
    for (;;) {
        TokenKind op = peek(p)->kind;
        int prec = get_bin_prec(op);
        if (prec < min_prec) break;
        SrcLoc loc = peek(p)->loc;
        advance(p);
        Expr *rhs = parse_binop(p, prec + 1);
        Expr *b = new_expr(EXPR_BINARY, loc);
        b->u.binary.op = op;
        b->u.binary.lhs = lhs;
        b->u.binary.rhs = rhs;
        lhs = b;
    }
    return lhs;
}

static Expr *parse_expr(Parser *p) {
    if (p->depth >= MAX_PARSE_DEPTH) {
        worst_error(peek(p)->loc, "maximum expression depth exceeded");
        return new_expr(EXPR_INT, peek(p)->loc);
    }
    p->depth++;
    Expr *lhs = parse_binop(p, 1);
    TokenKind k = peek(p)->kind;
    if (k == TOK_EQ || k == TOK_PLUSEQ || k == TOK_MINUSEQ ||
        k == TOK_STAREQ || k == TOK_SLASHEQ) {
        SrcLoc loc = peek(p)->loc;
        advance(p);
        Expr *rhs = parse_expr(p);
        Expr *a = new_expr(EXPR_ASSIGN, loc);
        a->u.assign.op = k;
        a->u.assign.lhs = lhs;
        a->u.assign.rhs = rhs;
        p->depth--;
        return a;
    }
    p->depth--;
    return lhs;
}

static Stmt *new_stmt(StmtKind k, SrcLoc loc) {
    Stmt *s = xcalloc(1, sizeof(Stmt));
    s->kind = k;
    s->loc = loc;
    return s;
}

static Stmt *parse_block(Parser *p) {
    SrcLoc loc = peek(p)->loc;
    expect(p, TOK_LBRACE, "'{'");
    Stmt *blk = new_stmt(STMT_BLOCK, loc);
    size_t cap = 16;
    blk->u.block.stmts = xmalloc(cap * sizeof(Stmt *));
    while (!check(p, TOK_RBRACE) && !check(p, TOK_EOF)) {
        if (blk->u.block.count >= cap) {
            cap = parser_grow_capacity(cap, sizeof(Stmt *));
            blk->u.block.stmts = xrealloc(blk->u.block.stmts, cap * sizeof(Stmt *));
        }
        blk->u.block.stmts[blk->u.block.count++] = parse_stmt(p);
    }
    expect(p, TOK_RBRACE, "'}'");
    return blk;
}

static Stmt *parse_stmt(Parser *p) {
    if (p->depth >= MAX_PARSE_DEPTH) {
        worst_error(peek(p)->loc, "maximum statement nesting depth exceeded");
        sync_stmt(p);
        return new_stmt(STMT_BLOCK, peek(p)->loc);
    }
    p->depth++;
    SrcLoc loc = peek(p)->loc;
    Stmt *res = NULL;

    if (check(p, TOK_LBRACE)) {
        res = parse_block(p);
    } else if (match_tok(p, TOK_KW_LET)) {
        res = new_stmt(STMT_LET, loc);
        res->u.let.is_mut = match_tok(p, TOK_KW_MUT);
        const Token *name = expect(p, TOK_IDENT, "variable name");
        res->u.let.name = xstrndup(name->text, name->len);
        if (match_tok(p, TOK_COLON)) {
            res->u.let.ts = parse_typespec(p);
        }
        expect(p, TOK_EQ, "'='");
        res->u.let.init = parse_expr(p);
        expect(p, TOK_SEMI, "';'");
    } else if (match_tok(p, TOK_KW_RETURN)) {
        res = new_stmt(STMT_RETURN, loc);
        if (!check(p, TOK_SEMI)) {
            res->u.ret.expr = parse_expr(p);
        }
        expect(p, TOK_SEMI, "';'");
    } else if (match_tok(p, TOK_KW_BREAK)) {
        res = new_stmt(STMT_BREAK, loc);
        expect(p, TOK_SEMI, "';'");
    } else if (match_tok(p, TOK_KW_CONTINUE)) {
        res = new_stmt(STMT_CONTINUE, loc);
        expect(p, TOK_SEMI, "';'");
    } else if (match_tok(p, TOK_KW_DEFER)) {
        res = new_stmt(STMT_DEFER, loc);
        res->u.defer.stmt = parse_stmt(p);
    } else if (match_tok(p, TOK_KW_UNSAFE)) {
        res = new_stmt(STMT_UNSAFE, loc);
        res->u.unsafe_blk.body = parse_block(p);
    } else if (match_tok(p, TOK_KW_IF)) {
        res = new_stmt(STMT_IF, loc);
        res->u.ifs.cond = parse_expr(p);
        res->u.ifs.then_br = parse_block(p);
        if (match_tok(p, TOK_KW_ELSE)) {
            if (check(p, TOK_KW_IF)) {
                res->u.ifs.else_br = parse_stmt(p);
            } else {
                res->u.ifs.else_br = parse_block(p);
            }
        }
    } else if (match_tok(p, TOK_KW_WHILE)) {
        res = new_stmt(STMT_WHILE, loc);
        res->u.whiles.cond = parse_expr(p);
        res->u.whiles.body = parse_block(p);
    } else if (match_tok(p, TOK_KW_FOR)) {
        res = new_stmt(STMT_FOR, loc);
        const Token *v = expect(p, TOK_IDENT, "loop variable");
        res->u.fors.var = xstrndup(v->text, v->len);
        expect(p, TOK_KW_IN, "'in'");
        res->u.fors.lo = parse_expr(p);
        expect(p, TOK_DOTDOT, "'..'");
        res->u.fors.hi = parse_expr(p);
        res->u.fors.body = parse_block(p);
    } else if (match_tok(p, TOK_KW_MATCH)) {
        res = new_stmt(STMT_MATCH, loc);
        res->u.match.scrutinee = parse_expr(p);
        expect(p, TOK_LBRACE, "'{'");
        size_t cap = 8;
        res->u.match.arms = xmalloc(cap * sizeof(MatchArm));
        while (!check(p, TOK_RBRACE) && !check(p, TOK_EOF)) {
            if (res->u.match.arm_count >= cap) {
                cap = parser_grow_capacity(cap, sizeof(MatchArm));
                res->u.match.arms = xrealloc(res->u.match.arms, cap * sizeof(MatchArm));
            }
            MatchArm *arm = &res->u.match.arms[res->u.match.arm_count++];
            memset(arm, 0, sizeof(*arm));
            if (match_tok(p, TOK_UNDERSCORE)) {
                arm->is_wildcard = true;
            } else {
                const Token *en = expect(p, TOK_IDENT, "enum or variant name");
                char *first = xstrndup(en->text, en->len);
                if (match_tok(p, TOK_COLONCOLON)) {
                    const Token *vn = expect(p, TOK_IDENT, "variant name");
                    arm->enum_name = first;
                    arm->variant_name = xstrndup(vn->text, vn->len);
                } else {
                    arm->variant_name = first;
                }
                if (match_tok(p, TOK_LPAREN)) {
                    const Token *bn = expect(p, TOK_IDENT, "binding name");
                    arm->bind_name = xstrndup(bn->text, bn->len);
                    expect(p, TOK_RPAREN, "')'");
                }
            }
            expect(p, TOK_FATARROW, "'=>'");
            if (check(p, TOK_LBRACE)) {
                arm->body = parse_block(p);
            } else {
                Stmt *es = new_stmt(STMT_EXPR, peek(p)->loc);
                es->u.expr.expr = parse_expr(p);
                match_tok(p, TOK_COMMA);
                arm->body = es;
            }
            match_tok(p, TOK_COMMA);
        }
        expect(p, TOK_RBRACE, "'}'");
    } else {
        res = new_stmt(STMT_EXPR, loc);
        res->u.expr.expr = parse_expr(p);
        if (!match_tok(p, TOK_SEMI)) {
            worst_error(peek(p)->loc, "expected ';'");
            sync_stmt(p);
        }
    }

    p->depth--;
    return res;
}

static FnDecl parse_fn_decl(Parser *p, const char *impl_type, bool is_pub, bool is_extern) {
    FnDecl fn = {0};
    fn.loc = peek(p)->loc;
    fn.impl_type = impl_type ? xstrdup(impl_type) : NULL;
    fn.is_pub = is_pub;
    fn.is_extern = is_extern;

    const Token *name = expect(p, TOK_IDENT, "function name");
    fn.name = xstrndup(name->text, name->len);

    if (match_tok(p, TOK_LT)) {
        size_t cap = 4;
        fn.type_params = xmalloc(cap * sizeof(char *));
        while (!check(p, TOK_GT) && !check(p, TOK_EOF)) {
            const Token *tp = expect(p, TOK_IDENT, "type parameter");
            if (fn.type_param_count >= cap) {
                cap = parser_grow_capacity(cap, sizeof(char *));
                fn.type_params = xrealloc(fn.type_params, cap * sizeof(char *));
            }
            fn.type_params[fn.type_param_count++] = xstrndup(tp->text, tp->len);
            if (!match_tok(p, TOK_COMMA)) break;
        }
        expect(p, TOK_GT, "'>'");
    }

    expect(p, TOK_LPAREN, "'('");
    size_t pcap = 8;
    fn.params = xmalloc(pcap * sizeof(Param));
    while (!check(p, TOK_RPAREN) && !check(p, TOK_EOF)) {
        const Token *pn = expect(p, TOK_IDENT, "parameter name");
        expect(p, TOK_COLON, "':'");
        TypeSpec *pts = parse_typespec(p);
        if (fn.param_count >= pcap) {
            pcap = parser_grow_capacity(pcap, sizeof(Param));
            fn.params = xrealloc(fn.params, pcap * sizeof(Param));
        }
        fn.params[fn.param_count].name = xstrndup(pn->text, pn->len);
        fn.params[fn.param_count].ts = pts;
        fn.params[fn.param_count].resolved_type = NULL;
        fn.param_count++;
        if (!match_tok(p, TOK_COMMA)) break;
    }
    expect(p, TOK_RPAREN, "')'");

    if (match_tok(p, TOK_ARROW)) {
        fn.ret_ts = parse_typespec(p);
    }

    if (is_extern) {
        expect(p, TOK_SEMI, "';'");
    } else {
        fn.body = parse_block(p);
    }
    return fn;
}

Program *parse_program(const TokenList *tokens) {
    Parser parser = {tokens->items, tokens->count, 0, 0};
    Parser *p = &parser;
    Program *prog = xcalloc(1, sizeof(Program));
    size_t sc = 0, ec = 0, cc = 0, fc = 0, ic = 0;

    while (!check(p, TOK_EOF)) {
        bool is_pub = match_tok(p, TOK_KW_PUB);
        if (match_tok(p, TOK_KW_MODULE)) {
            const Token *mn = expect(p, TOK_IDENT, "module name");
            prog->module_name = xstrndup(mn->text, mn->len);
            expect(p, TOK_SEMI, "';'");
        } else if (match_tok(p, TOK_KW_IMPORT)) {
            const Token *in = expect(p, TOK_IDENT, "import name");
            if (prog->import_count >= ic) {
                ic = parser_grow_capacity(ic, sizeof(char *));
                prog->imports = xrealloc(prog->imports, ic * sizeof(char *));
            }
            prog->imports[prog->import_count++] = xstrndup(in->text, in->len);
            expect(p, TOK_SEMI, "';'");
        } else if (match_tok(p, TOK_KW_CONST)) {
            ConstDecl cd = {0};
            cd.loc = peek(p)->loc;
            const Token *cn = expect(p, TOK_IDENT, "const name");
            cd.name = xstrndup(cn->text, cn->len);
            expect(p, TOK_COLON, "':'");
            cd.ts = parse_typespec(p);
            expect(p, TOK_EQ, "'='");
            cd.init = parse_expr(p);
            expect(p, TOK_SEMI, "';'");
            if (prog->const_count >= cc) {
                cc = parser_grow_capacity(cc, sizeof(ConstDecl));
                prog->consts = xrealloc(prog->consts, cc * sizeof(ConstDecl));
            }
            prog->consts[prog->const_count++] = cd;
        } else if (check(p, TOK_KW_OWN) || check(p, TOK_KW_STRUCT)) {
            bool is_own = match_tok(p, TOK_KW_OWN);
            expect(p, TOK_KW_STRUCT, "'struct'");
            StructDecl sd = {0};
            sd.loc = peek(p)->loc;
            sd.is_own = is_own;
            const Token *sn = expect(p, TOK_IDENT, "struct name");
            sd.name = xstrndup(sn->text, sn->len);
            expect(p, TOK_LBRACE, "'{'");
            size_t fcap = 8;
            sd.fields = xmalloc(fcap * sizeof(*sd.fields));
            while (!check(p, TOK_RBRACE) && !check(p, TOK_EOF)) {
                const Token *fn = expect(p, TOK_IDENT, "field name");
                expect(p, TOK_COLON, "':'");
                TypeSpec *fts = parse_typespec(p);
                if (sd.field_count >= fcap) {
                    fcap = parser_grow_capacity(fcap, sizeof(*sd.fields));
                    sd.fields = xrealloc(sd.fields, fcap * sizeof(*sd.fields));
                }
                sd.fields[sd.field_count].name = xstrndup(fn->text, fn->len);
                sd.fields[sd.field_count].ts = fts;
                sd.field_count++;
                if (!match_tok(p, TOK_COMMA)) break;
            }
            expect(p, TOK_RBRACE, "'}'");
            if (prog->struct_count >= sc) {
                sc = parser_grow_capacity(sc, sizeof(StructDecl));
                prog->structs = xrealloc(prog->structs, sc * sizeof(StructDecl));
            }
            prog->structs[prog->struct_count++] = sd;
        } else if (match_tok(p, TOK_KW_ENUM)) {
            EnumDecl ed = {0};
            ed.loc = peek(p)->loc;
            const Token *en = expect(p, TOK_IDENT, "enum name");
            ed.name = xstrndup(en->text, en->len);
            expect(p, TOK_LBRACE, "'{'");
            size_t vcap = 8;
            ed.variants = xmalloc(vcap * sizeof(*ed.variants));
            while (!check(p, TOK_RBRACE) && !check(p, TOK_EOF)) {
                const Token *vn = expect(p, TOK_IDENT, "variant name");
                TypeSpec *pts = NULL;
                if (match_tok(p, TOK_LPAREN)) {
                    pts = parse_typespec(p);
                    expect(p, TOK_RPAREN, "')'");
                }
                if (ed.variant_count >= vcap) {
                    vcap = parser_grow_capacity(vcap, sizeof(*ed.variants));
                    ed.variants = xrealloc(ed.variants, vcap * sizeof(*ed.variants));
                }
                ed.variants[ed.variant_count].name = xstrndup(vn->text, vn->len);
                ed.variants[ed.variant_count].payload = pts;
                ed.variant_count++;
                if (!match_tok(p, TOK_COMMA)) break;
            }
            expect(p, TOK_RBRACE, "'}'");
            if (prog->enum_count >= ec) {
                ec = parser_grow_capacity(ec, sizeof(EnumDecl));
                prog->enums = xrealloc(prog->enums, ec * sizeof(EnumDecl));
            }
            prog->enums[prog->enum_count++] = ed;
        } else if (match_tok(p, TOK_KW_IMPL)) {
            const Token *tn = expect(p, TOK_IDENT, "type name");
            char *tname = xstrndup(tn->text, tn->len);
            expect(p, TOK_LBRACE, "'{'");
            while (!check(p, TOK_RBRACE) && !check(p, TOK_EOF)) {
                bool mpub = match_tok(p, TOK_KW_PUB);
                expect(p, TOK_KW_FN, "'fn'");
                FnDecl m = parse_fn_decl(p, tname, mpub, false);
                if (prog->fn_count >= fc) {
                    fc = parser_grow_capacity(fc, sizeof(FnDecl));
                    prog->fns = xrealloc(prog->fns, fc * sizeof(FnDecl));
                }
                prog->fns[prog->fn_count++] = m;
            }
            expect(p, TOK_RBRACE, "'}'");
            free(tname);
        } else if (match_tok(p, TOK_KW_EXTERN)) {
            const Token *abi = expect(p, TOK_STR_LIT, "ABI string (e.g. \"C\")");
            (void)abi;
            expect(p, TOK_KW_FN, "'fn'");
            FnDecl fn = parse_fn_decl(p, NULL, is_pub, true);
            if (prog->fn_count >= fc) {
                fc = parser_grow_capacity(fc, sizeof(FnDecl));
                prog->fns = xrealloc(prog->fns, fc * sizeof(FnDecl));
            }
            prog->fns[prog->fn_count++] = fn;
        } else if (match_tok(p, TOK_KW_FN)) {
            FnDecl fn = parse_fn_decl(p, NULL, is_pub, false);
            if (prog->fn_count >= fc) {
                fc = parser_grow_capacity(fc, sizeof(FnDecl));
                prog->fns = xrealloc(prog->fns, fc * sizeof(FnDecl));
            }
            prog->fns[prog->fn_count++] = fn;
        } else {
            worst_error(peek(p)->loc, "unexpected top-level token");
            advance(p);
        }
    }
    return prog;
}
