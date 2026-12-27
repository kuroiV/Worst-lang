<!-- WORST project banner -->
<p align="center">
  <img src="assets/worst-banner.svg" alt="WORST — A systems programming language" width="100%">
</p>

<p align="center">
  <a href="https://github.com/kuroiV/Worst-lang/actions/workflows/ci.yml"><img alt="CI" src="https://github.com/kuroiV/Worst-lang/actions/workflows/ci.yml/badge.svg"></a>
  <img alt="Version" src="https://img.shields.io/badge/version-0.2.3--experimental-8ac926">
</p>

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

WORST accepts indentation-delimited blocks in addition to its established `{}` syntax. This is an opt-in compatibility syntax: the compiler normalizes indentation blocks into the existing brace-based grammar before lexing and parsing. Existing brace-based projects remain valid and do not need to be rewritten.

### Example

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

The normalizer currently recognizes these block headers:

- `fn name(...):` and `pub fn name(...):`
- `if condition:`, `else if condition:`, and `else:`
- `while condition:`
- `for name in range:`
- `unsafe:`

Nested blocks are supported. Statements in indentation blocks may omit the trailing semicolon; the normalizer inserts the separator required by the existing parser. Existing explicit-brace blocks can still be used in ordinary brace-based code.

### Indentation rules

- Use spaces only. Tabs used for indentation are rejected with a source diagnostic.
- The first statement establishes the block's indentation width. Sibling statements must align with it.
- Nested blocks must use a deeper indentation level.
- A block must contain at least one indented statement; empty blocks are rejected.
- Blank lines, line or inline `//` comments, and nested `/* ... */` block comments are accepted. Block comments are masked as whitespace while preserving source line numbers.
- Keep complex multiline expressions and mixed indentation/brace layouts in the established brace syntax.

### Tooling

Indentation input is normalized before the compiler's normal frontend for `build`, `run`, and `check`; it is also accepted by `fmt`, `lint`, `doc`, and `ir`. Imported modules are normalized as well. The formatter deliberately emits canonical brace-based WORST rather than preserving indentation style:

```sh
./worst check src/main.wr
./worst run src/main.wr
./worst fmt src/main.wr
./worst fmt src/main.wr --write
```

This feature is experimental and is implemented as a source-normalization pass, not as a separate lexer/parser mode. The brace syntax remains the canonical and most thoroughly established form.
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
