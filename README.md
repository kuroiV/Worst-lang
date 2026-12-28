<!-- WORST: systems language / compiler project -->
<p align="center">
  <img src="assets/worst-banner.svg" alt="WORST programming language" width="100%">
</p>

<p align="center">
  <a href="https://github.com/kuroiV/Worst-lang/actions/workflows/ci.yml"><img src="https://github.com/kuroiV/Worst-lang/actions/workflows/ci.yml/badge.svg" alt="CI"></a>
  <img src="https://img.shields.io/badge/version-0.2.3--experimental-8ac926" alt="Version 0.2.3 experimental">
  <img src="https://img.shields.io/badge/implementation-C11-00599C?logo=c" alt="Implemented in C11">
</p>

<h1 align="center">WORST</h1>
<p align="center">
  <strong>Write close to the machine. Make the dangerous parts visible.</strong>
  <br>
  An independently implemented systems-language compiler: explicit-width values, move-aware semantics, an inspectable runtime, and multiple native code-generation paths.
</p>

---

## The design contract

WORST is an independently implemented, statically typed compiled language for systems-level programming. The central idea is not to hide machine-level decisions behind friendly syntax: integer widths are explicit, raw-pointer access crosses an `unsafe` boundary, non-Copy values have move semantics, and scope cleanup is written with `defer`.

This repository owns the implementation end to end: C11 lexer and parser, semantic analysis, ownership/borrow checks, intermediate representation, code generators, runtime, standard-library modules, CLI, editor tooling, and regression tests. WORST is not a thin syntax layer over another compiler.

**Current release line:** `0.2.3` — an evolving Stage 0 / Stage 1 compiler. Its checker is conservative rather than a proof of memory safety; some targets and language features remain experimental. The project deliberately documents those boundaries instead of advertising unfinished features as complete.

### The choices the language makes

| Concern | WORST's current approach |
| --- | --- |
| Integer representation | Fixed-width signed and unsigned types; `usize` follows pointer width |
| Memory access | References and slices for structured access; raw pointer dereference/indexing requires `unsafe` |
| Resource lifetime | Explicit moves for supported owned values; `defer` for LIFO scope cleanup |
| Native output | x86-64 System V assembly or C11 lowering through GCC/Clang |
| Safety claims | Conservative compile-time checks with documented gaps; unsafe code remains the programmer's responsibility |

## What makes WORST, WORST

### Explicit machine-level types

The language has fixed-width integers (`i8` through `i64`, `u8` through `u64`), `usize`, `f32`, `f64`, pointers, arrays, slices, structs, and tagged enums. Signed and unsigned comparisons and operations are treated distinctly by the compiler.

### Ownership without pretending the checker is finished

Ordinary Copy structs and move-oriented `own struct` values are distinguished. The checker tracks supported moves, shared borrows, exclusive mutable borrows, and known reference escapes. Its analysis is currently lexical and conservative—not full NLL, field-sensitive alias analysis, or a proof against unsafe code.

### Unsafe is a boundary, not a magic shield

Raw-pointer dereference and raw-pointer indexing require `unsafe`. That marks code which needs a manual audit for validity, alignment, bounds, lifetime, initialization, and aliasing. Ordinary type checking still applies.

### Cleanup has defined scope behavior

`defer` schedules cleanup in last-in-first-out order when its scope exits, including a return from that scope.

### More than one route to native code

The compiler has an x86-64 System V assembly backend and a C11 lowering backend. The C backend can use GCC or Clang as the downstream compiler. ARM64 and WASM code-generation work is present but remains experimental and target-dependent.

The verified SSA pipeline now feeds both production backends for a conservative scalar subset (i64/bool values, direct calls to declared functions, branches, and loops). The x86-64 path uses the DSATUR allocation result with callee-saved registers and spill slots. Functions outside this supported subset safely fall back to the existing AST-based emitters; ARM64 and WASM remain experimental. Floating-point (`f32`/`f64`) functions also remain on the AST fallback until typed SSA values and floating-point register allocation are implemented; strict SSA-mode tests enforce this boundary.

---

## A real program

This example follows the syntax used by the repository's conformance tests:

