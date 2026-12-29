#define _POSIX_C_SOURCE 200809L
#include "worst.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

int g_error_count = 0;
int g_warn_count = 0;

void worst_error(SrcLoc loc, const char *fmt, ...) {
    g_error_count++;
    fprintf(stderr, "%s:%d:%d: error: ", loc.filename ? loc.filename : "<input>", loc.line, loc.col);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
}

void worst_warn(SrcLoc loc, const char *fmt, ...) {
    g_warn_count++;
    fprintf(stderr, "%s:%d:%d: warning: ", loc.filename ? loc.filename : "<input>", loc.line, loc.col);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
}

void *xmalloc(size_t sz) {
    void *p = malloc(sz ? sz : 1);
    if (!p) { fprintf(stderr, "out of memory\n"); exit(1); }
    return p;
}

void *xcalloc(size_t n, size_t sz) {
    void *p = calloc(n ? n : 1, sz ? sz : 1);
    if (!p) { fprintf(stderr, "out of memory\n"); exit(1); }
    return p;
}

void *xrealloc(void *p, size_t sz) {
    void *np = realloc(p, sz ? sz : 1);
    if (!np) { fprintf(stderr, "out of memory\n"); exit(1); }
    return np;
}

char *xstrdup(const char *s) {
    if (!s) return NULL;
    size_t len = strlen(s);
    char *d = xmalloc(len + 1);
    memcpy(d, s, len + 1);
    return d;
}

char *xstrndup(const char *s, size_t n) {
    /* Parser recovery may hand us a non-identifier token with no text. */
    if (!s) return xstrdup("");
    char *d = xmalloc(n + 1);
    memcpy(d, s, n);
    d[n] = '\0';
    return d;
}

char *read_entire_file(const char *path, size_t *out_len) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz < 0) { fclose(f); return NULL; }
    char *buf = xmalloc((size_t)sz + 1);
    size_t n = fread(buf, 1, (size_t)sz, f);
    buf[n] = '\0';
    fclose(f);
    if (out_len) *out_len = n;
    return buf;
}

static bool is_safe_name(const char *s) {
    if (!s || !s[0] || s[0] == '-') return false;
    if (strstr(s, "..") != NULL) return false;
    for (const char *p = s; *p; p++) {
        char c = *p;
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                  (c >= '0' && c <= '9') || c == '_' || c == '-';
        if (!ok) return false;
    }
    return true;
}

static int run_argv(char *const argv[]) {
    pid_t pid = fork();
    if (pid < 0) {
        fprintf(stderr, "error: fork failed: %s\n", strerror(errno));
        return -1;
    }
    if (pid == 0) {
        execvp(argv[0], argv);
        fprintf(stderr, "error: exec '%s' failed: %s\n", argv[0], strerror(errno));
        _exit(127);
    }
    int status = 0;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) return -1;
    }
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    if (WIFSIGNALED(status)) return 128 + WTERMSIG(status);
    return -1;
}

static int print_first_line_of_cmd(char *const argv[]) {
    int pfd[2];
    if (pipe(pfd) != 0) return -1;
    pid_t pid = fork();
    if (pid < 0) {
        close(pfd[0]);
        close(pfd[1]);
        return -1;
    }
    if (pid == 0) {
        close(pfd[0]);
        dup2(pfd[1], STDOUT_FILENO);
        dup2(pfd[1], STDERR_FILENO);
        close(pfd[1]);
        execvp(argv[0], argv);
        _exit(127);
    }
    close(pfd[1]);
    char buf[512];
    ssize_t n = read(pfd[0], buf, sizeof(buf) - 1);
    close(pfd[0]);
    int status = 0;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) break;
    }
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0 || n <= 0) return -1;
    buf[n] = '\0';
    char *nl = strchr(buf, '\n');
    if (nl) *nl = '\0';
    printf("%s\n", buf);
    return 0;
}

