#define _GNU_SOURCE
#define _POSIX_C_SOURCE 200809L
#include "worst_rt.h"
#include <math.h>
#include <limits.h>
#include <errno.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

void worst_bounds_panic(size_t idx, size_t len) {
    fprintf(stderr, "WORST PANIC: index out of bounds (index=%zu, len=%zu)\n", idx, len);
    abort();
}

void worst_slice_range_panic(size_t lo, size_t hi, size_t len) {
    if (lo > hi) {
        fprintf(stderr, "WORST PANIC: slice start exceeds end (lo=%zu, hi=%zu)\n", lo, hi);
    } else {
        fprintf(stderr, "WORST PANIC: slice end out of bounds (hi=%zu, len=%zu)\n", hi, len);
    }
    abort();
}

size_t worst_bounds_check(size_t idx, size_t len) {
    if (WORST_UNLIKELY(idx >= len)) {
        worst_bounds_panic(idx, len);
    }
    return idx;
}

size_t worst_slice_range_check(size_t lo, size_t hi, size_t len) {
    if (WORST_UNLIKELY(lo > hi || hi > len)) {
        worst_slice_range_panic(lo, hi, len);
    }
    return hi - lo;
}

void worst_print_str(worst_str s) {
    if (s.ptr && s.len > 0) {
        fwrite(s.ptr, 1, s.len, stdout);
    }
}

void worst_println_str(worst_str s) {
    worst_print_str(s);
    putchar('\n');
}

void worst_print_i64(int64_t v) {
    printf("%lld", (long long)v);
}

void worst_println_i64(int64_t v) {
    printf("%lld\n", (long long)v);
}

void worst_print_f64(double v) {
    printf("%g", v);
}

void worst_println_f64(double v) {
    printf("%g\n", v);
}

uint8_t *worst_alloc_bytes(size_t size) {
    if (size == 0) size = 1;
    uint8_t *p = (uint8_t *)calloc(1, size);
    if (!p) {
        fprintf(stderr, "WORST PANIC: out of memory (requested %zu bytes)\n", size);
        abort();
    }
    return p;
}

void worst_free_bytes(uint8_t *ptr) {
    free(ptr);
}

void worst_panic(worst_str s) {
    fprintf(stderr, "WORST PANIC: ");
    if (s.ptr && s.len > 0) {
        fwrite(s.ptr, 1, s.len, stderr);
    }
    fputc('\n', stderr);
    abort();
}

