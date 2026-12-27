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

## Documentation
- [Language Specification](docs/SPEC.md)
- [Memory Model & Adversarial Audit](docs/MEMORY_MODEL.md)
- [Bootstrap & Self-Hosting](docs/BOOTSTRAP.md)
- [Benchmark Report](docs/BENCHMARK_REPORT.md)


## Developer tooling (0.2.0-dev)

- `make test` — run compiler, safety, fuzz, bootstrap, and LSP tests.
- `make check` — syntax-check Python tooling.
- `make install` — install `worst` and the standard library (override `PREFIX`).
- `make uninstall` — remove the installed binary and standard library.

The LSP supports cross-open-document definition, references, and rename. See `CHANGELOG_0.2.0_DEV.md` for verified changes and explicit limitations.