static const char *worst_tmp_dir(void) {
    static char prefix_tmp[512];
    const char *td = getenv("TMPDIR");
    if (td && td[0] && access(td, W_OK) == 0) return td;
    const char *pref = getenv("PREFIX");
    if (pref && pref[0]) {
        snprintf(prefix_tmp, sizeof(prefix_tmp), "%s/tmp", pref);
        if (access(prefix_tmp, W_OK) == 0) return prefix_tmp;
    }
    if (access("/data/data/com.termux/files/usr/tmp", W_OK) == 0)
        return "/data/data/com.termux/files/usr/tmp";
    td = getenv("TEMP");
    if (td && td[0] && access(td, W_OK) == 0) return td;
    td = getenv("TMP");
    if (td && td[0] && access(td, W_OK) == 0) return td;
    if (access("/tmp", W_OK) == 0) return "/tmp";
    return ".";
}

static bool make_secure_tmpdir(char *out_dir, size_t cap) {
    int n = snprintf(out_dir, cap, "%s/worst_XXXXXX", worst_tmp_dir());
    if (n < 0 || (size_t)n >= cap) return false;
    return mkdtemp(out_dir) != NULL;
}

static void find_rt_dir(const char *argv0, char *out_dir, size_t cap) {
    if (access("runtime/worst_rt.c", F_OK) == 0) {
        snprintf(out_dir, cap, "runtime");
        return;
    }
    const char *slash = strrchr(argv0, '/');
    if (slash) {
        size_t dlen = (size_t)(slash - argv0);
        char cand[512];
        snprintf(cand, sizeof(cand), "%.*s/runtime/worst_rt.c", (int)dlen, argv0);
        if (access(cand, F_OK) == 0) {
            snprintf(out_dir, cap, "%.*s/runtime", (int)dlen, argv0);
            return;
        }
        snprintf(cand, sizeof(cand), "%.*s/../runtime/worst_rt.c", (int)dlen, argv0);
        if (access(cand, F_OK) == 0) {
            snprintf(out_dir, cap, "%.*s/../runtime", (int)dlen, argv0);
            return;
        }
    }
    snprintf(out_dir, cap, "runtime");
}

static size_t main_grow_capacity(size_t current, size_t initial, size_t element_size) {
    if (element_size == 0 || current > SIZE_MAX / element_size ||
        (current != 0 && current > SIZE_MAX / 2)) {
        fprintf(stderr, "fatal: import table capacity overflow\\n");
        exit(1);
    }
    size_t next = current == 0 ? initial : current * 2;
    if (next == 0 || next > SIZE_MAX / element_size) {
        fprintf(stderr, "fatal: import table capacity overflow\\n");
        exit(1);
    }
    return next;
}

