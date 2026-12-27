# WORST — Audit Baseline Report

- **Project**: WORST (`worst 0.1.0-stage1`)
- **Audit Environment**: Linux `x86_64` (`6.12.117+`), `gcc (Debian 12.2.0-14+deb12u1) 12.2.0`, Python 3.11.2
- **Codebase Size**: `8,056` lines of C across 11 `src/*.c`/`*.h` files and 2 `runtime/*.c`/`*.h` files, plus `22` `std/*.wr` modules and `28` language tests (`19` pass, `9` fail).

## Architecture Inventory

| Component | Files | Status |
|---|---|---|
| Frontend | `src/lexer.c` (424 LOC), `src/parser.c` (754 LOC), `src/sema.c` (1,049 LOC) | Implemented (static typing, structs, enums, match, move/borrow checks, dangling-ref rejection, unsafe boundary) |
| SSA IR & Optimizer | `src/ir_ssa.c` (804 LOC) | Implemented (const-fold, DCE, CFG, Cooper–Harvey–Kennedy `idom`, `IR_PHI`, SSA renaming, LICM, local CSE, small-leaf inlining analysis, greedy regalloc) |
| Backends | `src/codegen_x86_64.c` (2,371 LOC), `src/codegen_c.c` (553 LOC), `src/codegen_wasm.c` (266 LOC), `src/codegen_arm64.c` (198 LOC) | `x86_64` & `c` verified on Linux x86-64; `wasm` & `arm64` emit experimental WAT/AAPCS64 asm |
| Runtime | `runtime/worst_rt.c` (387 LOC), `runtime/worst_rt.h` (89 LOC) | Implemented (CPUID dispatch, bounds-check panic, file I/O, TCP loopback, pthreads, `worst_exp_f64`, `worst_sqrt_f64`) |
| CLI & Tooling | `src/main.c` (553 LOC at baseline), `src/fmt.c` (93 LOC) | `build`, `run`, `check`, `fmt`, `lint`, `doc`, `ir`, `pkg`, `test`, `bench`, `target`, `doctor` |
| Standard Library | `std/*.wr` (22 modules) | `base64`, `bits`, `cli`, `csv`, `fs`, `hash`, `json`, `linalg`, `log`, `map`, `math`, `mem`, `net`, `nn`, `option`, `rand`, `sort`, `string`, `sync`, `thread`, `time`, `vec` |

## Baseline Test Results (Pre-Hardening)
- `make clean && make` (`-std=c11 -O2 -Wall -Wextra -Werror`): **0 errors, 0 warnings**
- `python3 tests/run_tests.py`: **61 passed, 0 failed**

## Baseline Security Findings (Pre-Hardening)
1. **CRITICAL — CWE-78 Shell Command Injection** in `src/main.c:249` (`system(cmd)` interpolating `-o` output path).
2. **HIGH — Unnecessary `system()` Calls** in `src/main.c` lines 295, 397, 400, 403, 462, 465, 506.
3. **MEDIUM — Predictable Temp Files (CWE-377)** using PID-only names (`worst_out_<pid>.s/.c`, `worst_run_<pid>`).
4. **MEDIUM — Path Traversal Risk** in `resolve_imports()` and `cmd_new()`.
5. **LOW — Hardcoded Fallback Path** in `find_rt_dir()` (`src/main.c:122`).

## Missing / Not Yet Implemented (Honest Gap List)
- Generics with monomorphization, traits/interfaces, closures, NLL, automatic `Drop` (RAII).
- IR-driven codegen feeding `ir_ssa.c` directly into `codegen_x86_64.c`.
- Language Server Protocol (LSP), debugger integration beyond DWARF `.file`/`.loc`, remote package registry.
- Full AI/ML stack: autograd/backprop, optimizers (SGD/Adam), GPU/CUDA/Vulkan compute.
- Verified execution on `aarch64-linux-gnu`, `aarch64-android` (Termux/NDK), `wasm32-wasi`, `x86_64-windows`, `macos`.
- Self-hosting (compiler is currently 100% C11).
