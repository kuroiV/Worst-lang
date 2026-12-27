# Phase 2 — Compiler foundations

## Baseline (before Phase 2 changes)

The previous main revision was af503fce537f248f903ce739f4077ab842849de6.

The GitHub Actions run for that exact revision completed successfully:
- Linux x86-64: make clean all check and make test; **115 passed, 0 failed**.
- Linux ARM64: make clean all check and make test; **83 passed, 0 failed**. The ARM64 runner exercises the C backend; it does not execute x86-64 assembly.

A local make / make test invocation could not be performed in the editing environment because outbound DNS/network access to GitHub is unavailable. The CI results above are the actual pre-change command results, not a claim of a local run.

## Work plan

1. **Specification and test contract** — document current integer, overflow, evaluation-order, ownership, borrow, and unsafe behavior; compare backend stdout and exit status, not merely successful output text.
2. **Sanitizer/compiler matrix** — run the compiler test suite with GCC and Clang, and add AddressSanitizer + UndefinedBehaviorSanitizer jobs. Keep ARM64 C-backend coverage.
3. **Fuzzing coverage** — exercise lexer/parser/sema with mutated source and code generation with build attempts; report crashes distinctly from expected rejection. Increase coverage only while keeping CI bounded and reproducible.
4. **Diagnostics** — audit high-value safety/type errors for source location, cause, and actionable suggestions; add regression tests for each diagnostic improvement.
5. **Audit and report** — review src/, runtime/, std/, tests/, and docs; list unverified targets and unresolved safety/miscompile risks. Do not mark Phase 2 complete while sanitizer or differential jobs fail.

## Release gate reminder

A passing CI run is evidence for the cases executed, not a proof of safety. Version 1.0 still requires both-backend conformance, no known open safety/miscompile bugs, 24-hour fuzzing without crashes, and a clean first-program installation path.

## Phase 2 implementation status (current)

- [x] Expanded SPEC with integer widths, unsigned wrap, signed-overflow limits, call evaluation order, ownership, borrowing, unsafe, and target status.
- [x] Differential checks compare exact stdout and process exit status; a dedicated non-zero-exit regression and bounds-panic comparison are included.
- [x] CI matrix covers GCC, Clang, GCC ASan/UBSan, Clang ASan/UBSan, and the Linux ARM64 C backend.
- [x] Existing 300 mutated-input frontend smoke tests plus 80 code-generation build mutations.
- [x] Added a repeatable duration-based ASan/UBSan stress fuzzer and short CI smoke runs.
- [x] Key ownership, borrow, lifetime, and unsafe diagnostics now include actionable guidance; negative tests assert source:line:column locations and selected suggestions.
- [ ] The full sequential 24-hour fuzz campaign has **not yet been run**. It is manually launchable from GitHub Actions as described in README.
- [ ] Continue auditing runtime and standard-library behavior, especially unsafe boundaries, concurrency, and target-specific ABI assumptions.

## Additional Phase 2 audit results

- Generated-program builds now honor WORST_CC. GCC and Clang matrix jobs therefore compile the generated C and link native assembly with the selected compiler, rather than only compiling the compiler itself with different compilers.
- WORST_SANITIZE=1 adds ASan/UBSan to generated-program builds. Sanitizer CI consequently exercises both compiler internals and generated C/runtime behavior.
- Runtime hardening covers null-buffer rejection, file write/close failures, socket descriptor and port bounds, thread-safe CPU feature initialization, monotonic clock failure handling, and interrupted sleep.
- Standard-library guards cover dynamic buffer growth, arena arithmetic, hash-map capacity, null tensor/NN/hash/sort buffers, invalid alignment, and integer boundary handling.
- `thread.parallel_sum_i64` now uses unsigned modulo-2^64 accumulation in both sequential and worker paths, avoiding signed-overflow UB; a regression test checks the wrap result in both execution modes and on both available backends.
- `std/tensor.wr` and `std/nn.wr` reject dimensions before narrowing `usize` to signed `i64` loop indexes; matrix kernels also bound the element product so signed index arithmetic and `f64` pointer offsets stay representable. Regression cases cover oversized vector lengths and overflowing matrix dimensions.
- `thread.parallel_matmul_f64` is exposed as a standard-library wrapper. The runtime now bounds `n*n*sizeof(double)` by `PTRDIFF_MAX` before creating workers or performing pointer arithmetic; tests check a real 2x2 result and reject byte-size overflow sentinels.
- The duration-based mutation fuzzer now seeds from conformance tests, `std/`, `bootstrap/`, and recursive `examples/` sources rather than tests alone.
- `std/hash`, `sort`, `cli`, `csv`, `json`, `string`, `vec`, and `map` now validate signed-index limits before narrowing `usize`, allocating, or dereferencing buffers; raw-buffer entry points reject null pointers. Existing overflow diagnostics remain stable where tests depended on them.
- The POSIX runtime's `net_send` suppresses `SIGPIPE` (`MSG_NOSIGNAL`, with `SO_NOSIGPIPE` fallback) so a disconnected peer yields an ordinary `-1` I/O result. A C-level `socketpair` regression harness is run as part of `make test`.
- Borrow-root extraction now follows raw/reference dereference chains and resolves tracked reference variables to their original owner. A negative regression verifies that a second mutable borrow through `&mut *first` cannot bypass the root-level exclusivity check.
- Method-call semantic analysis now checks the implicit receiver borrow against explicit argument borrows and pre-existing tracked borrows; `counter.update(&mut counter.value)` is a negative regression.
- Direct reads of a root variable during an active mutable borrow are now rejected; access through the active reference remains the permitted path. A negative regression covers copying the original variable while `&mut` is live.
- x86_64 struct literals now copy nested struct/array/enum fields by value instead of storing the temporary aggregate address; the byte-copy helper handles 8/4/2/1-byte tails without overread. Regressions cover method access through a mutable reference and a 3-byte array field.
- Enum payload construction and match-pattern binding now preserve the resolved payload type and copy aggregate payloads by value (including non-word-sized arrays); string/slice payloads preserve both pointer and length words.
- x86_64 struct literal initialization now stores both pointer and length words for `str` and slice fields; dedicated differential regressions cover both field kinds.
- x86_64 field/index expressions now preserve aggregate addresses for struct/array/enum values and load both words for `str`/slice values; regressions cover nested struct value copies and fat-pointer field access.
- x86_64 aggregate assignment now copies struct/array/enum values into the destination storage by value, including non-word-sized tails; regression covers nested-field and whole-struct assignment.
- C11 fixed-array assignment now lowers to `memcpy` rather than illegal C array assignment; the shared aggregate-assignment regression checks nested array fields and whole-struct copies across both backends.
- Parallel work partitioning uses overflow-safe ceiling division and range ends; matrix multiplication rejects dimensions whose `n * n` element count would overflow `size_t`.
