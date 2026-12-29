#include <stdarg.h>
#include "worst.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static size_t sema_grow_capacity(size_t current, size_t initial, size_t element_size) {
    if (element_size == 0 || current > SIZE_MAX / element_size ||
        (current != 0 && current > SIZE_MAX / 2)) {
        fprintf(stderr, "fatal: semantic table capacity overflow\\n");
        exit(1);
    }
    size_t next = current == 0 ? initial : current * 2;
    if (next == 0 || next > SIZE_MAX / element_size) {
        fprintf(stderr, "fatal: semantic table capacity overflow\\n");
        exit(1);
    }
    return next;
}

/* =========================================================================
 * Type Constructors & Queries
 * ========================================================================= */
static Type *prim_cache[TY_ERROR + 1];

Type *type_prim(TypeKind kind) {
    if (kind >= 0 && kind <= TY_ERROR && prim_cache[kind]) {
        return prim_cache[kind];
    }
    Type *t = xcalloc(1, sizeof(Type));
    t->kind = kind;
    t->resolved = true;
    switch (kind) {
        case TY_VOID:  t->size = 0;  t->align = 1; break;
        case TY_BOOL:
        case TY_I8:
        case TY_U8:    t->size = 1;  t->align = 1; break;
        case TY_I16:
        case TY_U16:   t->size = 2;  t->align = 2; break;
        case TY_I32:
        case TY_U32:
        case TY_F32:   t->size = 4;  t->align = 4; break;
        case TY_I64:
        case TY_U64:
        case TY_USIZE:
        case TY_F64:   t->size = 8;  t->align = 8; break;
        case TY_STR:   t->size = 16; t->align = 8; break; /* { ptr, len } */
        default:       t->size = 8;  t->align = 8; break;
    }
    if (kind >= 0 && kind <= TY_ERROR) prim_cache[kind] = t;
    return t;
}

Type *type_ptr(Type *elem, bool is_mut) {
    Type *t = xcalloc(1, sizeof(Type));
    t->kind = TY_PTR;
    t->elem = elem;
    t->is_mut = is_mut;
    t->size = 8;
    t->align = 8;
    t->resolved = true;
    return t;
}

Type *type_ref(Type *elem, bool is_mut) {
    Type *t = xcalloc(1, sizeof(Type));
    t->kind = TY_REF;
    t->elem = elem;
    t->is_mut = is_mut;
    t->size = 8;
    t->align = 8;
    t->resolved = true;
    return t;
}

Type *type_array(Type *elem, size_t len) {
    Type *t = xcalloc(1, sizeof(Type));
    t->kind = TY_ARRAY;
    t->elem = elem;
    t->array_len = len;
    t->is_own = elem->is_own;
    t->align = elem->align ? elem->align : 1;
    if (elem->size != 0 && len > SIZE_MAX / elem->size) {
        fprintf(stderr, "fatal: array type size overflow\\n");
        exit(1);
    }
    t->size = elem->size * len;
    t->resolved = true;
    return t;
}

Type *type_slice(Type *elem) {
    Type *t = xcalloc(1, sizeof(Type));
    t->kind = TY_SLICE;
    t->elem = elem;
    t->size = 16; /* { ptr, len } */
    t->align = 8;
    t->resolved = true;
    return t;
}

Type *type_struct(const char *name, bool is_own) {
    Type *t = xcalloc(1, sizeof(Type));
    t->kind = TY_STRUCT;
    t->name = xstrdup(name);
    t->is_own = is_own;
    return t;
}

Type *type_enum(const char *name) {
    Type *t = xcalloc(1, sizeof(Type));
    t->kind = TY_ENUM;
    t->name = xstrdup(name);
    return t;
}

Type *type_generic(const char *name) {
    Type *t = xcalloc(1, sizeof(Type));
    t->kind = TY_GENERIC;
    t->name = xstrdup(name);
    t->size = 8;
    t->align = 8;
    t->resolved = true;
    return t;
}

bool type_is_int(const Type *t) {
    if (!t) return false;
    return t->kind >= TY_I8 && t->kind <= TY_USIZE;
}

bool type_is_float(const Type *t) {
    if (!t) return false;
    return t->kind == TY_F32 || t->kind == TY_F64;
}

bool type_is_numeric(const Type *t) {
    return type_is_int(t) || type_is_float(t);
}

bool type_is_copy(const Type *t) {
    if (!t) return true;
    if (t->is_own) return false;
    if (t->kind == TY_REF && t->is_mut) return false; /* &mut T is linear/move-only */
    return true;
}

bool type_equals(const Type *a, const Type *b) {
    if (a == b) return true;
    if (!a || !b) return false;
    if (a->kind == TY_ERROR || b->kind == TY_ERROR) return true;
    if (a->kind != b->kind) return false;
    switch (a->kind) {
        case TY_PTR:
        case TY_REF:
            return a->is_mut == b->is_mut && type_equals(a->elem, b->elem);
        case TY_ARRAY:
            return a->array_len == b->array_len && type_equals(a->elem, b->elem);
        case TY_SLICE:
            return type_equals(a->elem, b->elem);
        case TY_STRUCT:
        case TY_ENUM:
        case TY_GENERIC:
            return strcmp(a->name, b->name) == 0;
        default:
            return true;
    }
}

const char *type_to_str(const Type *t) {
    if (!t) return "<null>";
    switch (t->kind) {
        case TY_VOID: return "void";
        case TY_BOOL: return "bool";
        case TY_I8: return "i8";
        case TY_I16: return "i16";
        case TY_I32: return "i32";
        case TY_I64: return "i64";
        case TY_U8: return "u8";
        case TY_U16: return "u16";
        case TY_U32: return "u32";
        case TY_U64: return "u64";
        case TY_USIZE: return "usize";
        case TY_F32: return "f32";
        case TY_F64: return "f64";
        case TY_STR: return "str";
        case TY_PTR: return t->is_mut ? "*mut ..." : "*...";
        case TY_REF: return t->is_mut ? "&mut ..." : "&...";
        case TY_ARRAY: return "[N]...";
        case TY_SLICE: return "[]...";
        case TY_STRUCT:
        case TY_ENUM:
        case TY_GENERIC:
            return t->name ? t->name : "<named>";
        default: return "<error>";
    }
}

/* =========================================================================
 * Symbol Tables & Ownership/Borrow State
 * ========================================================================= */
typedef enum {
    OWN_ALIVE = 0,
    OWN_MOVED
} OwnState;

typedef struct {
    char *name;
    Type *type;
    bool is_mut;
    bool is_const;
    int scope_depth;
    OwnState own_state;
    int shared_borrows; /* active &T borrows in current scope */
    int mut_borrows;    /* active &mut T borrows in current scope */
    char *borrowed_from; /* if this var is a reference borrowing another var */
    bool borrow_is_mut;
    int loop_depth;
} VarSym;

typedef struct {
    char *name;
    Type *type;
} TypeEntry;

typedef struct {
    char *full_name; /* e.g. "Point__sum" or "fib" */
    FnDecl *decl;
    Type *ret_type;
    Type **param_types;
    size_t param_count;
} FnSig;

typedef struct {
    Program *prog;
    TypeEntry *types;
    size_t type_count;
    FnSig *fns;
    size_t fn_count;
    VarSym *vars;
    size_t var_count;
    size_t var_cap;
    int scope_depth;
    int loop_depth;
    int unsafe_depth;
    bool checking_place;
    Type *cur_ret_type;
} Sema;

