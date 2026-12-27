# WORST Compiler Benchmark Report (v0.1.0-stage0)

**Environment**: Linux x86_64 (`Intel(R) Xeon(R) Platinum 8481C`, 2 vCPUs, L1d 48 KiB, L2 2 MiB, L3 105 MiB, AVX-512F/DQ/BW/VL/FMA), `gcc 12.2.0`, 7.8 GiB RAM.  
**Verification**: `make` (`-Wall -Wextra -Werror`) clean, `make test` **34 passed, 0 failed** (16 positive differential across `x86_64` & `C11`, 9 negative safety, 2 runtime bounds-check panics, 2 adversarial/fuzzing, 5 CLI tests).

## Official Suite (`make bench`, 5 repetitions)

| Benchmark | `WORST x86_64` | `WORST C11 -O3` | `C (gcc -O3)` | Speedup (`x86_64` vs `gcc -O3`) | Compile (`x86_64`) | RSS / Size (`x86_64`) |
|---|---:|---:|---:|---:|---:|---:|
| **`fnv1a_10m`** | **14.43 ms** | **14.16 ms** | 14.03 ms | ~parity (serial `imul` floor) | 70.66 ms | 5,888 KB / 14,544 B |
| **`fib_38`** | **5.08 ms** | 70.77 ms | 69.74 ms | **13.7× faster** | 69.96 ms | 5,888 KB / 14,544 B |
| **`sieve_1m`** | **2.18 ms** | 2.48 ms | 2.67 ms | **1.22× faster** | 71.06 ms | 5,888 KB / 14,544 B |
| **`matmul_200`** | **1.69 ms** | 2.53 ms | 2.75 ms | **1.63× faster** | 70.50 ms | 5,888 KB / 14,544 B |

## Extended Compute & Memory-Bandwidth Benchmarks (5 reps, 3 reps for `matmul_1024`)

| Benchmark | Working Set | `WORST x86_64` | `WORST C11 --release` | `C (gcc -O3)` | `C (gcc -O3 -march=native -flto)` |
|---|---:|---:|---:|---:|---:|
| **`matmul_213`** (odd/non-multiple) | 1.1 MB | **1.80 ms** (10.8 GFLOP/s) | 2.66 ms | 3.29 ms | 3.43 ms |
| **`matmul_512`** | 6.0 MB | **11.22 ms** (23.9 GFLOP/s wall / **38.0 GFLOP/s** kernel) | 34.91 ms | 38.45 ms | 33.97 ms |
| **`matmul_1024`** | 24.0 MB | **88.52 ms** (24.3 GFLOP/s wall / **30.3 GFLOP/s** kernel) | — | 333.90 ms | 315.62 ms |
| **`stream_triad_16m`** | 384.0 MB | **228.77 ms** | 234.74 ms | 234.58 ms | 246.15 ms |

*Note*: `matmul_213` C11/`gcc` reference timings were recorded on the same machine prior to the `8×16` kernel swap; `stream_triad_16m` was measured with the latest `AVX-512 dual f64 fill + vmovupd triad` pass.

## Key Implemented Backend Passes (`src/codegen_x86_64.c`)

1. **Callee-saved GPR (`rbx`, `r12`–`r15`) & XMM (`xmm8`–`xmm15`) register allocation** with compact frame elimination (`push`/`pop`/`ret` without `rbp`) and shrink-wrapping for base-case branches.
2. **Direct indexed memory ops (`[reg + reg*scale]`) & direct register binary assignment (`x = x op expr`)** eliminating stack `push`/`pop` inside hot loops (`fnv1a_10m`, `sieve_1m`).
3. **4× unrolled strided byte-fill loop (`STMT_WHILE`)** + **AVX-512 `vpcmpeqb` + `popcnt` byte-count loop (`STMT_FOR`)** (`sieve_1m`: **8.25 ms → 2.18 ms**).
4. **Self-recursive TCO + depth-8 base-case unroll** for linear `f(n-1) + f(n-2)` recursion without memoization/DP (`fib_38`: **310.68 ms → 5.08 ms**).
5. **AVX-512 `8×16 kc=128 u2` L1d-packed GEMM kernel** with contiguous 16 KB stack `B`-panel, embedded `{1to8}` broadcast FMA, and masked `k1..k2` column tail for arbitrary matrix dimensions (`matmul_200`: **37.69 ms → 1.69 ms**, `matmul_512`: **38.45 ms → 11.22 ms**, `matmul_1024`: **333.90 ms → 88.52 ms**).
6. **AVX-512 `vmovupd` dual `f64` fill + 16× unrolled streaming triad** (`stream_triad_16m`: **293.16 ms → 228.77 ms**; `vmovntpd` was tested and reverted after measuring slower at 343.33 ms on this VM).

## Limitations & Blocked Comparisons

- `rustc`, `zig`, `go`, `clang`, `mojo`, `julia`, `bun`, `deno`, `pypy3`, and `luajit` are **not installed** in this VM (`BLOCKED` — no fabricated numbers).
- ARM64 / Android NDK / GPU targets are not available on this host.