```worst
module main;

fn fib(n: i64) -> i64 {
    if n <= 1 {
        return n;
    }
    return fib(n - 1) + fib(n - 2);
}

fn main() -> i64 {
    let mut sum: i64 = 0;
    for i in 1..11 {
        sum += i;
    }

    let f: i64 = fib(10);
    let x: f64 = 2.5 * 4.0;

    if sum == 55 && f == 55 && x > 9.9 {
        println_i64(sum + f);
        return 0;
    }
    return 1;
}
```

Save it as `main.wr`, then:

```sh
worst check main.wr
worst run main.wr
worst build main.wr -o main
./main
```

## Build the compiler

### Requirements

- GCC or Clang with C11 support
- GNU Make
- Python 3 for the repository's test and developer scripts
- Backend-specific native tools for assembling and linking generated programs

### From source

```sh
git clone https://github.com/kuroiV/Worst-lang.git
cd Worst-lang
make
```

Check the local environment and run the suite:

```sh
./worst doctor
make test
```

The Makefile uses GCC by default. Select another C compiler for the compiler build with:

```sh
make clean
make CC=clang
```

## Product roadmap\n\nThe prioritized engineering direction is documented in [docs/ROADMAP_PRODUCT.md](docs/ROADMAP_PRODUCT.md). It prioritizes compiler correctness, memory safety, developer tooling, verification, portability, and a dependable package ecosystem; optional GPU/UI/self-hosting work is deliberately deferred until the core is trustworthy.\n\n## Compiler workflow

At a high level, a source file moves through these stages:

```text
.wr source
   │
   ▼
source normalization
   │
   ▼
lexer ──► parser ──► semantic analysis
                         │
              type / ownership / borrow checks
                         │
                         ▼
                    IR and lowering
                         │
                ┌────────┴────────┐
                ▼                 ▼
          x86-64 assembly      C11 output
                │                 │
           native linker     GCC / Clang
                └────────┬────────┘
                         ▼
                  native executable
```

This is a conceptual view of the compilation paths, not a promise that every target shares identical runtime behavior.

## CLI reference

| Command | What it does |
| --- | --- |
| `worst new <name>` | Creates a project scaffold |
| `worst build <file.wr> [-o output]` | Builds a native executable |
| `worst run <file.wr>` | Compiles and runs a program |
| `worst check <file.wr>` | Runs frontend and semantic checks |
| `worst fmt <file.wr> [--write]` | Formats source; writes changes with `--write` |
| `worst lint <file.wr>` | Runs static lint and safety-oriented audits |
| `worst doc <file.wr>` | Generates Markdown API documentation |
| `worst test` | Runs the compiler test suite |
| `worst bench` | Runs the benchmark harness |
| `worst target` | Prints target support information |
| `worst doctor` | Checks the host toolchain |

Backend and build-mode examples:

```sh
worst run main.wr --backend=x86_64
worst run main.wr --backend=c
worst build main.wr -o main --backend=c --release
```

For C lowering, choose the downstream compiler and optionally enable sanitizers:

```sh
WORST_CC=clang worst run main.wr --backend=c
WORST_CC=clang WORST_SANITIZE=1 worst run main.wr --backend=c
```

`WORST_CC` is a single compiler executable name/path, not a shell command with extra arguments.

## Language snapshot

| Construct | Current status |
| --- | --- |
| Fixed-width integer and floating-point types | Implemented |
| Arrays, slices, pointers, structs, tagged enums | Implemented |
| Functions, methods, modules, imports, extern C | Implemented |
| `if`, `while`, range-based `for`, `match` | Implemented |
| `defer` with LIFO scope cleanup | Implemented |
| Move tracking and basic shared/mutable borrow checks | Limited |
| Reference/slice escape checks | Limited |
| Raw pointers behind `unsafe` | Limited; programmer-audited |
| Generic syntax and monomorphization | Experimental |
| Character literals | Exactly one byte; Unicode scalar semantics are planned |
| Empty, raw-newline, multi-byte, or incomplete-escape character literals | Rejected with source-located lexer diagnostics |
| Indentation-delimited blocks | Experimental |
| ARM64 and WASM targets | Experimental / target-dependent |
| Full NLL, traits, async runtime, production self-hosting | Not implemented |