static void add_type(Sema *s, const char *name, Type *t) {
    if (s->type_count == SIZE_MAX / sizeof(TypeEntry)) {
        fprintf(stderr, "fatal: too many semantic types\\n");
        exit(1);
    }
    s->types = xrealloc(s->types, (s->type_count + 1) * sizeof(TypeEntry));
    s->types[s->type_count].name = xstrdup(name);
    s->types[s->type_count].type = t;
    s->type_count++;
}

static Type *lookup_type(Sema *s, const char *name) {
    for (size_t i = 0; i < s->type_count; i++) {
        if (strcmp(s->types[i].name, name) == 0) return s->types[i].type;
    }
    return NULL;
}

static FnSig *lookup_fn(Sema *s, const char *name) {
    for (size_t i = 0; i < s->fn_count; i++) {
        if (strcmp(s->fns[i].full_name, name) == 0) return &s->fns[i];
    }
    return NULL;
}

static void push_scope(Sema *s) {
    s->scope_depth++;
}

static void pop_scope(Sema *s) {
    while (s->var_count > 0 && s->vars[s->var_count - 1].scope_depth == s->scope_depth) {
        VarSym *v = &s->vars[s->var_count - 1];
        /* Release any borrow held by this reference variable */
        if (v->borrowed_from) {
            for (size_t i = s->var_count - 1; i > 0; i--) {
                VarSym *target = &s->vars[i - 1];
                if (strcmp(target->name, v->borrowed_from) == 0) {
                    if (v->borrow_is_mut && target->mut_borrows > 0) target->mut_borrows--;
                    if (!v->borrow_is_mut && target->shared_borrows > 0) target->shared_borrows--;
                    break;
                }
            }
        }
        s->var_count--;
    }
    s->scope_depth--;
}

static VarSym *push_var(Sema *s, const char *name, Type *t, bool is_mut, bool is_const) {
    if (s->var_count >= s->var_cap) {
        s->var_cap = sema_grow_capacity(s->var_cap, 64, sizeof(VarSym));
        s->vars = xrealloc(s->vars, s->var_cap * sizeof(VarSym));
    }
    VarSym *v = &s->vars[s->var_count++];
    memset(v, 0, sizeof(*v));
    v->name = xstrdup(name);
    v->type = t;
    v->is_mut = is_mut;
    v->is_const = is_const;
    v->scope_depth = s->scope_depth;
    v->own_state = OWN_ALIVE;
    v->loop_depth = s->loop_depth;
    return v;
}

static VarSym *lookup_var(Sema *s, const char *name) {
    for (size_t i = s->var_count; i > 0; i--) {
        if (strcmp(s->vars[i - 1].name, name) == 0) return &s->vars[i - 1];
    }
    return NULL;
}

static Type *resolve_ts(Sema *s, TypeSpec *ts) {
    if (!ts) return type_prim(TY_VOID);
    switch (ts->kind) {
        case TS_PRIM: return type_prim(ts->prim);
        case TS_PTR:  return type_ptr(resolve_ts(s, ts->inner), ts->is_mut);
        case TS_REF:  return type_ref(resolve_ts(s, ts->inner), ts->is_mut);
        case TS_ARRAY: {
            Type *elem = resolve_ts(s, ts->inner);
            if (elem->size != 0 && ts->array_len > SIZE_MAX / elem->size) {
                worst_error(ts->loc, "array type size overflows the target address space");
                return type_prim(TY_ERROR);
            }
            return type_array(elem, ts->array_len);
        }
        case TS_SLICE: return type_slice(resolve_ts(s, ts->inner));
        case TS_IDENT: {
            Type *t = lookup_type(s, ts->name);
            if (!t) {
                worst_error(ts->loc, "unknown type '%s'", ts->name);
                return type_prim(TY_ERROR);
            }
            return t;
        }
    }
    return type_prim(TY_ERROR);
}

static void register_builtin_fn(Sema *s, const char *name, Type *ret, int nparams, ...) {
    FnSig sig = {0};
    sig.full_name = xstrdup(name);
    sig.ret_type = ret;
    sig.param_count = (size_t)nparams;
    sig.param_types = xmalloc((size_t)nparams * sizeof(Type *));
    va_list ap;
    va_start(ap, nparams);
    for (int i = 0; i < nparams; i++) {
        sig.param_types[i] = va_arg(ap, Type *);
    }
    va_end(ap);
    if (s->fn_count == SIZE_MAX / sizeof(FnSig)) {
        fprintf(stderr, "fatal: too many semantic functions\\n");
        exit(1);
    }
    s->fns = xrealloc(s->fns, (s->fn_count + 1) * sizeof(FnSig));
    s->fns[s->fn_count++] = sig;
}

static bool types_compatible(Type *expected, Type *actual) {
    if (!expected || !actual) return true;
    if (expected->kind == TY_ERROR || actual->kind == TY_ERROR) return true;
    if (type_equals(expected, actual)) return true;
    /* Allow implicit &mut T -> &T coercion */
    if (expected->kind == TY_REF && actual->kind == TY_REF &&
        !expected->is_mut && actual->is_mut &&
        type_equals(expected->elem, actual->elem)) {
        return true;
    }
    /* Allow implicit [N]T -> []T slice coercion */
    if (expected->kind == TY_SLICE && actual->kind == TY_ARRAY &&
        type_equals(expected->elem, actual->elem)) {
        return true;
    }
    /* Allow *mut T -> *T */
    if (expected->kind == TY_PTR && actual->kind == TY_PTR &&
        !expected->is_mut && actual->is_mut &&
        type_equals(expected->elem, actual->elem)) {
        return true;
    }
    return false;
}

static void mark_moved(Sema *s, VarSym *mv, SrcLoc loc) {
    if (!mv) return;
    if (mv->shared_borrows > 0 || mv->mut_borrows > 0) {
        worst_error(loc, "cannot move '%s' while it is borrowed; end all active borrows before transferring ownership", mv->name);
        return;
    }
    if (s->loop_depth > mv->loop_depth) {
        worst_error(loc, "cannot move '%s' inside loop (defined outside loop)", mv->name);
        return;
    }
    mv->own_state = OWN_MOVED;
}

static void check_stmt(Sema *s, Stmt *st);

static const char *extract_root_var(Expr *e) {
    while (e) {
        if (e->kind == EXPR_IDENT) return e->u.ident.name;
        if (e->kind == EXPR_FIELD) e = e->u.field.obj;
        else if (e->kind == EXPR_INDEX) e = e->u.index.arr;
        else if (e->kind == EXPR_CAST) e = e->u.cast.expr;
        else if (e->kind == EXPR_UNARY && e->u.unary.op == TOK_STAR) e = e->u.unary.rhs;
        else break;
    }
    return NULL;
}

static const char *extract_ident_through_cast(Expr *e) {
    while (e && e->kind == EXPR_CAST) e = e->u.cast.expr;
    return e && e->kind == EXPR_IDENT ? e->u.ident.name : NULL;
}

static bool type_contains_borrow(const Type *t) {
    if (!t) return false;
    if (t->kind == TY_REF || t->kind == TY_SLICE) return true;
    if (t->kind == TY_ARRAY) return type_contains_borrow(t->elem);
    if (t->kind == TY_STRUCT) {
        for (size_t i = 0; i < t->field_count; i++) {
            if (type_contains_borrow(t->fields[i].type)) return true;
        }
    }
    return false;
}

/* Returns the local/parameter that owns the storage referenced by an expression.
 * This deliberately follows only safe reference/slice-bearing expressions. */