static void resolve_imports(const char *input_path, Program *prog) {
    char dir[512] = ".";
    const char *sl = strrchr(input_path, '/');
    if (sl) {
        size_t dlen = (size_t)(sl - input_path);
        if (dlen < sizeof(dir)) {
            memcpy(dir, input_path, dlen);
            dir[dlen] = '\0';
        }
    }
    char **loaded = NULL;
    size_t loaded_count = 0, loaded_cap = 0;

    for (size_t i = 0; i < prog->import_count; i++) {
        const char *m = prog->imports[i];
        if (!is_safe_name(m)) {
            fprintf(stderr, "error: invalid module name '%s' (path traversal rejected)\n", m);
            g_error_count++;
            return;
        }
        bool dup = false;
        for (size_t k = 0; k < loaded_count; k++) {
            if (strcmp(loaded[k], m) == 0) { dup = true; break; }
        }
        if (dup) continue;
        if (loaded_count >= loaded_cap) {
            loaded_cap = main_grow_capacity(loaded_cap, 16, sizeof(char *));
            loaded = xrealloc(loaded, loaded_cap * sizeof(char *));
        }
        loaded[loaded_count++] = xstrdup(m);

        char cand[1024];
        char *msrc = NULL;
        snprintf(cand, sizeof(cand), "%s/%s.wr", dir, m);
        msrc = read_entire_file(cand, NULL);
        if (!msrc) {
            snprintf(cand, sizeof(cand), "%s.wr", m);
            msrc = read_entire_file(cand, NULL);
        }
        if (!msrc) {
            snprintf(cand, sizeof(cand), "std/%s.wr", m);
            msrc = read_entire_file(cand, NULL);
        }
        if (!msrc) {
            fprintf(stderr, "error: cannot find imported module '%s'\n", m);
            g_error_count++;
            return;
        }
        /*
         * SrcLoc stores the filename pointer in every token/AST node.
         * cand is stack storage, so retaining it makes imported diagnostics
         * and later code generation read a dangling filename after return.
         */
        char *module_filename = xstrdup(cand);
        char *normalized_module = normalize_indentation_source(module_filename, msrc);
        if (g_error_count > 0) return;
        TokenList mtoks = lex_source(module_filename, normalized_module);
        Program *mp = parse_program(&mtoks);
        if (g_error_count > 0) return;

        for (size_t j = 0; j < mp->struct_count; j++) {
            if (prog->struct_count >= SIZE_MAX / sizeof(StructDecl)) {
                fprintf(stderr, "fatal: imported declaration count overflow\\n");
                exit(1);
            }
            prog->structs = xrealloc(prog->structs, (prog->struct_count + 1) * sizeof(StructDecl));
            prog->structs[prog->struct_count++] = mp->structs[j];
        }
        for (size_t j = 0; j < mp->enum_count; j++) {
            if (prog->enum_count >= SIZE_MAX / sizeof(EnumDecl)) {
                fprintf(stderr, "fatal: imported declaration count overflow\\n");
                exit(1);
            }
            prog->enums = xrealloc(prog->enums, (prog->enum_count + 1) * sizeof(EnumDecl));
            prog->enums[prog->enum_count++] = mp->enums[j];
        }
        for (size_t j = 0; j < mp->const_count; j++) {
            if (prog->const_count >= SIZE_MAX / sizeof(ConstDecl)) {
                fprintf(stderr, "fatal: imported declaration count overflow\\n");
                exit(1);
            }
            prog->consts = xrealloc(prog->consts, (prog->const_count + 1) * sizeof(ConstDecl));
            prog->consts[prog->const_count++] = mp->consts[j];
        }
        for (size_t j = 0; j < mp->fn_count; j++) {
            if (prog->fn_count >= SIZE_MAX / sizeof(FnDecl)) {
                fprintf(stderr, "fatal: imported declaration count overflow\\n");
                exit(1);
            }
            prog->fns = xrealloc(prog->fns, (prog->fn_count + 1) * sizeof(FnDecl));
            prog->fns[prog->fn_count++] = mp->fns[j];
        }
    }
}

