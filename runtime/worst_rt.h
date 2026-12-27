#ifndef WORST_RT_H
#define WORST_RT_H

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

typedef struct {
    const uint8_t *ptr;
    size_t len;
} worst_str;

typedef struct {
    void *ptr;
    size_t len;
} worst_slice;

#if defined(__GNUC__) || defined(__clang__)
#define WORST_NORETURN __attribute__((noreturn))
#define WORST_MALLOC __attribute__((malloc))
#define WORST_UNLIKELY(x) __builtin_expect(!!(x), 0)
#else
#define WORST_NORETURN
#define WORST_MALLOC
#define WORST_UNLIKELY(x) (x)
#endif

WORST_NORETURN void worst_bounds_panic(size_t idx, size_t len);
WORST_NORETURN void worst_slice_range_panic(size_t lo, size_t hi, size_t len);

#ifdef WORST_C_BACKEND
static inline size_t worst_bounds_check(size_t idx, size_t len) {
    if (WORST_UNLIKELY(idx >= len)) worst_bounds_panic(idx, len);
    return idx;
}
static inline size_t worst_slice_range_check(size_t lo, size_t hi, size_t len) {
    if (WORST_UNLIKELY(lo > hi || hi > len)) worst_slice_range_panic(lo, hi, len);
    return hi - lo;
}
#else
size_t worst_bounds_check(size_t idx, size_t len);
size_t worst_slice_range_check(size_t lo, size_t hi, size_t len);
#endif

static inline worst_slice worst_slice_make(void *base, size_t lo, size_t hi,
                                           size_t len, size_t elem_size) {
    if (WORST_UNLIKELY(lo > hi || hi > len)) worst_slice_range_panic(lo, hi, len);
    if (WORST_UNLIKELY(elem_size != 0 && lo > SIZE_MAX / elem_size))
        worst_slice_range_panic(lo, hi, len);
    size_t byte_offset = lo * elem_size;
    uintptr_t address = (uintptr_t)base;
    if (WORST_UNLIKELY(byte_offset > UINTPTR_MAX - address))
        worst_slice_range_panic(lo, hi, len);
    if (WORST_UNLIKELY(base == NULL && byte_offset != 0))
        worst_slice_range_panic(lo, hi, len);
    worst_slice result = {0};
    result.ptr = byte_offset == 0 ? base : (void *)(address + byte_offset);
    result.len = hi - lo;
    return result;
}

void worst_print_str(worst_str s);
void worst_println_str(worst_str s);
void worst_print_i64(int64_t v);
void worst_println_i64(int64_t v);
void worst_print_f64(double v);
void worst_println_f64(double v);
WORST_MALLOC uint8_t *worst_alloc_bytes(size_t size);
void worst_free_bytes(uint8_t *ptr);
WORST_NORETURN void worst_panic(worst_str s);
uint64_t worst_clock_ns(void);
void worst_sleep_ms(int64_t ms);
double worst_exp_f64(double x);
double worst_sqrt_f64(double x);
int32_t worst_has_avx512(void);
int32_t worst_has_avx2(void);
uint32_t worst_cpu_caps(void);

/* Stage 1 File I/O primitives */
int64_t worst_fs_exists(worst_str path);
int64_t worst_fs_size(worst_str path);
int64_t worst_fs_write_bytes(worst_str path, const uint8_t *buf, size_t len);
int64_t worst_fs_read_bytes(worst_str path, uint8_t *buf, size_t max_len);
int64_t worst_fs_remove(worst_str path);

/* Stage 1 Concurrency / Atomic primitives */
int64_t worst_num_cpus(void);
int64_t worst_atomic_load_i64(const int64_t *ptr);
void worst_atomic_store_i64(int64_t *ptr, int64_t val);
int64_t worst_atomic_add_i64(int64_t *ptr, int64_t delta);
int64_t worst_atomic_cas_i64(int64_t *ptr, int64_t expected, int64_t desired);

/* Stage 1 OS Threading (pthread) primitives */
uint64_t worst_thread_id(void);
int64_t worst_par_sum_i64(const int64_t *ptr, size_t len, int64_t nthreads);
void worst_par_matmul_f64(const double *a, const double *b, double *c, size_t n, int64_t nthreads);

/* Stage 1 POSIX TCP loopback networking primitives */
int64_t worst_tcp_listen(int64_t port);
int64_t worst_tcp_accept(int64_t listen_fd);
int64_t worst_tcp_connect_loopback(int64_t port);
int64_t worst_net_send(int64_t fd, const uint8_t *buf, size_t len);
int64_t worst_net_recv(int64_t fd, uint8_t *buf, size_t max_len);
int64_t worst_net_close(int64_t fd);

#endif /* WORST_RT_H */