static const char *expr_borrowed_root(Sema *s, Expr *e, bool *is_mut) {
    if (!e) return NULL;
    switch (e->kind) {
        case EXPR_UNARY:
            if (e->u.unary.op == TOK_AMP || e->u.unary.op == TOK_KW_MUT) {
                bool requested_mut = e->u.unary.op == TOK_KW_MUT;
                const char *root = extract_root_var(e->u.unary.rhs);
                VarSym *source = root ? lookup_var(s, root) : NULL;
                if (source && source->borrowed_from) {
                    if (is_mut) *is_mut = requested_mut || source->borrow_is_mut;
                    return source->borrowed_from;
                }
                if (is_mut) *is_mut = requested_mut;
                return root;
            }
            return expr_borrowed_root(s, e->u.unary.rhs, is_mut);
        case EXPR_IDENT: {
            VarSym *v = lookup_var(s, e->u.ident.name);
            if (!v) return NULL;
            if (v->borrowed_from) {
                if (is_mut) *is_mut = v->borrow_is_mut;
                return v->borrowed_from;
            }
            if (v->type && (v->type->kind == TY_REF || v->type->kind == TY_SLICE ||
                            (v->type->kind == TY_STRUCT && type_contains_borrow(v->type)))) {
                return v->name;
            }
            return NULL;
        }
        case EXPR_SLICE: {
            const char *root = extract_root_var(e->u.slice.arr);
            return root ? root : expr_borrowed_root(s, e->u.slice.arr, is_mut);
        }
        case EXPR_FIELD: {
            if (!type_contains_borrow(e->type)) return NULL;
            const char *root = extract_root_var(e->u.field.obj);
            VarSym *v = root ? lookup_var(s, root) : NULL;
            if (v && v->borrowed_from) {
                if (is_mut) *is_mut = v->borrow_is_mut;
                return v->borrowed_from;
            }
            return root ? root : expr_borrowed_root(s, e->u.field.obj, is_mut);
        }
        case EXPR_INDEX:
            return type_contains_borrow(e->type) ? expr_borrowed_root(s, e->u.index.arr, is_mut) : NULL;
        case EXPR_STRUCT_LIT:
            for (size_t i = 0; i < e->u.struct_lit.field_count; i++) {
                const char *root = expr_borrowed_root(s, e->u.struct_lit.fields[i].val, is_mut);
                if (root) return root;
            }
            return NULL;
        case EXPR_ARRAY_LIT:
            for (size_t i = 0; i < e->u.array_lit.elem_count; i++) {
                const char *root = expr_borrowed_root(s, e->u.array_lit.elems[i], is_mut);
                if (root) return root;
            }
            return NULL;
        case EXPR_ASSIGN:
            return expr_borrowed_root(s, e->u.assign.rhs, is_mut);
        default:
            return NULL;
    }
}

static void set_var_borrow(Sema *s, VarSym *dest, const char *root, bool is_mut, SrcLoc loc) {
    if (!dest || !root) return;
    VarSym *target = lookup_var(s, root);
    if (!target) return;
    if (dest->scope_depth < target->scope_depth) {
        worst_error(loc, "cannot store reference to shorter-lived local '%s' in '%s'; keep the borrow within the source scope or store an owned value", root, dest->name);
        return;
    }

    VarSym *old = dest->borrowed_from ? lookup_var(s, dest->borrowed_from) : NULL;
    bool old_is_mut = dest->borrow_is_mut;
    if (old == target && old_is_mut == is_mut) return;

    /* Validate first: a rejected replacement must preserve the current loan. */
    int target_shared = target->shared_borrows;
    int target_mut = target->mut_borrows;
    if (old == target) {
        if (old_is_mut && target_mut > 0) target_mut--;
        if (!old_is_mut && target_shared > 0) target_shared--;
    }
    if (is_mut) {
        if (target_shared > 0 || target_mut > 0) {
            worst_error(loc, "cannot borrow '%s' as mutable more than once or while immutably borrowed; end the earlier borrow before creating a mutable borrow", root);
            return;
        }
    } else if (target_mut > 0) {
        worst_error(loc, "cannot borrow '%s' as immutable because it is already mutably borrowed; end the mutable borrow first", root);
        return;
    }

    /* Commit only after the replacement is known to be valid. */
    if (old) {
        if (old_is_mut && old->mut_borrows > 0) old->mut_borrows--;
        if (!old_is_mut && old->shared_borrows > 0) old->shared_borrows--;
    }
    if (is_mut) target->mut_borrows++;
    else target->shared_borrows++;
    free(dest->borrowed_from);
    dest->borrowed_from = xstrdup(root);
    dest->borrow_is_mut = is_mut;
}