static int compile_file(const char *argv0, const char *input_path, const char *out_path,
                        const char *backend, bool release, bool check_only) {
    g_error_count = 0;
    g_warn_count = 0;

    size_t len = 0;
    char *src = read_entire_file(input_path, &len);
    if (!src) {
        fprintf(stderr, "error: cannot read '%s'\n", input_path);
        return 1;
    }

    char *normalized_src = normalize_indentation_source(input_path, src);
    TokenList toks = lex_source(input_path, normalized_src);
    if (g_error_count > 0) return 1;

    Program *prog = parse_program(&toks);
    if (g_error_count > 0) return 1;
    resolve_imports(input_path, prog);
    if (g_error_count > 0) return 1;

    if (!sema_analyze(prog)) return 1;
    if (check_only) return 0;

    if (strcmp(backend, "wasm") == 0) {
        if (!codegen_wasm(prog, out_path)) {
            fprintf(stderr, "error: wasm codegen failed (%s: %s)\n", out_path, strerror(errno));
            return 1;
        }
        return 0;
    }
    if (strcmp(backend, "arm64") == 0) {
        if (!codegen_arm64(prog, out_path)) {
            fprintf(stderr, "error: arm64 codegen failed (%s: %s)\n", out_path, strerror(errno));
            return 1;
        }
        return 0;
    }

    char rt_dir[512];
    find_rt_dir(argv0, rt_dir, sizeof(rt_dir));

    char rt_inc[520];
    char rt_src[540];
    snprintf(rt_inc, sizeof(rt_inc), "-I%s", rt_dir);
    snprintf(rt_src, sizeof(rt_src), "%s/worst_rt.c", rt_dir);

    char tdir[512];
    if (!make_secure_tmpdir(tdir, sizeof(tdir))) {
        fprintf(stderr, "error: cannot create temp directory in '%s': %s\n", worst_tmp_dir(), strerror(errno));
        return 1;
    }

    char tmp_src[540];
    int rc = 1;
    char *argv_cc[24];
    int ai = 0;
    const char *cc = getenv("WORST_CC");
    if (!cc || !*cc) cc = "gcc";
    const char *sanitize_env = getenv("WORST_SANITIZE");
    int sanitize_generated = sanitize_env && strcmp(sanitize_env, "1") == 0;

    if (strcmp(backend, "x86_64") == 0) {
        snprintf(tmp_src, sizeof(tmp_src), "%s/out.s", tdir);
        if (!codegen_x86_64(prog, tmp_src)) {
            fprintf(stderr, "error: x86_64 codegen failed (%s: %s)\n", tmp_src, strerror(errno));
            rmdir(tdir);
            return 1;
        }
        argv_cc[ai++] = (char *)cc;
        if (release) {
            argv_cc[ai++] = "-O2";
            argv_cc[ai++] = "-s";
        } else {
            argv_cc[ai++] = "-g";
        }
        if (sanitize_generated) {
            argv_cc[ai++] = "-fsanitize=address,undefined";
            argv_cc[ai++] = "-fno-omit-frame-pointer";
        }
        argv_cc[ai++] = "-pthread";
        argv_cc[ai++] = rt_inc;
        argv_cc[ai++] = tmp_src;
        argv_cc[ai++] = rt_src;
        argv_cc[ai++] = "-o";
        argv_cc[ai++] = (char *)out_path;
        argv_cc[ai++] = "-lm";
        argv_cc[ai] = NULL;
    } else if (strcmp(backend, "c") == 0) {
        snprintf(tmp_src, sizeof(tmp_src), "%s/out.c", tdir);
        if (!codegen_c(prog, tmp_src)) {
            fprintf(stderr, "error: C codegen failed (%s: %s)\n", tmp_src, strerror(errno));
            rmdir(tdir);
            return 1;
        }
        argv_cc[ai++] = (char *)cc;
        argv_cc[ai++] = "-std=c11";
        if (release) {
            argv_cc[ai++] = "-O3";
            argv_cc[ai++] = "-march=native";
            argv_cc[ai++] = "-funroll-loops";
            argv_cc[ai++] = "-s";
        } else {
            argv_cc[ai++] = "-O0";
            argv_cc[ai++] = "-g";
        }
        if (sanitize_generated) {
            argv_cc[ai++] = "-fsanitize=address,undefined";
            argv_cc[ai++] = "-fno-omit-frame-pointer";
        }
        argv_cc[ai++] = "-pthread";
        argv_cc[ai++] = rt_inc;
        argv_cc[ai++] = tmp_src;
        argv_cc[ai++] = rt_src;
        argv_cc[ai++] = "-o";
        argv_cc[ai++] = (char *)out_path;
        argv_cc[ai++] = "-lm";
        argv_cc[ai] = NULL;
    } else {
        fprintf(stderr, "error: unknown backend '%s' (expected x86_64, c, wasm, or arm64)\n", backend);
        rmdir(tdir);
        return 1;
    }

    rc = run_argv(argv_cc);
    unlink(tmp_src);
    rmdir(tdir);
    if (rc != 0) {
        fprintf(stderr, "error: backend compilation/linking failed (exit %d)\n", rc);
        return 1;
    }
    return 0;
}

static int cmp_str_ptr(const void *a, const void *b) {
    const char *sa = *(const char *const *)a;
    const char *sb = *(const char *const *)b;
    return strcmp(sa, sb);
}

static int cmd_new(const char *name) {
    if (!is_safe_name(name)) {
        fprintf(stderr, "error: invalid project name '%s' (use [a-zA-Z0-9_-])\n", name);
        return 1;
    }
    mkdir(name, 0755);
    char p[512];
    snprintf(p, sizeof(p), "%s/src", name);
    mkdir(p, 0755);

    snprintf(p, sizeof(p), "%s/worst.toml", name);
    FILE *f = fopen(p, "w");
    if (!f) return 1;
    fprintf(f, "[package]\nname = \"%s\"\nversion = \"0.1.0\"\nedition = \"2026\"\n", name);
    fclose(f);

    snprintf(p, sizeof(p), "%s/src/main.wr", name);
    f = fopen(p, "w");
    if (!f) return 1;
    fprintf(f, "module main;\n\nfn main() -> i64 {\n    println_str(\"Hello from WORST!\");\n    return 0;\n}\n");
    fclose(f);
    printf("Created WORST project '%s'\n", name);
    return 0;
}

