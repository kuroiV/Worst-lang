<!-- WORST project banner -->
<p align="center">
  <img src="assets/worst-banner.svg" alt="WORST — A systems programming language" width="100%">
</p>

<p align="center">
  <a href="https://github.com/kuroiV/Worst-lang/actions/workflows/ci.yml"><img alt="CI" src="https://github.com/kuroiV/Worst-lang/actions/workflows/ci.yml/badge.svg"></a>
  <img alt="Version" src="https://img.shields.io/badge/version-0.2.3--experimental-8ac926">
  <img alt="Language" src="https://img.shields.io/badge/language-C11-00599C?logo=c">
  <img alt="License" src="https://img.shields.io/badge/status-experimental-orange">
</p>

<h1 align="center">WORST</h1>

<p align="center">
  <strong>A compiled systems programming language focused on control, safety, and predictable execution.</strong>
  <br>
  Native x86-64 · C11 backend · Explicit unsafe boundaries · Ownership and borrowing checks
</p>

<p align="center">
  <a href="#-about">About</a> ·
  <a href="#-features">Features</a> ·
  <a href="#-getting-started">Getting started</a> ·
  <a href="#-command-line">CLI</a> ·
  <a href="#-documentation">Documentation</a>
</p>

---

## 🧭 About

WORST is a statically typed, compiled systems programming language implemented in **C11**. It aims to combine low-level control with practical safety mechanisms: hybrid ownership/borrowing checks, bounds-checked slices, explicit `unsafe` boundaries, and deterministic cleanup through `defer`.

The compiler currently provides two native compilation paths:

- **x86-64 backend** — emits native assembly for the System V ABI.
- **C11 backend** — emits C that can be compiled by a system C compiler.

WORST is under active development. Some features and syntax modes are experimental; consult the documentation and limitations before relying on them in production.

## ✨ Features

| Area | Current capabilities |
| --- | --- |
| Language | Static typing, functions, control flow, modules |
| Memory safety | Ownership/borrowing checks, bounds-checked slices |
| Resource cleanup | Deterministic `defer` cleanup |
| Unsafe code | Explicit `unsafe` boundaries and lint auditing |
| Native compilation | x86-64 System V assembly and C11 output |
| Additional targets | WASM and ARM64 code-generation tooling |
| Developer tools | Formatter, linter, API documentation, IR output |
| Editor support | Experimental Language Server Protocol (LSP) |
| Validation | Conformance, safety, fuzz, and benchmark tooling |

> **Status note:** Feature availability can vary by target and compiler path. The target command and language specification are the source of truth for current support.

## 🚀 Getting started

### Requirements

- A C11-compatible compiler (GCC is the Makefile default; Clang can also be used).
- GNU Make.
- Python 3 for the test, benchmark, and developer scripts.
- A supported native toolchain for the backend you intend to use.

### Build from source

```sh
git clone https://github.com/kuroiV/Worst-lang.git
cd Worst-lang

make
./worst doctor
```

Run the test suite:

```sh
make test
```

Run the compiler's own test command:

```sh
./worst test
```

### Your first program

Create `hello.wr`:

```worst
fn main() -> i64 {
    println("Hello from WORST!");
    return 0;
}
```

Check and run it:

```sh
./worst check hello.wr
./worst run hello.wr
```

Build a standalone executable:

```sh
./worst build hello.wr -o hello
./hello
```

If a particular example differs from the current grammar, the language specification takes precedence.

## 🛠️ Command-line interface

| Command | Purpose |
| --- | --- |
| `worst new <name>` | Scaffold a project with `worst.toml` and `src/main.wr` |
| `worst build <file.wr> [-o out]` | Compile a source file to a native executable |
| `worst run <file.wr>` | Compile and execute a source file |
| `worst check <file.wr>` | Run frontend, type, and borrow/lifetime checks |
| `worst fmt <file.wr> [--write]` | Format source; optionally write changes |
| `worst lint <file.wr>` | Run static lint and unsafe/module audits |
| `worst doc <file.wr>` | Generate Markdown API documentation |
| `worst test` | Run the compiler test suite |
| `worst bench` | Run comparative compiler benchmarks |
| `worst target` | Show target support information |
| `worst doctor` | Inspect the local toolchain |

### Select a backend

