#ifndef WORST_H
#define WORST_H

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#define WORST_VERSION "0.2.3"

/* =========================================================================
 * Diagnostics & Source Locations
 * ========================================================================= */
typedef struct {
    const char *filename;
    int line;
    int col;
} SrcLoc;

void worst_error(SrcLoc loc, const char *fmt, ...);
void worst_warn(SrcLoc loc, const char *fmt, ...);
extern int g_error_count;
extern int g_warn_count;

/* =========================================================================
 * Lexer Tokens
 * ========================================================================= */
typedef enum {
    TOK_EOF = 0,
    TOK_IDENT,
    TOK_INT_LIT,
    TOK_FLOAT_LIT,
    TOK_STR_LIT,
    TOK_CHAR_LIT,

    /* Keywords */
    TOK_KW_MODULE,
    TOK_KW_IMPORT,
    TOK_KW_FN,
    TOK_KW_STRUCT,
    TOK_KW_OWN,
    TOK_KW_ENUM,
    TOK_KW_IMPL,
    TOK_KW_LET,
    TOK_KW_MUT,
    TOK_KW_CONST,
    TOK_KW_IF,
    TOK_KW_ELSE,
    TOK_KW_WHILE,
    TOK_KW_FOR,
    TOK_KW_IN,
    TOK_KW_MATCH,
    TOK_KW_RETURN,
    TOK_KW_BREAK,
    TOK_KW_CONTINUE,
    TOK_KW_DEFER,
    TOK_KW_UNSAFE,
    TOK_KW_EXTERN,
    TOK_KW_AS,
    TOK_KW_SIZEOF,
    TOK_KW_TRUE,
    TOK_KW_FALSE,
    TOK_KW_PUB,

    /* Primitive Type Keywords */
    TOK_TY_VOID,
    TOK_TY_BOOL,
    TOK_TY_I8,
    TOK_TY_I16,
    TOK_TY_I32,
    TOK_TY_I64,
    TOK_TY_U8,
    TOK_TY_U16,
    TOK_TY_U32,
    TOK_TY_U64,
    TOK_TY_USIZE,
    TOK_TY_F32,
    TOK_TY_F64,
    TOK_TY_STR,

    /* Operators & Punctuation */
    TOK_PLUS,       /* + */
    TOK_MINUS,      /* - */
    TOK_STAR,       /* * */
    TOK_SLASH,      /* / */
    TOK_PERCENT,    /* % */
    TOK_AMP,        /* & */
    TOK_PIPE,       /* | */
    TOK_CARET,      /* ^ */
    TOK_TILDE,      /* ~ */
    TOK_BANG,       /* ! */
    TOK_EQ,         /* = */
    TOK_EQEQ,       /* == */
    TOK_NEQ,        /* != */
    TOK_LT,         /* < */
    TOK_LE,         /* <= */
    TOK_GT,         /* > */
    TOK_GE,         /* >= */
    TOK_ANDAND,     /* && */
    TOK_OROR,       /* || */
    TOK_SHL,        /* << */
    TOK_SHR,        /* >> */
    TOK_PLUSEQ,     /* += */
    TOK_MINUSEQ,    /* -= */
    TOK_STAREQ,     /* *= */
    TOK_SLASHEQ,    /* /= */
    TOK_ARROW,      /* -> */
    TOK_FATARROW,   /* => */
    TOK_DOT,        /* . */
    TOK_DOTDOT,     /* .. */
    TOK_COLON,      /* : */
    TOK_COLONCOLON, /* :: */
    TOK_SEMI,       /* ; */
    TOK_COMMA,      /* , */
    TOK_LPAREN,     /* ( */
    TOK_RPAREN,     /* ) */
    TOK_LBRACE,     /* { */
    TOK_RBRACE,     /* } */
    TOK_LBRACKET,   /* [ */
    TOK_RBRACKET,   /* ] */
    TOK_UNDERSCORE  /* _ */
} TokenKind;

typedef struct {
    TokenKind kind;
    SrcLoc loc;
    const char *text;
    size_t len;
    int64_t int_val;
    double float_val;
    char *str_val; /* unescaped for string literals */
} Token;

typedef struct {
    Token *items;
    size_t count;
    size_t cap;
} TokenList;

TokenList lex_source(const char *filename, const char *src);
char *normalize_indentation_source(const char *filename, const char *src);

/* =========================================================================
 * Type System
 * ========================================================================= */