The status labels matter. Read the [language specification](docs/SPEC.md) and [memory model](docs/MEMORY_MODEL.md) before depending on edge-case semantics.

## Indentation syntax: compatibility mode

Brace syntax remains the canonical form. An experimental normalization pass also accepts indentation-delimited blocks:

```worst
fn classify(value: i64) -> i64:
    if value < 0:
        return -1
    else if value == 0:
        return 0
    else:
        return 1
```

The current pass recognizes function, conditional, loop, and `unsafe` block headers. It supports nested blocks, `//` comments, standalone `/* ... */` comment lines, block comments trailing block headers, and leading inline block comments before statements. Leading comments are removed for indentation measurement, while comments between code tokens remain whitespace. It rejects tabs and empty blocks, then normalizes input into the existing brace grammar. `worst fmt` emits brace syntax. Keep complex multiline expressions and mixed indentation/brace layouts in brace form.

## Test, fuzz, inspect

The test suite is structured around observable compiler behavior rather than parser-only snapshots: valid programs are compiled and executed, invalid ownership/borrow/lifetime cases must be rejected with source locations, and available backends are compared for output and exit status. Sanitizer and mutation-fuzz jobs add crash and undefined-behavior detection. None of these checks proves the compiler defect-free; they make regressions reproducible.

Run the commands locally rather than relying on a README badge as evidence for a particular commit:

```sh
make test
make check
make fuzz FUZZ_SECONDS=60
make bench
```

- `make test` — runs `tests/run_tests.py`.
- `make check` — syntax-checks Python tooling.
- `make fuzz FUZZ_SECONDS=N` — runs the mutation/stress fuzzer for N seconds.
- `make bench` — runs the benchmark harness.

The repository also contains a GitHub Actions workflow for an extended ASan/UBSan fuzz campaign. See the Actions tab for the latest run and its artifacts.

## Editor tooling

The project includes an experimental LSP server in `tools/worst_lsp.py`. Its documented cross-open-document features include definition lookup, references, and rename. Treat it as evolving developer tooling rather than a stable editor protocol distribution.

## Repository map

```text
src/          C11 compiler: lexer, parser, semantic analysis, IR, backends
runtime/      Runtime intrinsics and platform-specific support
std/          WORST standard-library modules
tests/pass/   Executable conformance programs
tests/fail/   Programs that must be rejected by semantic/lexer checks
tools/        Experimental LSP and developer utilities
benchmarks/   Benchmark inputs, harness, and recorded measurements
docs/         Language guides, specifications, and engineering records
  releases/    Version changelogs and release notes
  reports/     Historical audits and development reports
assets/       Project banner and artwork
```

## Engineering notes

The most important design documents are deliberately candid about incomplete guarantees:

- [Language specification](docs/SPEC.md) — syntax, types, evaluation order, integer semantics, intrinsics, and target status.
- [Memory model and adversarial audit](docs/MEMORY_MODEL.md) — exactly what ownership and borrow analysis does and does not cover.
- [Bootstrap and self-hosting](docs/BOOTSTRAP.md) — Stage 0 implementation and the planned Stage 1/Stage 2 path.
- [Benchmark report](docs/BENCHMARK_REPORT.md) — methodology and recorded measurements.
- [Development changelog](docs/releases/CHANGELOG_0.2.0_DEV.md) — implementation notes and explicit non-goals.

- [Repository structure](docs/PROJECT_STRUCTURE.md) — directory ownership and file-placement rules.


## Contributing

WORST is moving quickly. A useful compiler contribution should include a small reproducer, a regression test (including a negative test when relevant), and documentation for any changed language behavior. Run at least `make` and `make test` before opening a pull request; include the actual commands and outcomes in the report.

For bugs involving memory or code generation, include the target architecture, backend, compiler toolchain, and whether the issue reproduces with sanitizers.

---

<p align="center">
  <strong>WORST — a systems language being built in the open.</strong>
  <br>
  <a href="https://github.com/kuroiV/Worst-lang">Source</a> ·
  <a href="https://github.com/kuroiV/Worst-lang/issues">Issues</a> ·
  <a href="https://github.com/kuroiV/Worst-lang/actions">CI runs</a>
</p>