static int cmd_pkg(int argc, char **argv) {
    const char *sub = argc >= 3 ? argv[2] : "list";
    if (strcmp(sub, "init") == 0) {
        const char *name = argc >= 4 ? argv[3] : "worst_app";
        return cmd_new(name);
    }
    if (strcmp(sub, "list") == 0) {
        char *toml = read_entire_file("worst.toml", NULL);
        if (toml) {
            printf("=== worst.toml ===\n%s\n", toml);
            free(toml);
        } else {
            printf("No worst.toml in current directory.\n");
        }
        printf("Available std/ modules:\n");
        DIR *d = opendir("std");
        if (!d) {
            printf("  (none found)\n");
            return 0;
        }
        char *names[256];
        size_t count = 0;
        struct dirent *ent;
        while ((ent = readdir(d)) != NULL && count < 256) {
            size_t len = strlen(ent->d_name);
            if (len > 3 && strcmp(ent->d_name + len - 3, ".wr") == 0) {
                names[count++] = xstrdup(ent->d_name);
            }
        }
        closedir(d);
        qsort(names, count, sizeof(char *), cmp_str_ptr);
        for (size_t i = 0; i < count; i++) {
            printf("std/%s\n", names[i]);
            free(names[i]);
        }
        if (count == 0) printf("  (none found)\n");
        return 0;
    }
    if (strcmp(sub, "add") == 0) {
        if (argc < 5) {
            fprintf(stderr, "usage: worst pkg add <name> <version>\n");
            return 1;
        }
        const char *dep = argv[3];
        const char *ver = argv[4];
        if (!is_safe_name(dep)) {
            fprintf(stderr, "error: invalid dependency name '%s'\n", dep);
            return 1;
        }
        char *toml = read_entire_file("worst.toml", NULL);
        FILE *f = fopen("worst.toml", "a");
        if (!f) {
            fprintf(stderr, "error: cannot open worst.toml for writing\n");
            free(toml);
            return 1;
        }
        if (!toml || !strstr(toml, "[dependencies]")) {
            fprintf(f, "\n[dependencies]\n");
        }
        fprintf(f, "%s = \"%s\"\n", dep, ver);
        fclose(f);
        free(toml);
        printf("Added dependency %s = \"%s\" to worst.toml\n", dep, ver);
        return 0;
    }
    if (strcmp(sub, "lock") == 0) {
        const char *lock_path = argc >= 4 ? argv[3] : "worst.lock";
        FILE *f = fopen(lock_path, "w");
        if (!f) {
            fprintf(stderr, "error: cannot write lockfile '%s': %s\n", lock_path, strerror(errno));
            return 1;
        }
        fprintf(f, "# WORST Lockfile (deterministic local std/ hashes)\nversion = 1\n\n");
        const char *mods[] = {"base64","bits","cli","csv","fs","hash","http","json","linalg","log","map","math","mem","net","nn","option","rand","sort","string","sync","tensor","thread","time","vec", NULL};
        for (int i = 0; mods[i]; i++) {
            char mpath[128];
            size_t mlen = 0;
            snprintf(mpath, sizeof(mpath), "std/%s.wr", mods[i]);
            char *msrc = read_entire_file(mpath, &mlen);
            if (!msrc) continue;
            unsigned long long h = 14695981039346656037ULL;
            for (size_t k = 0; k < mlen; k++) {
                h = (h ^ (unsigned char)msrc[k]) * 1099511628211ULL;
            }
            fprintf(f, "[[std_module]]\nname = \"%s\"\nbytes = %zu\nfnv1a64 = \"%016llx\"\n\n", mods[i], mlen, h);
            free(msrc);
        }
        fclose(f);
        printf("Wrote lockfile '%s'\n", lock_path);
        return 0;
    }
    fprintf(stderr, "usage: worst pkg <init|list|add|lock> ...\n");
    return 1;
}

