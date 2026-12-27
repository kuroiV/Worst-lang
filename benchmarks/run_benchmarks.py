import platform
#!/usr/bin/env python3
import os
import statistics
import subprocess
import sys
import tempfile
import time

WORST = "./worst"

BENCHMARKS = {
        "fnv1a_10m": {
        "expected": "13989",
        "worst": """module main;
fn main() -> i64 {
    let mut h: u64 = 14695981039346656037 as u64;
    let prime: u64 = 1099511628211 as u64;
    let n: i64 = 10000000;
    for i in 0..n {
        h = h ^ ((i & 255) as u64);
        h = h * prime;
    }
    println_i64((h & (65535 as u64)) as i64);
    return 0;
}
""",
        "c": """#include <stdio.h>
#include <stdint.h>
int main(void) {
    uint64_t h = 14695981039346656037ULL;
    uint64_t prime = 1099511628211ULL;
    int64_t n = 10000000;
    for (int64_t i = 0; i < n; i++) {
        h ^= (uint64_t)(i & 255);
        h *= prime;
    }
    printf("%lld\\n", (long long)(h & 65535ULL));
    return 0;
}
"""
    },
    "fib_38": {
        "expected": "39088169",
        "worst": """module main;
fn fib(n: i64) -> i64 {
    if n <= 1 { return n; }
    return fib(n - 1) + fib(n - 2);
}
fn main() -> i64 {
    println_i64(fib(38));
    return 0;
}
""",
        "c": """#include <stdio.h>
#include <stdint.h>
int64_t fib(int64_t n) {
    if (n <= 1) return n;
    return fib(n - 1) + fib(n - 2);
}
int main(void) {
    printf("%lld\\n", (long long)fib(38));
    return 0;
}
"""
    },
    "sieve_1m": {
        "expected": "78498",
        "worst": """module main;
fn main() -> i64 {
    let n: i64 = 1000000;
    let is_comp: *mut u8 = alloc_bytes(n as usize);
    let mut i: i64 = 2;
    unsafe {
        while i * i < n {
            if is_comp[i] == (0 as u8) {
                let mut j: i64 = i * i;
                while j < n {
                    is_comp[j] = 1 as u8;
                    j += i;
                }
            }
            i += 1;
        }
        let mut count: i64 = 0;
        for k in 2..n {
            if is_comp[k] == (0 as u8) {
                count += 1;
            }
        }
        println_i64(count);
    }
    free_bytes(is_comp);
    return 0;
}
""",
        "c": """#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
int main(void) {
    int64_t n = 1000000;
    uint8_t *is_comp = (uint8_t *)calloc((size_t)n, 1);
    for (int64_t i = 2; i * i < n; i++) {
        if (is_comp[i] == 0) {
            for (int64_t j = i * i; j < n; j += i) {
                is_comp[j] = 1;
            }
        }
    }
    int64_t count = 0;
    for (int64_t k = 2; k < n; k++) {
        if (is_comp[k] == 0) count++;
    }
    printf("%lld\\n", (long long)count);
    free(is_comp);
    return 0;
}
"""
    },
    "matmul_200": {
        "expected": "1",
        "worst": """module main;
fn main() -> i64 {
    let n: i64 = 200;
    let bytes: usize = (n * n * 8) as usize;
    let a: *mut f64 = alloc_bytes(bytes) as *mut f64;
    let b: *mut f64 = alloc_bytes(bytes) as *mut f64;
    let c: *mut f64 = alloc_bytes(bytes) as *mut f64;
    unsafe {
        for i in 0..(n * n) {
            a[i] = 1.001;
            b[i] = 0.999;
        }
        for i in 0..n {
            for k in 0..n {
                let aik: f64 = a[i * n + k];
                for j in 0..n {
                    c[i * n + j] = c[i * n + j] + aik * b[k * n + j];
                }
            }
        }
        if c[0] > 199.0 && c[0] < 201.0 {
            println_i64(1);
        } else {
            println_i64(0);
        }
    }
    free_bytes(a as *mut u8);
    free_bytes(b as *mut u8);
    free_bytes(c as *mut u8);
    return 0;
}
""",
        "c": """#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
int main(void) {
    int64_t n = 200;
    size_t bytes = (size_t)(n * n * 8);
    double *a = (double *)calloc(1, bytes);
    double *b = (double *)calloc(1, bytes);
    double *c = (double *)calloc(1, bytes);
    for (int64_t i = 0; i < n * n; i++) {
        a[i] = 1.001;
        b[i] = 0.999;
    }
    for (int64_t i = 0; i < n; i++) {
        for (int64_t k = 0; k < n; k++) {
            double aik = a[i * n + k];
            for (int64_t j = 0; j < n; j++) {
                c[i * n + j] += aik * b[k * n + j];
            }
        }
    }
    printf("%d\\n", (c[0] > 199.0 && c[0] < 201.0) ? 1 : 0);
    free(a); free(b); free(c);
    return 0;
}
"""
    }
}