typedef enum {
    TY_VOID = 0,
    TY_BOOL,
    TY_I8, TY_I16, TY_I32, TY_I64,
    TY_U8, TY_U16, TY_U32, TY_U64, TY_USIZE,
    TY_F32, TY_F64,
    TY_STR,
    TY_PTR,       /* *T or *mut T */
    TY_REF,       /* &T or &mut T */
    TY_ARRAY,     /* [N]T */
    TY_SLICE,     /* []T */
    TY_STRUCT,    /* struct S */
    TY_ENUM,      /* enum E (tagged union / enum) */
    TY_FN,        /* fn(...) -> R */
    TY_GENERIC,   /* generic type param T */
    TY_ERROR
} TypeKind;

typedef struct Type Type;
typedef struct Stmt Stmt;
typedef struct Expr Expr;

typedef struct {
    char *name;
    Type *type;
    size_t offset;
} FieldDef;

typedef struct {
    char *name;
    Type *payload; /* NULL if unit variant */
    int tag_value;
} VariantDef;

struct Type {
    TypeKind kind;
    bool is_mut;      /* for TY_PTR, TY_REF */
    bool is_own;      /* non-Copy (move semantics) */
    char *name;       /* for TY_STRUCT, TY_ENUM, TY_GENERIC */
    Type *elem;       /* for PTR, REF, ARRAY, SLICE */
    size_t array_len; /* for ARRAY */
    FieldDef *fields;
    size_t field_count;
    VariantDef *variants;
    size_t variant_count;
    Type **params;    /* for TY_FN */
    size_t param_count;
    Type *ret;        /* for TY_FN */
    size_t size;
    size_t align;
    bool resolved;
};

Type *type_prim(TypeKind kind);
Type *type_ptr(Type *elem, bool is_mut);
Type *type_ref(Type *elem, bool is_mut);
Type *type_array(Type *elem, size_t len);
Type *type_slice(Type *elem);
Type *type_struct(const char *name, bool is_own);
Type *type_enum(const char *name);
Type *type_generic(const char *name);
bool type_equals(const Type *a, const Type *b);
bool type_is_int(const Type *t);
bool type_is_float(const Type *t);
bool type_is_numeric(const Type *t);
bool type_is_copy(const Type *t);
const char *type_to_str(const Type *t);

/* =========================================================================
 * AST (Typespecs, Expressions, Statements, Declarations)
 * ========================================================================= */
typedef struct TypeSpec TypeSpec;
struct TypeSpec {
    SrcLoc loc;
    enum {
        TS_PRIM,
        TS_IDENT,
        TS_PTR,
        TS_REF,
        TS_ARRAY,
        TS_SLICE
    } kind;
    TypeKind prim;
    char *name;
    bool is_mut;
    size_t array_len;
    TypeSpec *inner;
    TypeSpec **type_args;
    size_t type_arg_count;
};

typedef enum {
    EXPR_INT,
    EXPR_FLOAT,
    EXPR_BOOL,
    EXPR_STR,
    EXPR_IDENT,
    EXPR_UNARY,
    EXPR_BINARY,
    EXPR_CALL,
    EXPR_METHOD_CALL,
    EXPR_FIELD,
    EXPR_INDEX,
    EXPR_SLICE,
    EXPR_STRUCT_LIT,
    EXPR_ARRAY_LIT,
    EXPR_CAST,
    EXPR_SIZEOF,
    EXPR_ENUM_INIT,
    EXPR_ASSIGN
} ExprKind;

typedef struct {
    char *name;
    Expr *val;
} FieldInit;

struct Expr {
    ExprKind kind;
    SrcLoc loc;
    Type *type; /* populated by sema */
    bool is_lvalue;
    bool is_mut_lvalue;

    union {
        int64_t int_val;
        double float_val;
        bool bool_val;
        char *str_val;
        struct {
            char *name;
        } ident;
        struct {
            TokenKind op;
            Expr *rhs;
        } unary;
        struct {
            TokenKind op;
            Expr *lhs;
            Expr *rhs;
        } binary;
        struct {
            Expr *callee;
            Expr **args;
            size_t arg_count;
            TypeSpec **type_args;
            size_t type_arg_count;
            char *resolved_name;
        } call;
        struct {
            Expr *recv;
            char *method;
            Expr **args;
            size_t arg_count;
            char *resolved_name;
            bool auto_ref;
            bool auto_ref_mut;
        } mcall;
        struct {
            Expr *obj;
            char *field;
            bool is_deref;
        } field;
        struct {
            Expr *arr;
            Expr *idx;
        } index;
        struct {
            Expr *arr;
            Expr *lo;
            Expr *hi;
        } slice;
        struct {
            char *name;
            FieldInit *fields;
            size_t field_count;
        } struct_lit;
        struct {
            Expr **elems;
            size_t elem_count;
        } array_lit;
        struct {
            Expr *expr;
            TypeSpec *target;
        } cast;
        struct {
            TypeSpec *target;
            Type *resolved_type;
        } size_of;
        struct {
            char *enum_name;
            char *variant_name;
            Expr *payload; /* optional */
            int tag_val;
        } enum_init;
        struct {
            TokenKind op; /* =, +=, -=, *=, /= */
            Expr *lhs;
            Expr *rhs;
        } assign;
    } u;
};