static int cmd_doc(const char *input_path) {
    char *src = read_entire_file(input_path, NULL);
    if (!src) return 1;
    char *normalized_src = normalize_indentation_source(input_path, src);
    if (g_error_count > 0) return 1;
    TokenList toks = lex_source(input_path, normalized_src);
    if (g_error_count > 0) return 1;
    Program *prog = parse_program(&toks);
    if (g_error_count > 0) return 1;
    if (!sema_analyze(prog)) return 1;

    printf("# Module `%s`\n\n", prog->module_name ? prog->module_name : "anonymous");
    if (prog->struct_count > 0) {
        printf("## Structs\n\n");
        for (size_t i = 0; i < prog->struct_count; i++) {
            printf("- `%s%s` (%zu fields)\n",
                   prog->structs[i].is_own ? "own struct " : "struct ",
                   prog->structs[i].name, prog->structs[i].field_count);
        }
        printf("\n");
    }
    if (prog->fn_count > 0) {
        printf("## Functions\n\n");
        for (size_t i = 0; i < prog->fn_count; i++) {
            const FnDecl *fn = &prog->fns[i];
            printf("- `fn %s%s%s(",
                   fn->impl_type ? fn->impl_type : "",
                   fn->impl_type ? "::" : "",
                   fn->name);
            for (size_t p = 0; p < fn->param_count; p++) {
                if (p > 0) printf(", ");
                printf("%s: %s", fn->params[p].name, type_to_str(fn->params[p].resolved_type));
            }
            printf(") -> %s`\n", type_to_str(fn->ret_type));
        }
    }
    return 0;
}

static int cmd_doctor(void) {
    printf("WORST Toolchain %s\n", WORST_VERSION);
#if defined(__aarch64__) || defined(_M_ARM64)
    printf("Host OS/Arch: aarch64 (ARM64)\n");
#elif defined(__x86_64__) || defined(_M_X64)
    printf("Host OS/Arch: x86_64\n");
#else
    printf("Host OS/Arch: unknown\n");
#endif
    const char *cc = getenv("WORST_CC");
    if (!cc || !*cc) cc = "gcc";
    char *v_cc[]  = {(char *)cc, "--version", NULL};
    char *v_as[]  = {"as",  "--version", NULL};
    char *v_ld[]  = {"ld",  "--version", NULL};
    printf("Checking C compiler (%s): ", cc);
    fflush(stdout);
    if (print_first_line_of_cmd(v_cc) != 0) printf("MISSING\n");
    printf("Checking as:  ");
    fflush(stdout);
    if (print_first_line_of_cmd(v_as) != 0) printf("MISSING\n");
    printf("Checking ld:  ");
    fflush(stdout);
    if (print_first_line_of_cmd(v_ld) != 0) printf("MISSING\n");
    return 0;
}

static int cmd_target(void) {
    printf("WORST Target Support Matrix:\n");
    printf("  x86_64-linux-gnu   [IMPLEMENTED] (Native x86-64 ASM + C11 backend, tested)\n");
    printf("  aarch64-linux-gnu  [EXPERIMENTAL] (ARM64 AAPCS64 ASM via --backend=arm64; C11 backend portable)\n");
    printf("  aarch64-android    [PARTIAL]     (Termux/Clang C11 compatibility hardened; unverified on device here)\n");
    printf("  wasm32-wat         [EXPERIMENTAL] (WebAssembly Text backend via --backend=wasm)\n");
    printf("  x86_64-windows     [PLANNED]     (PE/COFF + MinGW/MSVC)\n");
    return 0;
}

static int cmd_clean(void) {
    const char *artifacts[] = {"a.out", "worst_fs_test.bin", NULL};
    int removed = 0;
    for (int i = 0; artifacts[i]; i++) {
        if (unlink(artifacts[i]) == 0) removed++;
    }
    printf("Cleaned %d local artifact(s).\n", removed);
    return 0;
}