static Type *check_expr(Sema *s, Expr *e, Type *hint) {
    if (!e) return type_prim(TY_VOID);
    switch (e->kind) {
        case EXPR_INT:
            if (hint && type_is_int(hint)) e->type = hint;
            else if (hint && type_is_float(hint)) e->type = hint;
            else e->type = type_prim(TY_I64);
            return e->type;
        case EXPR_FLOAT:
            if (hint && type_is_float(hint)) e->type = hint;
            else e->type = type_prim(TY_F64);
            return e->type;
        case EXPR_BOOL:
            e->type = type_prim(TY_BOOL);
            return e->type;
        case EXPR_STR:
            e->type = type_prim(TY_STR);
            return e->type;
        case EXPR_IDENT: {
            VarSym *v = lookup_var(s, e->u.ident.name);
            if (!v) {
                worst_error(e->loc, "undeclared identifier '%s'", e->u.ident.name);
                e->type = type_prim(TY_ERROR);
                return e->type;
            }
            if (v->own_state == OWN_MOVED) {
                worst_error(e->loc, "use of moved value '%s'; ownership was transferred earlier, so use the new owner or create a new value", v->name);
            }
            if (!s->checking_place && v->mut_borrows > 0) {
                worst_error(e->loc, "cannot read '%s' while it is mutably borrowed; access it through the active mutable reference instead", v->name);
            }
            e->type = v->type;
            e->is_lvalue = !v->is_const;
            e->is_mut_lvalue = v->is_mut;
            return e->type;
        }
        case EXPR_UNARY: {
            if (e->u.unary.op == TOK_AMP || e->u.unary.op == TOK_KW_MUT) {
                bool is_mut = (e->u.unary.op == TOK_KW_MUT);
                bool was_checking_place = s->checking_place;
                s->checking_place = true;
                Type *rt = check_expr(s, e->u.unary.rhs, NULL);
                s->checking_place = was_checking_place;
                if (!e->u.unary.rhs->is_lvalue) {
                    worst_error(e->loc, "cannot take reference of rvalue");
                }
                if (is_mut && !e->u.unary.rhs->is_mut_lvalue) {
                    worst_error(e->loc, "cannot borrow immutable value as mutable");
                }
                const char *root = extract_root_var(e->u.unary.rhs);
                if (root) {
                    VarSym *rv = lookup_var(s, root);
                    if (rv) {
                        if (is_mut && (rv->shared_borrows > 0 || rv->mut_borrows > 0)) {
                            worst_error(e->loc, "cannot borrow '%s' as mutable more than once or while immutably borrowed; end the earlier borrow before creating a mutable borrow", root);
                        } else if (!is_mut && rv->mut_borrows > 0) {
                            worst_error(e->loc, "cannot borrow '%s' as immutable because it is already mutably borrowed; end the mutable borrow first", root);
                        }
                    }
                }
                e->type = type_ref(rt, is_mut);
                return e->type;
            }
            Type *rt = check_expr(s, e->u.unary.rhs, hint);
            if (e->u.unary.op == TOK_STAR) {
                if (rt->kind == TY_PTR) {
                    if (s->unsafe_depth == 0) {
                        worst_error(e->loc, "dereference of raw pointer requires an 'unsafe' block; validate pointer provenance, lifetime, alignment, and bounds before using unsafe");
                    }
                    e->type = rt->elem;
                    e->is_lvalue = true;
                    e->is_mut_lvalue = rt->is_mut;
                    return e->type;
                } else if (rt->kind == TY_REF) {
                    e->type = rt->elem;
                    e->is_lvalue = true;
                    e->is_mut_lvalue = rt->is_mut;
                    return e->type;
                } else {
                    worst_error(e->loc, "cannot dereference non-pointer type '%s'", type_to_str(rt));
                    e->type = type_prim(TY_ERROR);
                    return e->type;
                }
            }
            if (e->u.unary.op == TOK_BANG) {
                e->type = type_prim(TY_BOOL);
                return e->type;
            }
            e->type = rt;
            return e->type;
        }
        case EXPR_BINARY: {
            Type *lt = check_expr(s, e->u.binary.lhs, hint);
            Type *rt = check_expr(s, e->u.binary.rhs, lt);
            if (lt->kind == TY_ERROR || rt->kind == TY_ERROR) {
                e->type = type_prim(TY_ERROR);
                return e->type;
            }
            TokenKind op = e->u.binary.op;
            /* Reject statically-known zero divisors before code generation.
             * This avoids backend-dependent traps/undefined behavior and gives
             * the programmer a source-located diagnostic. */
            if ((op == TOK_SLASH || op == TOK_PERCENT) &&
                ((e->u.binary.rhs->kind == EXPR_INT && e->u.binary.rhs->u.int_val == 0) ||
                 (e->u.binary.rhs->kind == EXPR_FLOAT && e->u.binary.rhs->u.float_val == 0.0))) {
                worst_error(e->u.binary.rhs->loc, "division or remainder by constant zero");
                e->type = type_prim(TY_ERROR);
                return e->type;
            }
            if (op == TOK_ANDAND || op == TOK_OROR) {
                if (lt->kind != TY_BOOL || rt->kind != TY_BOOL) {
                    worst_error(e->loc,
                                "logical operator requires bool operands, got '%s' and '%s'",
                                type_to_str(lt), type_to_str(rt));
                    e->type = type_prim(TY_ERROR);
                    return e->type;
                }
                e->type = type_prim(TY_BOOL);
                return e->type;
            }
            if (op == TOK_EQEQ || op == TOK_NEQ || op == TOK_LT ||
                op == TOK_LE || op == TOK_GT || op == TOK_GE) {
                if (!type_equals(lt, rt)) {
                    worst_error(e->loc, "comparison type mismatch: '%s' vs '%s'",
                                type_to_str(lt), type_to_str(rt));
                    e->type = type_prim(TY_ERROR);
                    return e->type;
                }
                if ((op == TOK_LT || op == TOK_LE || op == TOK_GT || op == TOK_GE) &&
                    !type_is_numeric(lt)) {
                    worst_error(e->loc, "ordered comparison requires numeric operands, got '%s'",
                                type_to_str(lt));
                    e->type = type_prim(TY_ERROR);
                    return e->type;
                }
                e->type = type_prim(TY_BOOL);
                return e->type;
            }
            if (!type_equals(lt, rt)) {
                worst_error(e->loc, "binary operator type mismatch: '%s' vs '%s'",
                            type_to_str(lt), type_to_str(rt));
            }
            e->type = lt;
            return e->type;
        }
        case EXPR_ASSIGN: {
            bool was_checking_place = s->checking_place;
            s->checking_place = true;
            Type *lt = check_expr(s, e->u.assign.lhs, NULL);
            s->checking_place = was_checking_place;
            if (!e->u.assign.lhs->is_lvalue || !e->u.assign.lhs->is_mut_lvalue) {
                worst_error(e->loc, "cannot assign to immutable expression; declare the binding with let mut if mutation is intended");
            }
            const char *root = extract_root_var(e->u.assign.lhs);
            if (root) {
                VarSym *rv = lookup_var(s, root);
                if (rv) {
                    if (rv->shared_borrows > 0 || rv->mut_borrows > 0) {
                        worst_error(e->loc, "cannot assign to '%s' while it is borrowed", root);
                    }
                    if (e->u.assign.op == TOK_EQ) rv->own_state = OWN_ALIVE;
                }
            }
            Type *rt = check_expr(s, e->u.assign.rhs, lt);
            if (root && e->u.assign.lhs->kind != EXPR_IDENT) {
                bool borrow_mut = false;
                const char *borrow_root = expr_borrowed_root(s, e->u.assign.rhs, &borrow_mut);
                if (borrow_root) {
                    VarSym *dest = lookup_var(s, root);
                    if (dest) set_var_borrow(s, dest, borrow_root, borrow_mut, e->loc);
                }
            } else if (root && e->u.assign.lhs->kind == EXPR_IDENT) {
                bool borrow_mut = false;
                const char *borrow_root = expr_borrowed_root(s, e->u.assign.rhs, &borrow_mut);
                if (borrow_root) {
                    VarSym *dest = lookup_var(s, root);
                    if (dest) set_var_borrow(s, dest, borrow_root, borrow_mut, e->loc);
                }
            }
            if (!types_compatible(lt, rt)) {
                worst_error(e->loc, "assignment type mismatch: expected '%s', got '%s'",
                            type_to_str(lt), type_to_str(rt));
            }
            /* Move RHS if non-Copy */
            if (!type_is_copy(rt)) {
                const char *move_name = extract_ident_through_cast(e->u.assign.rhs);
                VarSym *mv = move_name ? lookup_var(s, move_name) : NULL;
                if (mv) mark_moved(s, mv, e->loc);
            }
            e->type = lt;
            return e->type;
        }
        case EXPR_CALL: {
            if (e->u.call.callee->kind != EXPR_IDENT) {
                worst_error(e->loc, "callee must be a function name");
                e->type = type_prim(TY_ERROR);
                return e->type;
            }
            const char *fname = e->u.call.callee->u.ident.name;
            FnSig *sig = lookup_fn(s, fname);
            if (!sig) {
                worst_error(e->loc, "undefined function '%s'", fname);
                e->type = type_prim(TY_ERROR);
                return e->type;
            }
            e->u.call.resolved_name = xstrdup(sig->full_name);
            if (e->u.call.arg_count != sig->param_count) {
                worst_error(e->loc, "function '%s' expects %zu arguments, got %zu",
                            fname, sig->param_count, e->u.call.arg_count);
            } else {
                const char **borrow_roots = xcalloc(e->u.call.arg_count, sizeof(char *));
                bool *borrow_mut = xcalloc(e->u.call.arg_count, sizeof(bool));
                for (size_t i = 0; i < e->u.call.arg_count; i++) {
                    Expr *arg = e->u.call.args[i];
                    Type *at = check_expr(s, arg, sig->param_types[i]);
                    if (!types_compatible(sig->param_types[i], at)) {
                        worst_error(arg->loc,
                                    "argument %zu to '%s': expected '%s', got '%s'",
                                    i + 1, fname, type_to_str(sig->param_types[i]), type_to_str(at));
                    }
                    if (strcmp(fname, "free_bytes") == 0 && at->kind == TY_PTR && !at->is_own &&
                        s->unsafe_depth == 0) {
                        const char *owner_name = extract_root_var(arg);
                        VarSym *owner = owner_name ? lookup_var(s, owner_name) : NULL;
                        bool owned_pointer = owner && owner->type && owner->type->kind == TY_PTR && owner->type->is_own;
                        bool field_of_owned_value = owner && owner->type &&
                            owner->type->kind == TY_REF && owner->type->elem && owner->type->elem->is_own;
                        if (!owned_pointer && !field_of_owned_value) {
                            worst_error(arg->loc, "free_bytes requires an owned alloc_bytes pointer; pass the original owner, or use unsafe only when raw allocation provenance is known");
                        }
                    }
                    if (strcmp(fname, "free_bytes") == 0 && arg->kind != EXPR_IDENT) {
                        const char *owner_name = extract_root_var(arg);
                        VarSym *owner = owner_name ? lookup_var(s, owner_name) : NULL;
                        if (owner && owner->type && owner->type->kind == TY_PTR && owner->type->is_own) {
                            mark_moved(s, owner, arg->loc);
                        }
                    }
                    bool bm = false;
                    const char *root = expr_borrowed_root(s, arg, &bm);
                    if (root && arg->kind == EXPR_UNARY &&
                        (arg->u.unary.op == TOK_AMP || arg->u.unary.op == TOK_KW_MUT)) {
                        for (size_t j = 0; j < i; j++) {
                            if (borrow_roots[j] && strcmp(borrow_roots[j], root) == 0 &&
                                (bm || borrow_mut[j])) {
                                worst_error(arg->loc, "cannot pass overlapping mutable borrows of '%s' to the same call; pass one mutable borrow or use shared borrows if mutation is unnecessary", root);
                                break;
                            }
                        }
                        borrow_roots[i] = root;
                        borrow_mut[i] = bm;
                    }
                    if (strcmp(fname, "free_bytes") == 0 && at->is_own) {
                        const char *owned_name = extract_root_var(arg);
                        VarSym *owned = owned_name ? lookup_var(s, owned_name) : NULL;
                        if (owned && owned->type && owned->type->kind == TY_PTR && owned->type->is_own) {
                            mark_moved(s, owned, e->loc);
                        }
                    } else if (!type_is_copy(sig->param_types[i]) && arg->kind == EXPR_IDENT) {
                        VarSym *mv = lookup_var(s, arg->u.ident.name);
                        if (mv) mark_moved(s, mv, e->loc);
                    }
                }
                free(borrow_roots);
                free(borrow_mut);
            }
            e->type = sig->ret_type;
            return e->type;
        }
        case EXPR_METHOD_CALL: {
            bool was_checking_place = s->checking_place;
            s->checking_place = true;
            Type *rt = check_expr(s, e->u.mcall.recv, NULL);
            s->checking_place = was_checking_place;
            Type *base = (rt->kind == TY_REF || rt->kind == TY_PTR) ? rt->elem : rt;
            if (base->kind != TY_STRUCT || !base->name) {
                worst_error(e->loc, "method call on non-struct type '%s'", type_to_str(rt));
                e->type = type_prim(TY_ERROR);
                return e->type;
            }
            char mname[256];
            snprintf(mname, sizeof(mname), "%s__%s", base->name, e->u.mcall.method);
            FnSig *sig = lookup_fn(s, mname);
            if (!sig) {
                worst_error(e->loc, "no method '%s' on type '%s'", e->u.mcall.method, base->name);
                e->type = type_prim(TY_ERROR);
                return e->type;
            }
            e->u.mcall.resolved_name = xstrdup(mname);
            if (sig->param_count > 0 && sig->param_types[0]->kind == TY_REF && rt->kind != TY_REF) {
                e->u.mcall.auto_ref = true;
                e->u.mcall.auto_ref_mut = sig->param_types[0]->is_mut;
            }
            bool recv_mut = rt->kind == TY_REF ? rt->is_mut : e->u.mcall.auto_ref_mut;
            const char *recv_root = extract_root_var(e->u.mcall.recv);
            VarSym *recv_var = recv_root ? lookup_var(s, recv_root) : NULL;
            bool recv_uses_existing_borrow = recv_var && recv_var->borrowed_from;
            if (recv_uses_existing_borrow) {
                recv_root = recv_var->borrowed_from;
                recv_mut = recv_var->borrow_is_mut;
            } else if (!recv_root) {
                recv_root = expr_borrowed_root(s, e->u.mcall.recv, &recv_mut);
            }
            if (e->u.mcall.auto_ref && recv_root && !recv_uses_existing_borrow) {
                VarSym *target = lookup_var(s, recv_root);
                if (target && ((recv_mut && (target->shared_borrows > 0 || target->mut_borrows > 0)) ||
                               (!recv_mut && target->mut_borrows > 0))) {
                    worst_error(e->loc, "cannot borrow '%s' for method receiver while an incompatible borrow is active; end the earlier borrow first", recv_root);
                }
            }
            if (e->u.mcall.arg_count + 1 != sig->param_count) {
                worst_error(e->loc, "method '%s' expects %zu arguments, got %zu",
                            e->u.mcall.method, sig->param_count - 1, e->u.mcall.arg_count);
            } else {
                const char **borrow_roots = xcalloc(e->u.mcall.arg_count, sizeof(char *));
                bool *borrow_mut = xcalloc(e->u.mcall.arg_count, sizeof(bool));
                for (size_t i = 0; i < e->u.mcall.arg_count; i++) {
                    Expr *arg = e->u.mcall.args[i];
                    Type *at = check_expr(s, arg, sig->param_types[i + 1]);
                    if (!types_compatible(sig->param_types[i + 1], at)) {
                        worst_error(arg->loc, "method argument type mismatch");
                    }
                    bool bm = false;
                    const char *root = expr_borrowed_root(s, arg, &bm);
                    if (root) {
                        if (recv_root && strcmp(recv_root, root) == 0 && (recv_mut || bm)) {
                            worst_error(arg->loc, "method receiver and argument create overlapping borrows of '%s'; use disjoint storage or avoid the extra mutable borrow", root);
                        }
                        for (size_t j = 0; j < i; j++) {
                            if (borrow_roots[j] && strcmp(borrow_roots[j], root) == 0 &&
                                (bm || borrow_mut[j])) {
                                worst_error(arg->loc, "cannot pass overlapping mutable borrows of '%s' to the same method call", root);
                                break;
                            }
                        }
                        borrow_roots[i] = root;
                        borrow_mut[i] = bm;
                    }
                }
                free(borrow_roots);
                free(borrow_mut);
            }
            e->type = sig->ret_type;
            return e->type;
        }
        case EXPR_FIELD: {
            Type *ot = check_expr(s, e->u.field.obj, NULL);
            bool deref = false;
            bool is_mut = e->u.field.obj->is_mut_lvalue;
            if (ot->kind == TY_REF) {
                is_mut = ot->is_mut;
                ot = ot->elem;
                deref = true;
            }
            e->u.field.is_deref = deref;
            if ((ot->kind == TY_SLICE || ot->kind == TY_STR) &&
                strcmp(e->u.field.field, "len") == 0) {
                e->type = type_prim(TY_USIZE);
                return e->type;
            }
            if (ot->kind == TY_ARRAY && strcmp(e->u.field.field, "len") == 0) {
                e->type = type_prim(TY_USIZE);
                return e->type;
            }
            if (ot->kind != TY_STRUCT) {
                worst_error(e->loc, "field access on non-struct type '%s'", type_to_str(ot));
                e->type = type_prim(TY_ERROR);
                return e->type;
            }
            for (size_t i = 0; i < ot->field_count; i++) {
                if (strcmp(ot->fields[i].name, e->u.field.field) == 0) {
                    e->type = ot->fields[i].type;
                    e->is_lvalue = e->u.field.obj->is_lvalue || deref;
                    e->is_mut_lvalue = is_mut;
                    return e->type;
                }
            }
            worst_error(e->loc, "struct '%s' has no field '%s'", ot->name, e->u.field.field);
            e->type = type_prim(TY_ERROR);
            return e->type;
        }
        case EXPR_INDEX: {
            Type *at = check_expr(s, e->u.index.arr, NULL);
            Type *it = check_expr(s, e->u.index.idx, type_prim(TY_USIZE));
            if (!type_is_int(it)) {
                worst_error(e->u.index.idx->loc, "index must be an integer");
            }
            if (at->kind == TY_ARRAY || at->kind == TY_SLICE) {
                e->type = at->elem;
                e->is_lvalue = e->u.index.arr->is_lvalue || (at->kind == TY_SLICE);
                e->is_mut_lvalue = e->u.index.arr->is_mut_lvalue || (at->kind == TY_SLICE);
                return e->type;
            }
            if (at->kind == TY_STR) {
                e->type = type_prim(TY_U8);
                return e->type;
            }
            if (at->kind == TY_PTR) {
                if (s->unsafe_depth == 0) {
                    worst_error(e->loc, "raw pointer indexing requires an 'unsafe' block; validate pointer provenance and bounds before using unsafe");
                }
                e->type = at->elem;
                e->is_lvalue = true;
                e->is_mut_lvalue = at->is_mut;
                return e->type;
            }
            worst_error(e->loc, "cannot index type '%s'", type_to_str(at));
            e->type = type_prim(TY_ERROR);
            return e->type;
        }
        case EXPR_SLICE: {
            Type *at = check_expr(s, e->u.slice.arr, NULL);
            check_expr(s, e->u.slice.lo, type_prim(TY_USIZE));
            check_expr(s, e->u.slice.hi, type_prim(TY_USIZE));
            if (at->kind == TY_ARRAY || at->kind == TY_SLICE) {
                e->type = type_slice(at->elem);
                return e->type;
            }
            if (at->kind == TY_STR) {
                e->type = type_prim(TY_STR);
                return e->type;
            }
            worst_error(e->loc, "cannot slice type '%s'", type_to_str(at));
            e->type = type_prim(TY_ERROR);
            return e->type;
        }
        case EXPR_STRUCT_LIT: {
            Type *st = lookup_type(s, e->u.struct_lit.name);
            if (!st || st->kind != TY_STRUCT) {
                worst_error(e->loc, "unknown struct '%s'", e->u.struct_lit.name);
                e->type = type_prim(TY_ERROR);
                return e->type;
            }
            for (size_t i = 0; i < e->u.struct_lit.field_count; i++) {
                FieldInit *fi = &e->u.struct_lit.fields[i];
                Type *ft = NULL;
                for (size_t j = 0; j < st->field_count; j++) {
                    if (strcmp(st->fields[j].name, fi->name) == 0) {
                        ft = st->fields[j].type;
                        break;
                    }
                }
                if (!ft) {
                    worst_error(fi->val->loc, "unknown field '%s' in struct '%s'", fi->name, st->name);
                } else {
                    Type *vt = check_expr(s, fi->val, ft);
                    if (!types_compatible(ft, vt)) {
                        worst_error(fi->val->loc, "field '%s' expected '%s', got '%s'",
                                    fi->name, type_to_str(ft), type_to_str(vt));
                    }
                }
            }
            for (size_t j = 0; j < st->field_count; j++) {
                bool found = false;
                for (size_t i = 0; i < e->u.struct_lit.field_count; i++) {
                    if (strcmp(st->fields[j].name, e->u.struct_lit.fields[i].name) == 0) {
                        found = true;
                        break;
                    }
                }
                if (!found) {
                    worst_error(e->loc, "missing field '%s' in struct literal '%s'", st->fields[j].name, st->name);
                }
            }
            e->type = st;
            return e->type;
        }
        case EXPR_ARRAY_LIT: {
            Type *elem_hint = (hint && hint->kind == TY_ARRAY) ? hint->elem : NULL;
            Type *elem_t = NULL;
            for (size_t i = 0; i < e->u.array_lit.elem_count; i++) {
                Type *et = check_expr(s, e->u.array_lit.elems[i], elem_t ? elem_t : elem_hint);
                if (!elem_t) elem_t = et;
                else if (!type_equals(elem_t, et)) {
                    worst_error(e->u.array_lit.elems[i]->loc, "array element type mismatch");
                }
            }
            if (!elem_t) elem_t = type_prim(TY_I64);
            if (elem_t->size != 0 && e->u.array_lit.elem_count > SIZE_MAX / elem_t->size) {
                worst_error(e->loc, "array literal size overflows the target address space");
                e->type = type_prim(TY_ERROR);
                return e->type;
            }
            e->type = type_array(elem_t, e->u.array_lit.elem_count);
            return e->type;
        }
        case EXPR_CAST: {
            Type *source = check_expr(s, e->u.cast.expr, NULL);
            e->type = resolve_ts(s, e->u.cast.target);
            if (source && source->is_own && e->type && e->type->kind == TY_PTR) {
                e->type->is_own = true;
            }
            return e->type;
        }
        case EXPR_SIZEOF: {
            e->u.size_of.resolved_type = resolve_ts(s, e->u.size_of.target);
            e->type = type_prim(TY_USIZE);
            return e->type;
        }
        case EXPR_ENUM_INIT: {
            Type *et = lookup_type(s, e->u.enum_init.enum_name);
            if (!et || et->kind != TY_ENUM) {
                worst_error(e->loc, "unknown enum '%s'", e->u.enum_init.enum_name);
                e->type = type_prim(TY_ERROR);
                return e->type;
            }
            bool found = false;
            for (size_t i = 0; i < et->variant_count; i++) {
                if (strcmp(et->variants[i].name, e->u.enum_init.variant_name) == 0) {
                    found = true;
                    e->u.enum_init.tag_val = et->variants[i].tag_value;
                    if (et->variants[i].payload && e->u.enum_init.payload) {
                        Type *pt = check_expr(s, e->u.enum_init.payload, et->variants[i].payload);
                        if (!types_compatible(et->variants[i].payload, pt)) {
                            worst_error(e->loc, "enum variant payload type mismatch");
                        }
                    } else if (et->variants[i].payload && !e->u.enum_init.payload) {
                        worst_error(e->loc, "enum variant '%s' requires a payload", e->u.enum_init.variant_name);
                    }
                    break;
                }
            }
            if (!found) {
                worst_error(e->loc, "enum '%s' has no variant '%s'",
                            e->u.enum_init.enum_name, e->u.enum_init.variant_name);
            }
            e->type = et;
            return e->type;
        }
    }
    return type_prim(TY_ERROR);
}