uint64_t worst_clock_ns(void) {
    struct timespec ts = {0, 0};
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

void worst_sleep_ms(int64_t ms) {
    if (ms <= 0) return;
    struct timespec request;
    struct timespec remaining;
    request.tv_sec = (time_t)(ms / 1000);
    request.tv_nsec = (long)((ms % 1000) * 1000000L);
    while (nanosleep(&request, &remaining) != 0) {
        if (errno != EINTR) return;
        request = remaining;
    }
}

double worst_exp_f64(double x) { return exp(x); }
double worst_sqrt_f64(double x) { return sqrt(x); }

/* Runtime CPUID capability detection (safe on all x86_64 & non-x86_64 hosts) */
static pthread_once_t g_worst_caps_once = PTHREAD_ONCE_INIT;
static uint32_t g_worst_caps = 0;

static void worst_init_cpu_caps(void) {
    uint32_t caps = 0;
#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__))
    __builtin_cpu_init();
    if (__builtin_cpu_supports("avx2")) caps |= 1U;
    if (__builtin_cpu_supports("fma"))  caps |= 2U;
    if (__builtin_cpu_supports("avx512f") &&
        __builtin_cpu_supports("avx512dq") &&
        __builtin_cpu_supports("avx512bw") &&
        __builtin_cpu_supports("avx512vl")) {
        caps |= 4U;
    }
#endif
    g_worst_caps = caps;
}

uint32_t worst_cpu_caps(void) {
    (void)pthread_once(&g_worst_caps_once, worst_init_cpu_caps);
    return g_worst_caps;
}

int32_t worst_has_avx2(void) {
    return (worst_cpu_caps() & 3U) == 3U ? 1 : 0;
}

int32_t worst_has_avx512(void) {
    return (worst_cpu_caps() & 4U) == 4U ? 1 : 0;
}

/* Stage 1 File I/O primitives */
static int worst_str_to_cstr(worst_str s, char *out, size_t cap) {
    if (!s.ptr || s.len >= cap) return 0;
    /* Reject embedded NUL instead of silently truncating a path at C APIs. */
    if (memchr(s.ptr, '\0', s.len) != NULL) return 0;
    memcpy(out, s.ptr, s.len);
    out[s.len] = '\0';
    return 1;
}

int64_t worst_fs_exists(worst_str path) {
    char cpath[1024];
    if (!worst_str_to_cstr(path, cpath, sizeof(cpath))) return 0;
    return access(cpath, F_OK) == 0 ? 1 : 0;
}

int64_t worst_fs_size(worst_str path) {
    char cpath[1024];
    if (!worst_str_to_cstr(path, cpath, sizeof(cpath))) return -1;
    struct stat st;
    if (stat(cpath, &st) != 0) return -1;
    return (int64_t)st.st_size;
}

int64_t worst_fs_write_bytes(worst_str path, const uint8_t *buf, size_t len) {
    char cpath[1024];
    if (!worst_str_to_cstr(path, cpath, sizeof(cpath))) return -1;
    if (len > 0 && !buf) return -1;
    if (len > (size_t)INT64_MAX) return -1;
    FILE *f = fopen(cpath, "wb");
    if (!f) return -1;
    size_t written = len > 0 ? fwrite(buf, 1, len, f) : 0;
    int write_error = ferror(f);
    int close_error = fclose(f);
    if (write_error || close_error != 0 || written != len) return -1;
    return (int64_t)written;
}

int64_t worst_fs_read_bytes(worst_str path, uint8_t *buf, size_t max_len) {
    char cpath[1024];
    if (!worst_str_to_cstr(path, cpath, sizeof(cpath))) return -1;
    if (max_len > 0 && !buf) return -1;
    if (max_len > (size_t)INT64_MAX) return -1;
    FILE *f = fopen(cpath, "rb");
    if (!f) return -1;
    size_t n = max_len > 0 ? fread(buf, 1, max_len, f) : 0;
    int read_error = ferror(f);
    int close_error = fclose(f);
    if (read_error || close_error != 0) return -1;
    return (int64_t)n;
}

int64_t worst_fs_remove(worst_str path) {
    char cpath[1024];
    if (!worst_str_to_cstr(path, cpath, sizeof(cpath))) return -1;
    return unlink(cpath) == 0 ? 0 : -1;
}

/* Stage 1 Concurrency / Atomic primitives */
int64_t worst_num_cpus(void) {
    long n = sysconf(_SC_NPROCESSORS_ONLN);
    return n > 0 ? (int64_t)n : 1;
}

int64_t worst_atomic_load_i64(const int64_t *ptr) {
    return __atomic_load_n(ptr, __ATOMIC_SEQ_CST);
}

void worst_atomic_store_i64(int64_t *ptr, int64_t val) {
    __atomic_store_n(ptr, val, __ATOMIC_SEQ_CST);
}

int64_t worst_atomic_add_i64(int64_t *ptr, int64_t delta) {
    return __atomic_fetch_add(ptr, delta, __ATOMIC_SEQ_CST);
}

int64_t worst_atomic_cas_i64(int64_t *ptr, int64_t expected, int64_t desired) {
    int64_t exp = expected;
    return __atomic_compare_exchange_n(ptr, &exp, desired, 0,
                                       __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST) ? 1 : 0;
}

/* Stage 1 OS Threading (pthread) primitives */
typedef struct {
    const int64_t *ptr;
    size_t start;
    size_t end;
    uint64_t partial;
} WorstSumTask;

/* Reinterpret a modulo-2^64 sum as the corresponding two's-complement i64. */
static int64_t worst_i64_from_bits(uint64_t bits) {
    int64_t value;
    memcpy(&value, &bits, sizeof(value));
    return value;
}

static void *worst_sum_worker(void *arg) {
    WorstSumTask *t = (WorstSumTask *)arg;
    uint64_t acc = 0;
    for (size_t i = t->start; i < t->end; i++) {
        acc += (uint64_t)t->ptr[i];
    }
    t->partial = acc;
    return NULL;
}

uint64_t worst_thread_id(void) {
    return (uint64_t)(uintptr_t)pthread_self();
}

int64_t worst_par_sum_i64(const int64_t *ptr, size_t len, int64_t nthreads) {
    if (!ptr || len == 0) return 0;
    if (nthreads <= 1 || len < 1024) {
        uint64_t acc = 0;
        for (size_t i = 0; i < len; i++) acc += (uint64_t)ptr[i];
        return worst_i64_from_bits(acc);
    }
    if (nthreads > 64) nthreads = 64;
    size_t nt = (size_t)nthreads;
    if (nt > len) nt = len;
    pthread_t threads[64];
    WorstSumTask tasks[64];
    size_t chunk = len / nt + (len % nt != 0);
    size_t spawned = 0;
    for (size_t t = 0; t < nt; t++) {
        size_t s = t * chunk;
        if (s >= len) break;
        size_t e = chunk > len - s ? len : s + chunk;
        tasks[spawned].ptr = ptr;
        tasks[spawned].start = s;
        tasks[spawned].end = e;
        tasks[spawned].partial = 0;
        if (pthread_create(&threads[spawned], NULL, worst_sum_worker, &tasks[spawned]) != 0) {
            worst_sum_worker(&tasks[spawned]);
            threads[spawned] = 0;
        }
        spawned++;
    }
    uint64_t total = 0;
    for (size_t t = 0; t < spawned; t++) {
        if (threads[t]) pthread_join(threads[t], NULL);
        total += tasks[t].partial;
    }
    return worst_i64_from_bits(total);
}

typedef struct {
    const double *a;
    const double *b;
    double *c;
    size_t n;
    size_t i_start;
    size_t i_end;
} WorstGemmTask;

static void *worst_gemm_worker(void *arg) {
    WorstGemmTask *t = (WorstGemmTask *)arg;
    const double *a = t->a;
    const double *b = t->b;
    double *c = t->c;
    size_t n = t->n;
    const size_t BK = 64;
    for (size_t i = t->i_start; i < t->i_end; i++) {
        double *ci = c + i * n;
        for (size_t j = 0; j < n; j++) ci[j] = 0.0;
        for (size_t k0 = 0; k0 < n; k0 += BK) {
            size_t kend = k0 + BK < n ? k0 + BK : n;
            for (size_t k = k0; k < kend; k++) {
                double aik = a[i * n + k];
                const double *bk = b + k * n;
                for (size_t j = 0; j < n; j++) {
                    ci[j] += aik * bk[j];
                }
            }
        }
    }
    return NULL;
}

void worst_par_matmul_f64(const double *a, const double *b, double *c, size_t n, int64_t nthreads) {
    if (!a || !b || !c || n == 0 || n > (size_t)PTRDIFF_MAX / sizeof(double) / n) return;
    if (nthreads <= 1 || n < 64) {
        WorstGemmTask t = { a, b, c, n, 0, n };
        worst_gemm_worker(&t);
        return;
    }
    if (nthreads > 64) nthreads = 64;
    size_t nt = (size_t)nthreads;
    if (nt > n) nt = n;
    pthread_t threads[64];
    WorstGemmTask tasks[64];
    size_t chunk = n / nt + (n % nt != 0);
    size_t spawned = 0;
    for (size_t t = 0; t < nt; t++) {
        size_t s = t * chunk;
        if (s >= n) break;
        size_t e = chunk > n - s ? n : s + chunk;
        tasks[spawned] = (WorstGemmTask){ a, b, c, n, s, e };
        if (pthread_create(&threads[spawned], NULL, worst_gemm_worker, &tasks[spawned]) != 0) {
            worst_gemm_worker(&tasks[spawned]);
            threads[spawned] = 0;
        }
        spawned++;
    }
    for (size_t t = 0; t < spawned; t++) {
        if (threads[t]) pthread_join(threads[t], NULL);
    }
}

/* Stage 1 POSIX TCP loopback networking primitives */
int64_t worst_tcp_listen(int64_t port) {
    if (port < 0 || port > 65535) return -1;
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    int opt = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons((uint16_t)port);
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0 || listen(fd, 8) < 0) {
        close(fd);
        return -1;
    }
    return (int64_t)fd;
}

