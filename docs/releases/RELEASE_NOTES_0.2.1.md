# WORST 0.2.2 — Verified Toolchain Snapshot

This release consolidates the current compiler/toolchain state under the stable archive name `worst.zip`. It does not mark planned language features as implemented.

## Verified in this environment

- Clean native build with GCC C11, `-O2 -Wall -Wextra -Werror`.
- Full regression suite: **89 passed, 0 failed**.
- Positive conformance coverage for x86-64 and C11 backends.
- Ownership/borrow-checker negative tests.
- Numeric literal range/overflow tests.
- Compile-time detection of literal-zero division and remainder (integer and floating-point).
- Bounds-check panic tests on both backends.
- 300 mutated-input fuzz cases: no crashes.
- CLI smoke tests for doctor, target, fmt, lint, doc, IR, profile, package commands, build, and clean.
- Bootstrap prototype tests for lexer, parser, and codegen on x86-64 and C11.
- Multi-document LSP smoke test for diagnostics, cross-file definition, references, and rename.
- Python tool/test/benchmark modules pass `py_compile`.

## Benchmark snapshot

Measured in the packaging environment; timings are indicative, not portable performance guarantees.

| Workload | WORST x86-64 median | WORST C11 -O3 median | GCC C -O3 median |
|---|---:|---:|---:|
| FNV-1a 10M | 12.25 ms | 11.97 ms | 11.88 ms |
| Fibonacci 38 | 4.96 ms | 52.05 ms | 57.72 ms |
| Sieve 1M | 1.79 ms | 1.91 ms | 1.94 ms |
| Matrix multiply 200 | 1.40 ms | 1.91 ms | 2.27 ms |

The benchmark harness reports process RSS and compile time separately. RSS includes the measured process tree and should not be interpreted as the target program's isolated memory use.

## Explicitly not complete

- Generic function/type monomorphization.
- Traits/interfaces and trait resolution.
- Closures and capture analysis.
- Full non-lexical lifetimes and automatic Drop/RAII on every exit path.
- Async/await runtime.
- Interactive debugger.
- GPU/autograd execution.
- Production-grade self-hosting compiler.
- Native ARM64, WASM, Windows, macOS, and Android/Termux end-to-end validation.

These remain planned or experimental. Syntax parsing alone is not considered a completed feature.