static void check_stmt(Sema *s, Stmt *st) {
    if (!st) return;
    switch (st->kind) {
        case STMT_BLOCK:
            push_scope(s);
            for (size_t i = 0; i < st->u.block.count; i++) {
                check_stmt(s, st->u.block.stmts[i]);
            }
            pop_scope(s);
            break;
        case STMT_LET: {
            Type *hint = st->u.let.ts ? resolve_ts(s, st->u.let.ts) : NULL;
            Type *it = check_expr(s, st->u.let.init, hint);
            Type *final_t = hint ? hint : it;
            if (hint && it && it->is_own && final_t) final_t->is_own = true;
            if (hint && !types_compatible(hint, it)) {
                worst_error(st->loc, "let binding '%s': expected '%s', got '%s'",
                            st->u.let.name, type_to_str(hint), type_to_str(it));
            }
            /* Move RHS if non-Copy */
            if (!type_is_copy(it) && st->u.let.init) {
                const char *move_name = extract_ident_through_cast(st->u.let.init);
                VarSym *mv = move_name ? lookup_var(s, move_name) : NULL;
                if (mv) mark_moved(s, mv, st->loc);
            }
            st->u.let.resolved_type = final_t;
            VarSym *nv = push_var(s, st->u.let.name, final_t, st->u.let.is_mut, false);
            bool borrow_mut = false;
            const char *borrow_root = expr_borrowed_root(s, st->u.let.init, &borrow_mut);
            if (borrow_root) set_var_borrow(s, nv, borrow_root, borrow_mut, st->loc);
            break;
        }
        case STMT_EXPR:
            check_expr(s, st->u.expr.expr, NULL);
            break;
        case STMT_RETURN:
            if (st->u.ret.expr) {
                Type *rt = check_expr(s, st->u.ret.expr, s->cur_ret_type);
                if (!types_compatible(s->cur_ret_type, rt)) {
                    worst_error(st->loc, "return type mismatch: expected '%s', got '%s'",
                                type_to_str(s->cur_ret_type), type_to_str(rt));
                }
                /* Reject returning references, slices, or aggregates that still point into locals. */
                bool borrow_mut = false;
                const char *borrow_root = expr_borrowed_root(s, st->u.ret.expr, &borrow_mut);
                if (borrow_root) {
                    VarSym *target = lookup_var(s, borrow_root);
                    if (target && target->scope_depth >= 2) {
                        worst_error(st->loc, "cannot return value borrowing local variable '%s' (dangling reference or slice); return an owned value or borrow from a function parameter instead", borrow_root);
                    }
                }
            } else if (s->cur_ret_type && s->cur_ret_type->kind != TY_VOID) {
                worst_error(st->loc, "missing return value for non-void function");
            }
            break;
        case STMT_IF:
            check_expr(s, st->u.ifs.cond, type_prim(TY_BOOL));
            check_stmt(s, st->u.ifs.then_br);
            if (st->u.ifs.else_br) check_stmt(s, st->u.ifs.else_br);
            break;
        case STMT_WHILE:
            check_expr(s, st->u.whiles.cond, type_prim(TY_BOOL));
            s->loop_depth++;
            check_stmt(s, st->u.whiles.body);
            s->loop_depth--;
            break;
        case STMT_FOR: {
            check_expr(s, st->u.fors.lo, type_prim(TY_I64));
            check_expr(s, st->u.fors.hi, type_prim(TY_I64));
            push_scope(s);
            push_var(s, st->u.fors.var, type_prim(TY_I64), false, false);
            s->loop_depth++;
            check_stmt(s, st->u.fors.body);
            s->loop_depth--;
            pop_scope(s);
            break;
        }
        case STMT_MATCH: {
            Type *st_ty = check_expr(s, st->u.match.scrutinee, NULL);
            for (size_t i = 0; i < st->u.match.arm_count; i++) {
                MatchArm *arm = &st->u.match.arms[i];
                push_scope(s);
                if (!arm->is_wildcard && st_ty->kind == TY_ENUM) {
                    for (size_t v = 0; v < st_ty->variant_count; v++) {
                        if (strcmp(st_ty->variants[v].name, arm->variant_name) == 0) {
                            arm->tag_val = st_ty->variants[v].tag_value;
                            if (arm->bind_name && st_ty->variants[v].payload) {
                                arm->bind_type = st_ty->variants[v].payload;
                                push_var(s, arm->bind_name, arm->bind_type, false, false);
                            }
                            break;
                        }
                    }
                }
                check_stmt(s, arm->body);
                pop_scope(s);
            }
            break;
        }
        case STMT_BREAK:
        case STMT_CONTINUE:
            if (s->loop_depth == 0) {
                worst_error(st->loc, "'%s' outside of loop",
                            st->kind == STMT_BREAK ? "break" : "continue");
            }
            break;
        case STMT_DEFER:
            check_stmt(s, st->u.defer.stmt);
            break;
        case STMT_UNSAFE:
            s->unsafe_depth++;
            check_stmt(s, st->u.unsafe_blk.body);
            s->unsafe_depth--;
            break;
    }
}