static void print_usage(void) {
    printf("WORST %s - Systems Programming Language Toolchain\n", WORST_VERSION);
    printf("Usage:\n");
    printf("  worst new <name>             Create a new WORST project\n");
    printf("  worst build <file.wr> [opts] Compile to native executable\n");
    printf("  worst run <file.wr> [opts]   Compile and execute\n");
    printf("  worst check <file.wr>        Typecheck & borrow-check only\n");
    printf("  worst fmt <file.wr> [--write] Format WORST source\n");
    printf("  worst lint <file.wr>         Run static linter\n");
    printf("  worst doc <file.wr>          Generate Markdown documentation\n");
    printf("  worst ir <file.wr>           Dump optimized SSA IR (const-fold + DCE)\n");
    printf("  worst pkg <init|list|add|lock> Manage WORST packages and worst.toml\n");
    printf("  worst test                   Run compiler & language test suite\n");
    printf("  worst bench                  Run comparative benchmark suite\n");
    printf("  worst clean                  Remove local build artifacts\n");
    printf("  worst lsp                    Start LSP server (0.3.0-experimental)\n");
    printf("  worst profile <file.wr>      Compile, run, and report CPU/wall/RSS metrics\n");
    printf("  worst target                 List target architectures\n");
    printf("  worst doctor                 Inspect toolchain environment\n");
    printf("Options:\n");
    printf("  -o <path>                    Output binary path\n");
    printf("  --backend=x86_64|c|wasm|arm64 Select codegen backend (default: host-aware)\n");
    printf("  --release                    Enable optimizations & strip symbols\n");
}