```sh
./worst run hello.wr --backend=x86_64
./worst run hello.wr --backend=c
./worst build hello.wr -o hello --backend=c --release
```

The C backend uses the system C compiler to build generated output. Set `WORST_CC` to select a compiler executable:

```sh
WORST_CC=clang ./worst run hello.wr --backend=c
```

Generated C/native programs can be built with AddressSanitizer and UndefinedBehaviorSanitizer where supported:

```sh
WORST_CC=clang WORST_SANITIZE=1 ./worst run hello.wr --backend=c
```

## 🧱 Indentation blocks (experimental)

WORST also accepts indentation-delimited blocks as a compatibility syntax. The compiler normalizes this syntax into the established brace-based grammar before lexing and parsing. Existing brace-based projects remain valid.

```worst
fn add(a: i64, b: i64) -> i64:
    return a + b

fn main() -> i64:
    let answer = add(20, 22)

    if answer == 42:
        return 0
    else:
        return 1
```

Supported block headers currently include:

- `fn name(...):` and `pub fn name(...):`
- `if condition:`, `else if condition:`, and `else:`
- `while condition:`
- `for name in range:`
- `unsafe:`

Rules and limitations:

- Use spaces for indentation; tabs are rejected.
- Sibling statements must align, and nested blocks must be indented further.
- Empty indentation blocks are rejected.
- Blank lines, `//` comments, and nested `/* ... */` comments are supported.
- Complex multiline expressions and mixed indentation/brace layouts should use brace syntax.

The syntax is accepted by the compiler frontend and supported tooling, including `fmt`, `lint`, `doc`, and `ir`. The formatter emits canonical brace-based code rather than preserving indentation style. This is a source-normalization feature, not a separate parser mode.

## 🧪 Development and quality checks

Useful Make targets:

```sh
make test
make check
make fuzz FUZZ_SECONDS=60
make bench
make clean
```

- `make test` runs the compiler test runner.
- `make check` syntax-checks the Python developer tooling.
- `make fuzz FUZZ_SECONDS=60` runs the mutation/stress fuzzer for the requested duration.
- `make bench` runs the benchmark suite.
- `make clean` removes local build outputs.

A longer ASan/UBSan fuzz campaign is available through GitHub Actions under **WORST 24-hour fuzz campaign**. The workflow runs sequential segments and preserves crash-corpus artifacts when available.

## 🧩 Editor support

WORST includes an experimental Language Server Protocol implementation. Current documented editor capabilities include cross-open-document definition lookup, references, and rename.

See the developer changelog for the exact implementation status and known limitations before configuring an editor integration.

## 📚 Documentation

| Document | Description |
| --- | --- |
| [Language Specification](docs/SPEC.md) | Language syntax and semantics |
| [Memory Model & Adversarial Audit](docs/MEMORY_MODEL.md) | Memory model, safety rules, and audit notes |
| [Bootstrap & Self-Hosting](docs/BOOTSTRAP.md) | Bootstrap and self-hosting work |
| [Benchmark Report](docs/BENCHMARK_REPORT.md) | Benchmark methodology and results |
| [Developer Changelog](CHANGELOG_0.2.0_DEV.md) | Development changes and stated limitations |

## 📁 Repository layout

```text
.
├── assets/       Project artwork
├── benchmarks/   Benchmark runner and workloads
├── docs/         Language and engineering documentation
├── runtime/      Runtime support
├── src/          Compiler implementation (C11)
├── std/          Standard library
├── tests/        Conformance, safety, and fuzz tests
├── tools/        Developer tools, including the LSP
└── Makefile      Build and development targets
```

## 🤝 Contributing

Contributions are welcome. For changes to the language or compiler:

1. Read the language specification and relevant implementation code.
2. Add or update regression tests for behavior changes.
3. Run `make` and `make test` before submitting.
4. Update documentation when syntax, CLI behavior, or feature support changes.
5. Clearly document target-specific behavior and experimental limitations.

Please include a concise description of the change and the test commands/results in your pull request.

## 📜 License

Check the repository's license file for the terms that apply to this project.

---

<p align="center">
  <strong>WORST</strong> · Built for systems-level experimentation.
  <br>
  <sub>Follow development and report issues on <a href="https://github.com/kuroiV/Worst-lang">GitHub</a>.</sub>
</p>
