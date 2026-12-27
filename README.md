# WORST (`v0.2.3`)

WORST is a statically typed, compiled systems programming language with hybrid ownership/borrowing safety, bounds-checked slices, explicit `unsafe` boundaries, deterministic `defer` cleanup, and dual backends (native x86-64 System V ABI assembly and optimizing C11).

## Quickstart
```sh
make
./worst doctor
./worst test
./worst bench
```

## Implemented CLI Commands
- `worst new <name>` — Scaffold a new WORST project (`worst.toml` + `src/main.wr`)
- `worst build <file.wr> [-o out] [--backend=x86_64|c] [--release]` — Compile to native ELF64 binary
- `worst run <file.wr> [--backend=x86_64|c] [--release]` — Compile and execute
- `worst check <file.wr>` — Run lexer, parser, typechecker, and borrow/lifetime checker
- `worst fmt <file.wr> [--write]` — Format WORST source code
- `worst lint <file.wr>` — Run static linter (module/unsafe audit)
- `worst doc <file.wr>` — Generate Markdown API documentation
- `worst test` — Run conformance, safety, bounds-check, and fuzzing suite
- `worst bench` — Run comparative benchmarks (`WORST x86_64` vs `WORST C11 -O3` vs `C gcc -O3`)
- `worst target` — Display target support matrix
- `worst doctor` — Inspect host toolchain

## Indentation blocks (experimental)

Indentation-delimited blocks are accepted alongside the existing brace syntax. Use spaces (not tabs); statements inside a block must align consistently. Line and inline `//` comments are supported.

```worst
fn add(a: i64, b: i64) -> i64:
    return a + b

fn main() -> i64:
    let answer = add(20, 22)
    if answer == 42:
        return 0
    return 1
```

The indentation form is currently normalized into the existing parser grammar. It is not yet a separate lexer/parser mode; advanced multiline expressions and mixed indentation/brace layouts should use the established brace syntax. `worst fmt` accepts indentation input but currently emits the canonical brace-based format.

## Documentation
- [Language Specification](docs/SPEC.md)
- [Memory Model & Adversarial Audit](docs/MEMORY_MODEL.md)
- [Bootstrap & Self-Hosting](docs/BOOTSTRAP.md)
- [Benchmark Report](docs/BENCHMARK_REPORT.md)


## Developer tooling (0.2.0-dev)

- `make test` — run compiler, safety, fuzz, bootstrap, and LSP tests.
- `make check` — syntax-check Python tooling, including the mutation fuzzer.
- `make fuzz FUZZ_SECONDS=60` — run deterministic frontend/backend mutation fuzzing for the requested duration.
- `make install` — install `worst` and the standard library (override `PREFIX`).
- `make uninstall` — remove the installed binary and standard library.

A 24-hour ASan/UBSan fuzz campaign is available under GitHub Actions → **WORST 24-hour fuzz campaign** → **Run workflow**. It runs four sequential segments and preserves any crash corpus as an artifact.

The LSP supports cross-open-document definition, references, and rename. See `CHANGELOG_0.2.0_DEV.md` for verified changes and explicit limitations.


### Generated-program compiler

Generated C and native assembly are linked with gcc by default. Set WORST_CC to a single compiler executable such as clang to select the linker/compiler. Set WORST_SANITIZE=1 to add AddressSanitizer and UndefinedBehaviorSanitizer flags to generated programs.

```sh
WORST_CC=clang WORST_SANITIZE=1 ./worst run tests/pass/01_hello_arith.wr --backend=c
```