int main(int argc, char **argv) {
    if (argc < 2) {
        print_usage();
        return 0;
    }

    const char *cmd = argv[1];
    if (strcmp(cmd, "--version") == 0 || strcmp(cmd, "-v") == 0) {
        printf("worst %s\n", WORST_VERSION);
        return 0;
    }
    if (strcmp(cmd, "help") == 0 || strcmp(cmd, "--help") == 0) {
        print_usage();
        return 0;
    }
    if (strcmp(cmd, "doctor") == 0) return cmd_doctor();
    if (strcmp(cmd, "target") == 0) return cmd_target();
    if (strcmp(cmd, "clean") == 0) return cmd_clean();
    if (strcmp(cmd, "lsp") == 0) {
        char *largv[] = {"python3", "tools/worst_lsp.py", NULL};
        return run_argv(largv) == 0 ? 0 : 1;
    }
    if (strcmp(cmd, "pkg") == 0) return cmd_pkg(argc, argv);
    if (strcmp(cmd, "new") == 0) {
        if (argc < 3) { fprintf(stderr, "usage: worst new <name>\n"); return 1; }
        return cmd_new(argv[2]);
    }
    if (strcmp(cmd, "test") == 0) {
        char *targv[] = {"python3", "tests/run_tests.py", NULL};
        return run_argv(targv) == 0 ? 0 : 1;
    }
    if (strcmp(cmd, "bench") == 0) {
        char *bargv[] = {"python3", "benchmarks/run_benchmarks.py", NULL};
        return run_argv(bargv) == 0 ? 0 : 1;
    }

    if (argc < 3) {
        fprintf(stderr, "error: missing input file for '%s'\n", cmd);
        return 1;
    }

    const char *input_path = argv[2];
    const char *out_path = "a.out";
#if defined(__x86_64__) || defined(_M_X64)
    const char *backend = "x86_64";
#else
    const char *backend = "c";
#endif
    bool release = false;
    bool write_fmt = false;

    for (int i = 3; i < argc; i++) {
        if (strcmp(argv[i], "-o") == 0 && i + 1 < argc) {
            out_path = argv[++i];
        } else if (strncmp(argv[i], "--backend=", 10) == 0) {
            backend = argv[i] + 10;
        } else if (strcmp(argv[i], "--release") == 0) {
            release = true;
        } else if (strcmp(argv[i], "--write") == 0) {
            write_fmt = true;
        }
    }

    if (strcmp(cmd, "check") == 0) {
        return compile_file(argv[0], input_path, out_path, backend, release, true);
    }
    if (strcmp(cmd, "build") == 0) {
        return compile_file(argv[0], input_path, out_path, backend, release, false);
    }
    if (strcmp(cmd, "run") == 0) {
        char tdir[512];
        if (!make_secure_tmpdir(tdir, sizeof(tdir))) {
            fprintf(stderr, "error: cannot create temp directory in '%s': %s\n", worst_tmp_dir(), strerror(errno));
            return 1;
        }
        char tmp_bin[540];
        snprintf(tmp_bin, sizeof(tmp_bin), "%s/app", tdir);
        int rc = compile_file(argv[0], input_path, tmp_bin, backend, release, false);
        if (rc != 0) {
            unlink(tmp_bin);
            rmdir(tdir);
            return rc;
        }
        char *rargv[] = {tmp_bin, NULL};
        int run_rc = run_argv(rargv);
        unlink(tmp_bin);
        rmdir(tdir);
        return run_rc < 0 ? 1 : run_rc;
    }
    if (strcmp(cmd, "fmt") == 0) {
        char *src = read_entire_file(input_path, NULL);
        if (!src) return 1;
        char *normalized_src = normalize_indentation_source(input_path, src);
        if (g_error_count > 0) return 1;
        char *fmted = format_source(input_path, normalized_src);
        if (write_fmt) {
            FILE *f = fopen(input_path, "w");
            if (!f) return 1;
            fputs(fmted, f);
            fclose(f);
        } else {
            fputs(fmted, stdout);
        }
        return 0;
    }
    if (strcmp(cmd, "lint") == 0) {
        char *src = read_entire_file(input_path, NULL);
        if (!src) return 1;
        char *normalized_src = normalize_indentation_source(input_path, src);
        if (g_error_count > 0) return 1;
        TokenList toks = lex_source(input_path, normalized_src);
        Program *prog = parse_program(&toks);
        if (g_error_count > 0) return 1;
        sema_analyze(prog);
        lint_program(prog);
        return g_error_count > 0 ? 1 : 0;
    }
    if (strcmp(cmd, "doc") == 0) {
        return cmd_doc(input_path);
    }
    if (strcmp(cmd, "profile") == 0) {
        char tdir[512];
        if (!make_secure_tmpdir(tdir, sizeof(tdir))) {
            fprintf(stderr, "error: cannot create temp directory in '%s': %s\n", worst_tmp_dir(), strerror(errno));
            return 1;
        }
        char tmp_bin[540];
        snprintf(tmp_bin, sizeof(tmp_bin), "%s/app", tdir);
        struct timespec c0, c1, r0, r1;
        clock_gettime(CLOCK_MONOTONIC, &c0);
        int rc = compile_file(argv[0], input_path, tmp_bin, backend, release, false);
        clock_gettime(CLOCK_MONOTONIC, &c1);
        if (rc != 0) { unlink(tmp_bin); rmdir(tdir); return rc; }

        clock_gettime(CLOCK_MONOTONIC, &r0);
        char *rargv[] = {tmp_bin, NULL};
        int run_rc = run_argv(rargv);
        clock_gettime(CLOCK_MONOTONIC, &r1);
        struct rusage ru;
        getrusage(RUSAGE_CHILDREN, &ru);
        unlink(tmp_bin);
        rmdir(tdir);

        double comp_ms = (c1.tv_sec - c0.tv_sec) * 1000.0 + (c1.tv_nsec - c0.tv_nsec) / 1e6;
        double wall_ms = (r1.tv_sec - r0.tv_sec) * 1000.0 + (r1.tv_nsec - r0.tv_nsec) / 1e6;
        double user_ms = ru.ru_utime.tv_sec * 1000.0 + ru.ru_utime.tv_usec / 1000.0;
        double sys_ms  = ru.ru_stime.tv_sec * 1000.0 + ru.ru_stime.tv_usec / 1000.0;
        printf("WORST Profile (%s, backend=%s, release=%s)\n", input_path, backend, release ? "true" : "false");
        printf("  compile_ms: %.2f\n  wall_ms:    %.2f\n  user_ms:    %.2f\n  sys_ms:     %.2f\n  max_rss_kb: %ld\n  exit_code:  %d\n",
               comp_ms, wall_ms, user_ms, sys_ms, ru.ru_maxrss, run_rc);
        return run_rc == 0 ? 0 : 1;
    }
    if (strcmp(cmd, "ir") == 0) {
        char *src = read_entire_file(input_path, NULL);
        if (!src) return 1;
        char *normalized_src = normalize_indentation_source(input_path, src);
        if (g_error_count > 0) return 1;
        TokenList toks = lex_source(input_path, normalized_src);
        if (g_error_count > 0) return 1;
        Program *prog = parse_program(&toks);
        if (g_error_count > 0) return 1;
        resolve_imports(input_path, prog);
        if (g_error_count > 0) return 1;
        if (!sema_analyze(prog)) return 1;
        return ir_dump_program(prog) ? 0 : 1;
    }

    fprintf(stderr, "unknown command '%s'\n", cmd);
    return 1;
}
