# WORST Capability Audit (Repository Snapshot)

Audit branch: roadmap/0.3-foundation.
Compiler baseline: 0.2.3 experimental.
This is a source and documentation inventory, not formal verification.

Legend: IMPLEMENTED means source and tests indicate a working baseline; LIMITED means useful implementation with explicit restrictions; EXPERIMENTAL means incomplete or insufficiently validated; PLANNED means no complete implementation identified.

## Compiler and language core

| Area | Status | Evidence / limitation |
|---|---|---|
| C11 Stage-0 compiler | IMPLEMENTED | src/*.c and Makefile; compiler is not self-hosted |
| Brace-syntax lexer/parser | IMPLEMENTED | src/lexer.c and src/parser.c; lexer discards newlines/tabs as whitespace |
| Indentation grammar | PLANNED | docs/INDENTATION_SYNTAX.md; no NEWLINE/INDENT/DEDENT implementation |
| Primitive integers, floats, bool | IMPLEMENTED | src/worst.h, src/sema.c, docs/SPEC.md |
| Structs, enums, arrays, slices, references | IMPLEMENTED / LIMITED | AST, sema, and codegens; ownership and alias tracking remain limited |
| Generic syntax | EXPERIMENTAL | Syntax parses; generic checking and monomorphization incomplete |
| Traits, closures, operator overloading | PLANNED | No complete supported implementation identified |
| Ownership and move checking | LIMITED | src/sema.c and docs/MEMORY_MODEL.md; arbitrary aggregate/raw-pointer aliases incomplete |
| Borrow checking | LIMITED | Lexical/root-based tracking; not full NLL or field-sensitive |
| Lifetime escape checking | LIMITED | Known assignment/field/return escapes checked; unsupported aliases remain |
| Unsafe boundary | LIMITED | Raw pointer operations require unsafe; unsafe is not a sandbox |
| defer cleanup | IMPLEMENTED | Parser, sema, codegen, and tests; not equivalent to complete RAII |
| Runtime integer safety | LIMITED | Static division-by-zero rejected; runtime zero and signed min/-1 behavior not fully specified |

## Backends and targets

| Area | Status | Evidence / limitation |
|---|---|---|
| Native x86-64 System V | IMPLEMENTED / LIMITED | src/codegen_x86_64.c; aggregate ABI coverage needs expansion |
| Generated C11 | IMPLEMENTED | src/codegen_c.c; host C compiler required |
| Native ARM64 | EXPERIMENTAL | src/codegen_arm64.c; CI ARM64 job validates C backend, not native ARM64 output |
| WebAssembly | EXPERIMENTAL | src/codegen_wasm.c; complete target/runtime validation not established here |
| Windows/macOS/Android | EXPERIMENTAL | Cross-platform CI and runtime guarantees incomplete |
| C FFI | LIMITED | extern C parsing/support exists; ABI coverage needs systematic tests |
| Optimizing IR | EXPERIMENTAL | src/ir_ssa.c; optimization contract not frozen |
| Self-hosting | PLANNED | docs/BOOTSTRAP.md marks Stage 1/2 planned |

## Runtime and standard library

The std directory contains modules for base64, bits, CLI, CSV, filesystem, hashing, HTTP, JSON, linear algebra, logging, maps, math, memory, networking, neural-network helpers, option, random, sorting, strings, synchronization, tensors, threads, time, and vectors.

Inventory is not a completeness claim. Each module needs API-level tests, error semantics, portability review, and documentation. Crypto, TLS, database drivers, async I/O, and a stable cross-platform ABI are not established by module filenames alone.

## Tooling

| Tool | Status | Evidence / limitation |
|---|---|---|
| CLI build/run/check/test/fmt/lint/doc/bench/doctor/target | IMPLEMENTED / LIMITED | src/main.c; exact support varies by subcommand |
| Formatter | LIMITED | src/fmt.c is line-oriented and brace-based, not token-aware |
| LSP | LIMITED | tools/worst_lsp.py supports diagnostics, completion, symbols, hover, definition, references, rename; no semantic tokens, signature help, code actions, or full scope resolution |
| Package manager/registry | PLANNED | No complete dependency resolver/lockfile/registry identified |
| Debugger integration | PLANNED | No complete debugger tool identified |
| Profiler | LIMITED | Benchmark/profiling support exists; stable source-level profiler contract not established |
| VS Code extension | PLANNED | No complete maintained extension identified |

## Validation

- tests/run_tests.py exercises positive runs and compares x86-64/C stdout and exit status on x86-64 hosts.
- Negative tests check rejection, source locations, and selected actionable hints.
- CI uses GCC, Clang, sanitizers, and short mutation-fuzz smoke jobs.
- Nightly fuzz soak is 15 minutes, not 24 hours.
- Tests do not prove absence of miscompilation, memory unsafety, or concurrency defects.

## Highest-priority gaps before 1.0

1. Complete and validate indentation grammar migration with converter and full source migration.
2. Define cross-function lifetime rules and strengthen field-sensitive borrow/move dataflow.
3. Expand x86-64 ABI tests for mixed integer, float, aggregate, slice, and return values.
4. Define runtime traps for division by zero, signed min/-1, and invalid shifts.
5. Turn std modules into documented, individually tested APIs with consistent errors.
6. Validate ARM64/WASM and claimed operating systems with native target CI.
7. Complete package manager, formatter, LSP semantic features, debugger/profiler tooling.
8. Complete a 24-hour fuzz campaign and triage every sanitizer crash before a 1.0 claim.