static bool checked_align_up(size_t val, size_t align, size_t *out) {
    if (align <= 1) { *out = val; return true; }
    if (val > SIZE_MAX - (align - 1)) return false;
    *out = (val + align - 1) & ~(align - 1);
    return true;
}

bool sema_analyze(Program *prog) {
    Sema s = {0};
    s.prog = prog;

    /* Builtin runtime functions */
    register_builtin_fn(&s, "print_str", type_prim(TY_VOID), 1, type_prim(TY_STR));
    register_builtin_fn(&s, "println_str", type_prim(TY_VOID), 1, type_prim(TY_STR));
    register_builtin_fn(&s, "print_i64", type_prim(TY_VOID), 1, type_prim(TY_I64));
    register_builtin_fn(&s, "println_i64", type_prim(TY_VOID), 1, type_prim(TY_I64));
    register_builtin_fn(&s, "print_f64", type_prim(TY_VOID), 1, type_prim(TY_F64));
    register_builtin_fn(&s, "println_f64", type_prim(TY_VOID), 1, type_prim(TY_F64));
    Type *owned_bytes_ptr = type_ptr(type_prim(TY_U8), true);
    owned_bytes_ptr->is_own = true;
    register_builtin_fn(&s, "alloc_bytes", owned_bytes_ptr, 1, type_prim(TY_USIZE));
    register_builtin_fn(&s, "free_bytes", type_prim(TY_VOID), 1, type_ptr(type_prim(TY_U8), true));
    register_builtin_fn(&s, "panic", type_prim(TY_VOID), 1, type_prim(TY_STR));
    register_builtin_fn(&s, "clock_ns", type_prim(TY_U64), 0);
    register_builtin_fn(&s, "worst_sleep_ms", type_prim(TY_VOID), 1, type_prim(TY_I64));
    register_builtin_fn(&s, "worst_exp_f64", type_prim(TY_F64), 1, type_prim(TY_F64));
    register_builtin_fn(&s, "worst_sqrt_f64", type_prim(TY_F64), 1, type_prim(TY_F64));
    register_builtin_fn(&s, "fs_exists", type_prim(TY_I64), 1, type_prim(TY_STR));
    register_builtin_fn(&s, "fs_size", type_prim(TY_I64), 1, type_prim(TY_STR));
    register_builtin_fn(&s, "fs_write_bytes", type_prim(TY_I64), 3, type_prim(TY_STR), type_ptr(type_prim(TY_U8), false), type_prim(TY_USIZE));
    register_builtin_fn(&s, "fs_read_bytes", type_prim(TY_I64), 3, type_prim(TY_STR), type_ptr(type_prim(TY_U8), true), type_prim(TY_USIZE));
    register_builtin_fn(&s, "fs_remove", type_prim(TY_I64), 1, type_prim(TY_STR));
    register_builtin_fn(&s, "num_cpus", type_prim(TY_I64), 0);
    register_builtin_fn(&s, "atomic_load_i64", type_prim(TY_I64), 1, type_ptr(type_prim(TY_I64), false));
    register_builtin_fn(&s, "atomic_store_i64", type_prim(TY_VOID), 2, type_ptr(type_prim(TY_I64), true), type_prim(TY_I64));
    register_builtin_fn(&s, "atomic_add_i64", type_prim(TY_I64), 2, type_ptr(type_prim(TY_I64), true), type_prim(TY_I64));
    register_builtin_fn(&s, "atomic_cas_i64", type_prim(TY_I64), 3, type_ptr(type_prim(TY_I64), true), type_prim(TY_I64), type_prim(TY_I64));
    register_builtin_fn(&s, "thread_id", type_prim(TY_U64), 0);
    register_builtin_fn(&s, "par_sum_i64", type_prim(TY_I64), 3, type_ptr(type_prim(TY_I64), false), type_prim(TY_USIZE), type_prim(TY_I64));
    register_builtin_fn(&s, "par_matmul_f64", type_prim(TY_VOID), 5, type_ptr(type_prim(TY_F64), false), type_ptr(type_prim(TY_F64), false), type_ptr(type_prim(TY_F64), true), type_prim(TY_USIZE), type_prim(TY_I64));
    register_builtin_fn(&s, "tcp_listen", type_prim(TY_I64), 1, type_prim(TY_I64));
    register_builtin_fn(&s, "tcp_accept", type_prim(TY_I64), 1, type_prim(TY_I64));
    register_builtin_fn(&s, "tcp_connect_loopback", type_prim(TY_I64), 1, type_prim(TY_I64));
    register_builtin_fn(&s, "net_send", type_prim(TY_I64), 3, type_prim(TY_I64), type_ptr(type_prim(TY_U8), false), type_prim(TY_USIZE));
    register_builtin_fn(&s, "net_recv", type_prim(TY_I64), 3, type_prim(TY_I64), type_ptr(type_prim(TY_U8), true), type_prim(TY_USIZE));
    register_builtin_fn(&s, "net_close", type_prim(TY_I64), 1, type_prim(TY_I64));

    /* Pass 1: Register all struct and enum names */
    for (size_t i = 0; i < prog->struct_count; i++) {
        Type *st = type_struct(prog->structs[i].name, prog->structs[i].is_own);
        prog->structs[i].resolved_type = st;
        add_type(&s, prog->structs[i].name, st);
    }
    for (size_t i = 0; i < prog->enum_count; i++) {
        Type *et = type_enum(prog->enums[i].name);
        prog->enums[i].resolved_type = et;
        add_type(&s, prog->enums[i].name, et);
    }

    /* Pass 2: Resolve struct fields and enum variants + compute layouts */
    for (size_t i = 0; i < prog->struct_count; i++) {
        StructDecl *sd = &prog->structs[i];
        Type *st = sd->resolved_type;
        st->field_count = sd->field_count;
        st->fields = xcalloc(sd->field_count, sizeof(FieldDef));
        size_t offset = 0;
        size_t max_align = 1;
        bool layout_ok = true;
        for (size_t f = 0; f < sd->field_count; f++) {
            Type *ft = resolve_ts(&s, sd->fields[f].ts);
            /* Pointer fields in an own struct are owned by that aggregate. */
            if (sd->is_own && ft && ft->kind == TY_PTR) ft->is_own = true;
            if (ft == st) {
                worst_error(sd->loc, "recursive struct '%s' cannot contain itself by value", sd->name);
                ft = type_prim(TY_ERROR);
            }
            size_t fa = ft->align ? ft->align : 1;
            size_t field_offset = 0;
            if (!checked_align_up(offset, fa, &field_offset) || ft->size > SIZE_MAX - field_offset) {
                worst_error(sd->loc, "struct '%s' layout size overflows the target address space", sd->name);
                layout_ok = false;
                field_offset = 0;
            }
            st->fields[f].name = xstrdup(sd->fields[f].name);
            st->fields[f].type = ft;
            st->fields[f].offset = field_offset;
            if (layout_ok) offset = field_offset + ft->size;
            if (fa > max_align) max_align = fa;
        }
        size_t final_size = 0;
        if (!layout_ok || !checked_align_up(offset, max_align, &final_size)) {
            if (layout_ok) worst_error(sd->loc, "struct '%s' final alignment overflows the target address space", sd->name);
            st->size = 0;
            st->align = 1;
        } else {
            st->align = max_align;
            st->size = final_size ? final_size : 1;
        }
        st->resolved = true;
    }

    for (size_t i = 0; i < prog->enum_count; i++) {
        EnumDecl *ed = &prog->enums[i];
        Type *et = ed->resolved_type;
        et->variant_count = ed->variant_count;
        et->variants = xcalloc(ed->variant_count, sizeof(VariantDef));
        size_t max_payload = 0;
        for (size_t v = 0; v < ed->variant_count; v++) {
            et->variants[v].name = xstrdup(ed->variants[v].name);
            et->variants[v].tag_value = (int)v;
            if (ed->variants[v].payload) {
                et->variants[v].payload = resolve_ts(&s, ed->variants[v].payload);
                if (et->variants[v].payload->size > max_payload) {
                    max_payload = et->variants[v].payload->size;
                }
            }
        }
        size_t payload_size = 0;
        if (!checked_align_up(max_payload, 8, &payload_size) || payload_size > SIZE_MAX - 8) {
            worst_error(ed->loc, "enum '%s' layout size overflows the target address space", ed->name);
            et->size = 0;
            et->align = 1;
        } else {
            et->align = 8;
            et->size = 8 + payload_size;
        }
        et->resolved = true;
    }

    /* Pass 3: Register constants and function signatures */
    for (size_t i = 0; i < prog->const_count; i++) {
        ConstDecl *cd = &prog->consts[i];
        cd->resolved_type = resolve_ts(&s, cd->ts);
        push_var(&s, cd->name, cd->resolved_type, false, true);
    }

    for (size_t i = 0; i < prog->fn_count; i++) {
        FnDecl *fn = &prog->fns[i];
        FnSig sig = {0};
        if (fn->impl_type) {
            char buf[256];
            snprintf(buf, sizeof(buf), "%s__%s", fn->impl_type, fn->name);
            sig.full_name = xstrdup(buf);
        } else {
            sig.full_name = xstrdup(fn->name);
        }
        sig.decl = fn;
        sig.ret_type = fn->ret_ts ? resolve_ts(&s, fn->ret_ts) : type_prim(TY_VOID);
        fn->ret_type = sig.ret_type;
        sig.param_count = fn->param_count;
        sig.param_types = xmalloc(fn->param_count * sizeof(Type *));
        for (size_t p = 0; p < fn->param_count; p++) {
            fn->params[p].resolved_type = resolve_ts(&s, fn->params[p].ts);
            sig.param_types[p] = fn->params[p].resolved_type;
        }
        if (s.fn_count == SIZE_MAX / sizeof(FnSig)) {
            fprintf(stderr, "fatal: too many semantic functions\\n");
            exit(1);
        }
        s.fns = xrealloc(s.fns, (s.fn_count + 1) * sizeof(FnSig));
        s.fns[s.fn_count++] = sig;
    }

    /* Pass 4: Typecheck & Borrow-check function bodies */
    for (size_t i = 0; i < prog->fn_count; i++) {
        FnDecl *fn = &prog->fns[i];
        if (fn->is_extern || !fn->body) continue;
        s.cur_ret_type = fn->ret_type;
        push_scope(&s);
        for (size_t p = 0; p < fn->param_count; p++) {
            push_var(&s, fn->params[p].name, fn->params[p].resolved_type, true, false);
        }
        check_stmt(&s, fn->body);
        pop_scope(&s);
    }

    return g_error_count == 0;
}
