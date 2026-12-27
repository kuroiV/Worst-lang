# WORST Stage 1 Roadmap

## Completed in Stage 1 Milestone A–M
- **Milestone A–H**: CPUID dispatch, statement-level DWARF `.file`/`.loc`, `pthread`, POSIX loopback TCP, parallel GEMM (`std/linalg.wr`), `src/ir_ssa.c` (const-fold, DCE, CFG, Cooper–Harvey–Kennedy `idom` + dominance frontiers + `IR_PHI`, SSA value renaming, greedy graph-coloring regalloc), `--backend=wasm` (WAT), `worst pkg init|list|add|lock` (**48/48**).
- **Milestone I**: Total rename to **WORST** (`src/worst.h`, `runtime/worst_rt.{h,c}`, 33 `*.wr` files), **LICM pass**, `std/hash.wr`, `std/json.wr` (**50/50**).
- **Milestone J**: **Local CSE pass**, `std/sort.wr`, `std/time.wr` (**52/52**).
- **Milestone K**: Experimental **AArch64 (AAPCS64)** backend (`--backend=arm64`), `std/rand.wr`, `std/base64.wr` (**55/55**).
- **Milestone L**: Small-leaf function inlining analysis (`src/ir_ssa.c`), `std/csv.wr`, `std/cli.wr` (**57/57**).
- **Milestone M**: `std/bits.wr` (`rotl64`, `rotr64`, `popcount64`, `is_pow2_u64`, `next_pow2_u64`, `align_up`), `std/log.wr` (`log_info`, `log_warn`, `log_error`, `log_metric_i64`), Termux/Android/Clang compatibility hardening (`worst_tmp_dir()`, `strerror(errno)` errors, auto-arch detection, `-flto` removal) (**59/59**).

## Completed in Stage 1 Milestone N
- **Neural Network & Math Runtime (`std/nn.wr`, `runtime/worst_rt.{h,c}`)**:
  - Runtime builtins: `worst_exp_f64`, `worst_sqrt_f64` (linked with `-lm`).
  - `std/nn.wr`: `relu_inplace`, `dense_forward`, `softmax_inplace`, `argmax_f64`, `mse_loss`.
- **Lockfile Sync (`src/main.c`)**: `worst pkg lock` now hashes all **22** `std/*.wr` modules.
- **Tests**: `tests/pass/19_std_nn.wr` (2-layer MLP forward pass: `3 -> 2 (ReLU) -> 2 (Softmax)`) verified across both `x86_64` and `c` backends (**61/61 passed, 0 failed**).

## Remaining for Full Production Stage 1
1. **IR-Driven Codegen**: Feed `ir_ssa.c` directly into `codegen_x86_64.c` with actual inlining transformation.
2. **Type System & Ownership**: Generics with monomorphization, traits/interfaces, closures, Non-Lexical Lifetimes (NLL), per-field struct borrowing, and automatic `Drop` (RAII) on all exit paths.
3. **AI / ML Stack Beyond CPU Inference**: Autograd/backpropagation engine, tensor broadcasting, optimizers (SGD/Adam), model weight loading, and GPU/CUDA/Vulkan compute backends.
4. **Cross-Toolchain Validation & User Concurrency**: Binary `.wasm` (`wat2wasm`) and ARM64 (`aarch64-linux-gnu-gcc`) execution checks when toolchains are present, plus user-callable function pointers for arbitrary `pthread` tasks.
5. **Ecosystem**: Remote package registry in `worst pkg`, TLS/async I/O in `std/net.wr`.