typedef enum {
    STMT_BLOCK,
    STMT_LET,
    STMT_EXPR,
    STMT_RETURN,
    STMT_IF,
    STMT_WHILE,
    STMT_FOR,
    STMT_MATCH,
    STMT_BREAK,
    STMT_CONTINUE,
    STMT_DEFER,
    STMT_UNSAFE
} StmtKind;

typedef struct {
    char *enum_name;
    char *variant_name;
    char *bind_name; /* optional */
    bool is_wildcard;
    int tag_val;
    Type *bind_type; /* resolved enum payload type for pattern bindings */
    Stmt *body;
} MatchArm;

struct Stmt {
    StmtKind kind;
    SrcLoc loc;
    union {
        struct {
            Stmt **stmts;
            size_t count;
        } block;
        struct {
            char *name;
            bool is_mut;
            TypeSpec *ts;
            Expr *init;
            Type *resolved_type;
        } let;
        struct {
            Expr *expr;
        } expr;
        struct {
            Expr *expr;
        } ret;
        struct {
            Expr *cond;
            Stmt *then_br;
            Stmt *else_br;
        } ifs;
        struct {
            Expr *cond;
            Stmt *body;
        } whiles;
        struct {
            char *var;
            Expr *lo;
            Expr *hi;
            Stmt *body;
        } fors;
        struct {
            Expr *scrutinee;
            MatchArm *arms;
            size_t arm_count;
        } match;
        struct {
            Stmt *stmt;
        } defer;
        struct {
            Stmt *body;
        } unsafe_blk;
    } u;
};

typedef struct {
    char *name;
    TypeSpec *ts;
    Type *resolved_type;
} Param;

typedef struct {
    SrcLoc loc;
    char *name;
    char *impl_type; /* NULL for free functions */
    char **type_params;
    size_t type_param_count;
    Param *params;
    size_t param_count;
    TypeSpec *ret_ts;
    Type *ret_type;
    Stmt *body;
    bool is_extern;
    bool is_pub;
} FnDecl;

typedef struct {
    SrcLoc loc;
    char *name;
    bool is_own;
    char **type_params;
    size_t type_param_count;
    struct {
        char *name;
        TypeSpec *ts;
    } *fields;
    size_t field_count;
    Type *resolved_type;
} StructDecl;

typedef struct {
    SrcLoc loc;
    char *name;
    struct {
        char *name;
        TypeSpec *payload; /* NULL if unit */
    } *variants;
    size_t variant_count;
    Type *resolved_type;
} EnumDecl;

typedef struct {
    SrcLoc loc;
    char *name;
    TypeSpec *ts;
    Expr *init;
    Type *resolved_type;
} ConstDecl;

typedef struct {
    char *module_name;
    char **imports;
    size_t import_count;
    StructDecl *structs;
    size_t struct_count;
    EnumDecl *enums;
    size_t enum_count;
    ConstDecl *consts;
    size_t const_count;
    FnDecl *fns;
    size_t fn_count;
} Program;

Program *parse_program(const TokenList *tokens);

/* =========================================================================
 * Semantic Analysis (Types, Ownership, Borrow Checker, Lifetimes)
 * ========================================================================= */
bool sema_analyze(Program *prog);

/* =========================================================================
 * Backends & Tooling
 * ========================================================================= */
bool codegen_x86_64(const Program *prog, const char *out_asm_path);
bool codegen_c(const Program *prog, const char *out_c_path);
bool codegen_wasm(const Program *prog, const char *out_wat_path);
bool codegen_arm64(const Program *prog, const char *out_asm_path);
char *format_source(const char *filename, const char *src);
int lint_program(const Program *prog);
int ir_dump_program(const Program *prog);
char *ir_codegen_c_body(const Program *prog, const FnDecl *fn);
char *ir_codegen_x86_64_function(const Program *prog, const FnDecl *fn, const char *fname);

/* Utility */
char *xstrdup(const char *s);
char *xstrndup(const char *s, size_t n);
void *xmalloc(size_t sz);
void *xcalloc(size_t n, size_t sz);
void *xrealloc(void *p, size_t sz);
char *read_entire_file(const char *path, size_t *out_len);

#endif /* WORST_H */