int64_t worst_tcp_accept(int64_t listen_fd) {
    if (listen_fd < 0 || listen_fd > INT_MAX) return -1;
    int cfd = accept((int)listen_fd, NULL, NULL);
    return cfd >= 0 ? (int64_t)cfd : -1;
}

int64_t worst_tcp_connect_loopback(int64_t port) {
    if (port < 0 || port > 65535) return -1;
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons((uint16_t)port);
    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        close(fd);
        return -1;
    }
    return (int64_t)fd;
}

int64_t worst_net_send(int64_t fd, const uint8_t *buf, size_t len) {
    if (fd < 0 || fd > INT_MAX || (len > 0 && !buf) || len > (size_t)SSIZE_MAX) return -1;
    int flags = 0;
#ifdef MSG_NOSIGNAL
    flags |= MSG_NOSIGNAL;
#elif defined(SO_NOSIGPIPE)
    int one = 1;
    (void)setsockopt((int)fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif
    ssize_t n = send((int)fd, buf, len, flags);
    return (int64_t)n;
}

int64_t worst_net_recv(int64_t fd, uint8_t *buf, size_t max_len) {
    if (fd < 0 || fd > INT_MAX || (max_len > 0 && !buf) || max_len > (size_t)SSIZE_MAX) return -1;
    ssize_t n = recv((int)fd, buf, max_len, 0);
    return (int64_t)n;
}

int64_t worst_net_close(int64_t fd) {
    if (fd < 0 || fd > INT_MAX) return -1;
    return close((int)fd) == 0 ? 0 : -1;
}
