<!-- Banner: generated from the supplied WORST logo artwork. -->
<p align="center">
  <img src="assets/worst-banner.svg" alt="WORST — A systems programming language" width="100%">
</p>

<p align="center">
  <a href="https://github.com/kuroiV/Worst-lang/actions/workflows/ci.yml"><img alt="CI" src="https://github.com/kuroiV/Worst-lang/actions/workflows/ci.yml/badge.svg"></a>
  <img alt="Version" src="https://img.shields.io/badge/version-0.2.3--experimental-8ac926">
</p>

# WORST

WORST is an experimental, statically typed systems programming language with a C11 backend and a native x86-64 backend.

> **Status: Experimental.** The language, compiler, runtime, and toolchain are evolving; compatibility and safety guarantees are not yet frozen.

## Example

```worst
fn main() -> i64 {
    println("Hello from WORST")
    return 0
}
```

## Build and test

```sh
make
make test
./worst doctor
```

See the command-line help for the commands available in the current checkout.

## Implemented foundations

- Static types, local type inference, structs, enums, arrays, slices, and pattern matching.
- Native x86-64 System V and generated C11 backends.
- Hybrid ownership/borrowing checks, explicit `unsafe` boundaries, and deterministic `defer` cleanup.
- Bounds-checked slices and runtime safety checks.
- CLI tooling for build/run/check/fmt/lint/doc/test/bench/doctor/target.
- Experimental LSP functionality.

The list describes implemented foundations, not a claim that every language feature or platform is complete. Consult the specification and test suite for exact coverage.

## Known limitations

- Ownership and borrow analysis is not yet fully field-sensitive or equivalent to Rust's complete lifetime model.
- Native backend ABI coverage and non-x86 targets are incomplete/experimental.
- Generics, traits, closures, automatic drop, async, and self-hosting are not complete.
- The standard library and cross-platform toolchain are still under development.
- WORST is not yet a 1.0 release and should not be treated as a security-critical language.

## Roadmap

See [Roadmap to 1.0](docs/ROADMAP_1.0.md) for version goals, acceptance criteria, and the full capability checklist.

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

- [Language specification](docs/SPEC.md)
- [Indentation syntax proposal](docs/INDENTATION_SYNTAX.md)
- [Capability audit](docs/CAPABILITY_AUDIT.md)
- [Memory model and adversarial audit](docs/MEMORY_MODEL.md)
- [Bootstrap and self-hosting](docs/BOOTSTRAP.md)
- [Benchmark report](docs/BENCHMARK_REPORT.md)
- [Phase 2 engineering plan](docs/PHASE2_PLAN.md)

## Contributing

Changes should include regression tests for both x86-64 and C backends where applicable. Do not weaken existing tests or claim support without reproducible evidence. See the repository issues and current CI results before submitting changes.
