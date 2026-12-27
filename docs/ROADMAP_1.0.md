# WORST Roadmap to 1.0

**Baseline:** v0.2.3 (experimental)  
**Long-term direction:** Python-like approachability, C-like performance, and suitability for AI systems are goals, not current capability claims.

## Working rules

- Read the implementation, documentation, and tests before changing behavior.
- Record a baseline with `make test` before implementation work.
- Work one version at a time and report at each version boundary.
- Every behavior change must have regression coverage on x86-64 and C backends where applicable.
- Never weaken tests or claim a feature without reproducible evidence.
- For each feature, document its design, interactions, and limitations before implementation.
- Keep the type system statically typed; do not introduce Python-style dynamic typing.
- Prefer one coherent mechanism over duplicate features with the same purpose.
- Use a separate branch for the syntax migration and versioned feature work.

## First milestone: indentation syntax (before 0.3)

Detailed candidate grammar and migration acceptance tests: [INDENTATION_SYNTAX.md](INDENTATION_SYNTAX.md). Current source inventory and honest feature status: [CAPABILITY_AUDIT.md](CAPABILITY_AUDIT.md).

Target syntax:

```worst
fn jumlah(a: i64, b: i64) -> i64:
    return a + b

fn main() -> i64:
    let hasil = jumlah(3, 4)
    println_i64(hasil)
    return 0
```

Specification requirements:

1. A block begins with `:`.
2. Indentation is exactly four spaces per block level.
3. Tabs are rejected.
4. Semicolons are not used.
5. Define continuation-line rules inside parentheses.
6. Lexer emits `NEWLINE`, `INDENT`, and `DEDENT`; parser consumes them.
7. Keep semantic analysis and code generation unchanged.
8. Provide an automatic converter from the old syntax.
9. Migrate `std/`, `tests/`, `bootstrap/`, docs, and README.
10. Update formatter and LSP.

**Acceptance gate:** all existing tests pass on x86-64 and C with identical observable output. Syntax design must be documented before implementation; obtain owner approval for the specification before changing the language grammar.

## Version roadmap

| Version | Scope | Acceptance gate |
|---|---|---|
| 0.3 | Cross-function lifetime checking; division-by-zero diagnostics | Dangling-lifetime probes are rejected |
| 0.4 | Generics, `Option`/`Result`, `?` operator | Generic `Vec` and `Map` examples work |
| 0.5 | Traits, closures, iterators, automatic drop | Standard library uses traits |
| 0.6 | Modules, visibility, C FFI | Example links and calls a C library |
| 0.7 | Thread safety and a solid standard library: strings, collections, files, HTTP, JSON | Compiler rejects data races in supported safe code |
| 0.8 | Package manager, LSP, VS Code extension, debug information | A project with dependencies builds |
| 0.9 | Linux, Windows, macOS; installer; optimization; benchmarks | CI passes on all three operating systems |
| 1.0 | Frozen specification, compatibility policy, license, documentation | 24-hour fuzz run clean; no open safety bugs |

After 1.0: async, mature WASM and ARM64 support, tensors/autograd, GPU, GUI, package registry, web playground, and self-hosting.

## Design inspirations

| Language | Concepts to consider | Target |
|---|---|---|
| Rust | Ownership, `Result`, pattern matching | 0.3–0.4 |
| C | Small runtime, speed, hardware access, FFI | 0.6 |
| C++ | Generics, RAII | 0.4–0.5 |
| Python | Clean syntax, type inference, REPL | 0.5 and 0.8 |
| Kotlin / Swift | `Option`, `?.`, `??` | 0.4 |
| Zig | Compile-time execution, C interop, cross-compilation | 0.6 and 0.9 |
| Go | Lightweight concurrency, channels, integrated tooling | 0.7–0.8 |
| Elixir / Erlang | Task isolation, message passing, supervisors | After 1.0 |
| Mojo / Julia | SIMD, tensors, autograd, GPU | After 1.0 |

These are design references, not promises to copy every feature.

## Capability audit checklist

The following areas must be audited against source code and tests. Mark each item **IMPLEMENTED**, **PARTIAL**, or **NOT IMPLEMENTED**, with evidence, before assigning unfinished work to a release.

- **Syntax and types:** integer widths, floats, booleans, chars, Unicode strings; structs, enums, tuples, arrays, slices, aliases, newtypes; casts, inference, constants, globals, compile-time evaluation; expression control flow, matching, loops, ranges; generics, traits, methods, operator overloading; closures, function pointers, iterators; macros/metaprogramming, attributes, conditional compilation; modules/imports/visibility.
- **Memory and safety:** ownership, move/copy/borrow, cross-function lifetimes; drop/defer; heap, smart pointers, arenas, allocators; bounds, overflow, division by zero; documented unsafe rules and undefined behavior.
- **Errors and concurrency:** Option/Result/`?`, panic and stack traces; threads, mutexes, atomics, channels; data-race prevention, memory model, async/await.
- **Compiler:** source diagnostics and parser recovery; IR and optimizations; x86-64, C, ARM64, WASM, RISC-V, LLVM backends; incremental/parallel compilation, cross-compilation, debug info, self-hosting.
- **Runtime/platforms:** small runtime and no-std/embedded mode; Linux, Windows, macOS, Android, iOS; stable ABI and static/shared libraries.
- **Standard library:** strings/formatting/collections/algorithms; files/paths/process/environment/CLI; time/random/math; TCP/UDP/HTTP/TLS/WebSocket; JSON/CSV/TOML/regex/compression/logging; vetted crypto wrappers; database access.
- **Interop/AI/graphics:** C FFI and binding generation, Python bridge; tensors/autograd/SIMD/GPU/model import/tokenizers; GUI/graphics/games/audio.
- **Tools:** build system, package manager, lockfile/registry; formatter/linter/LSP/VS Code/highlighting; debugger/profiler/REPL/playground; test/benchmark/coverage/docs; installer/version manager.
- **Quality/releases:** unit/integration/differential tests, fuzzing/sanitizers; three-OS CI and performance regression detection; semantic versioning/changelog/compatibility; signed binaries and security policy.
- **Community:** specification/tutorials/std reference/examples; website/license/contribution guide/code of conduct; issue templates and feature proposal process.

## README and licensing

Keep README current at every release. It should show the banner, version and CI badges, experimental status, a compilable example, installation, verified features, limitations, concise roadmap, docs, and contribution instructions. Add a license badge only after a LICENSE file exists. Ask the repository owner before choosing or adding a license.

## 1.0 release gate

Do not call WORST 1.0-ready until all required backends pass, no known safety or miscompilation bugs remain, a 24-hour fuzz campaign completes without a crash, and a new user can follow the README to build and run a first program.