def measure_run(bin_path, expected, reps=5):
    times_ms = []
    max_rss_kb = 0
    for _ in range(reps):
        t0 = time.perf_counter()
        # Use Python os.wait4 to get exact child maxrss
        p = subprocess.Popen([bin_path], stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        _, status, rusage = os.wait4(p.pid, 0)
        t1 = time.perf_counter()
        out = p.stdout.read().strip()
        p.stdout.close()
        p.stderr.close()
        if not os.WIFEXITED(status) or os.WEXITSTATUS(status) != 0 or out != expected:
            raise RuntimeError(f"Verification failed: got {out!r}, expected {expected!r}")
        times_ms.append((t1 - t0) * 1000.0)
        if rusage.ru_maxrss > max_rss_kb:
            max_rss_kb = rusage.ru_maxrss
    return statistics.median(times_ms), min(times_ms), max(times_ms), max_rss_kb

print(f"{'Benchmark':<12} | {'Target':<16} | {'Compile(ms)':<11} | {'Median(ms)':<10} | {'Min/Max(ms)':<15} | {'RSS(KB)':<8} | {'Size(B)':<8}")
print("-" * 96)

with tempfile.TemporaryDirectory() as tmp:
    for bname, spec in BENCHMARKS.items():
        sl_path = os.path.join(tmp, f"{bname}.wr")
        c_path = os.path.join(tmp, f"{bname}.c")
        with open(sl_path, "w") as f: f.write(spec["worst"])
        with open(c_path, "w") as f: f.write(spec["c"])

        targets = [
            *( [("WORST x86_64", [WORST, "build", sl_path, "--backend=x86_64", "--release", "-o"])]
               if platform.machine().lower() in ("x86_64", "amd64") else [] ),
            ("WORST C11 -O3", [WORST, "build", sl_path, "--backend=c", "--release", "-o"]),
            ("C (gcc -O3)", ["gcc", "-O3", "-s", c_path, "-o"]),
        ]
        for label, cmd_prefix in targets:
            bin_path = os.path.join(tmp, f"{bname}_{label.replace(' ', '_')}")
            t0 = time.perf_counter()
            res = subprocess.run(cmd_prefix + [bin_path], capture_output=True, text=True)
            t1 = time.perf_counter()
            if res.returncode != 0:
                print(f"{bname:<12} | {label:<16} | COMPILE FAILED: {res.stderr.strip()}")
                continue
            compile_ms = (t1 - t0) * 1000.0
            bin_sz = os.path.getsize(bin_path)
            med, mn, mx, rss = measure_run(bin_path, spec["expected"], reps=5)
            print(f"{bname:<12} | {label:<16} | {compile_ms:>11.2f} | {med:>10.2f} | {mn:>6.2f}/{mx:<8.2f} | {rss:>8} | {bin_sz:>8}")
