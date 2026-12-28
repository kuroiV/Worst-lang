# WORST Product & Engineering Roadmap

Status: strategy proposal for the 0.x development line. This is a prioritization document, not a claim that listed features are implemented.

## Product direction

WORST should become a practical, fast, safe-by-default systems language with a small and dependable toolchain. It should combine the control and performance expected from Rust/Zig/C, the approachable tooling and ecosystem expectations of modern Go/TypeScript, and selected ideas from Blood: explicit effects/capabilities, built-in verification, property-based testing, refinement types, inferred borrow lifetimes, SIMD, and WebAssembly.

Do not copy Blood's syntax, source code, implementation, branding, or roadmap wholesale. Reuse only broadly useful language-design ideas, independently designed and implemented for WORST.

## Why these influences

The 2026 Stack Overflow Developer Survey reports Rust as highly admired (67.4%) and desired by 26.3% of respondents; Go is used by 16.5%, while Zig is admired by 58.3%. Gleam and Elixir also have strong admiration among their smaller user bases. GitHub's 2026 Octoverse reports Rust as the fastest-growing language by percentage among the top languages, while TypeScript and Python remain the largest growth communities. These are ecosystem signals, not proof that a language feature is good.

References:
- Stack Overflow Developer Survey 2026: https://survey.stackoverflow.co/2026/technology/data/da-language
- GitHub Octoverse 2026: https://blog.github.com/news-insights/octoverse/octoverse-commits-pushes-reach-new-highs-in-2026-as-developers-build-with-agents/
- Blood language design reference: https://blood-lang.org/

## Product principles

1. Correctness before clever optimization.
2. Safe defaults; unsafe operations must be explicit and auditable.
3. Fast compile-check and incremental feedback.
4. Batteries included: useful standard library, package manager, formatter, linter, docs, tests, and LSP.
5. Native performance with a portable C ABI and dependable cross-platform builds.
6. Small, coherent language surface. Avoid adding features that cannot be specified and tested.
7. Every feature has positive tests, negative tests, diagnostics, backend parity tests, and documentation before being called stable.

## Priority order

### P0 — Make the compiler trustworthy (required before feature expansion)

- Finish CFG/SSA verifier hardening, including malformed IR, PHI edge-use validation, terminator rules, and allocator invariants.
- Complete typed virtual registers: integer, pointer, boolean, and floating-point classes; define conversions and ABI lowering.
- Complete floating-point SSA and XMM register allocation, spills, call-clobber handling, and System V ABI tests.
- Verify register allocation against an independent checker; stress high register pressure and parallel PHI copies.
- Fix known AST backend and fallback defects before routing more programs through SSA.
- Differentially test x86-64 and C backends; run GCC, Clang, ASan, UBSan, ARM64 CI, and deterministic fuzzing.
- Define integer overflow, shift, division, NaN, pointer, and evaluation-order semantics precisely.
- Maintain a known-issues list; never label a backend or feature stable based only on successful compilation.

Exit gate: no known open miscompile or memory-safety blocker in supported subsets; all mandatory CI jobs green on the exact PR head; regression tests reproduce every fixed bug.

### P1 — Modern memory safety and type system

- Replace the current mostly lexical borrow checker with CFG-based dataflow and non-lexical lifetimes (NLL).
- Add field-sensitive borrowing so disjoint struct fields can be borrowed independently.
- Track moves and initialization per field and across branches/loops.
- Define a sound, intentionally narrow raw-pointer/FFI boundary; document provenance, aliasing, alignment, and lifetime requirements.
- Add deterministic destruction / Drop with well-defined order and cleanup on all exits, including error propagation.
- Improve generics and monomorphization only after type checking and diagnostics are robust.
- Add traits/interfaces with coherence and clear compile-time dispatch rules.

Blood-inspired: inferred borrow lifetimes without user-written lifetime annotations where the compiler can prove them. Do not promise inference for ambiguous cases; produce useful diagnostics or require an explicit ownership conversion.

### P2 — Productivity and developer experience

- Fast worst check, worst test, and worst build commands with dependency-aware incremental compilation.
- Stable formatter, structured diagnostics, linter with safe autofixes, generated API docs, and project templates.
- LSP with completion, go-to-definition, references, rename, diagnostics, formatting, and semantic tokens.
- Reproducible package lockfiles, integrity hashes, offline cache, version constraints, and dependency audit.
- Standard library foundations: strings/Unicode, collections, filesystem, paths, process, clocks, sockets, synchronization, testing, logging, and serialization.
- Make CLI output human-friendly but deterministic and machine-readable with JSON mode.

Modern ecosystem influence: match the frictionless workflow of Go and TypeScript ecosystems without adopting their runtime or type-system tradeoffs wholesale.

### P3 — Verification and test-first language features

- Built-in property-based testing with reproducible seeds and automatic shrinking of failing inputs.
- Model-checking API for bounded state machines and concurrency protocols; report shortest counterexample traces.
- Refinement types for validated ranges and invariants, with compile-time rejection of constants and explicit runtime validation for dynamic values.
- Capability/effect declarations for filesystem, network, clock, process, and other privileged services; tests can inject deterministic implementations.
- Keep verification opt-in and bounded initially; it must never silently make normal builds nondeterministic or unbounded.

Blood-inspired: adopt the capability/effect and verification ideas as separate, incremental features. Start with a small effect vocabulary and a bounded model checker rather than a huge theorem-proving system.

### P4 — Runtime, concurrency, and portability

- Structured concurrency with scoped task lifetimes, cancellation propagation, joins, and panic/error propagation.
- Clear Send/Sync-like rules before sharing mutable state across threads.
- Async I/O only after cancellation, resource ownership, and scheduler semantics are specified.
- Validate real binary WebAssembly output (not only WAT emission), WASI behavior, imports/exports, memory limits, and execution tests.
- ARM64 native backend must pass ABI, differential, and sanitizer-equivalent validation before stable status.
- SIMD abstractions with scalar fallbacks and runtime CPU feature dispatch; prove bounds safety before vectorizing.
- Stable C ABI/FFI and cross-compilation support.

### P5 — Ecosystem expansion (after core stability)

- Versioned package registry, signed/checksummed artifacts, dependency provenance, and offline operation.
- Useful libraries for HTTP, JSON, SQLite, compression, crypto via audited dependencies, CLI, and testing.
- Native UI is optional and should not delay compiler safety, package management, or core libraries.
- GPU/CUDA/Vulkan and large AI/ML runtime are optional research tracks, not prerequisites for a useful systems language.
- Self-hosting is a long-term milestone after the language, ABI, and standard library are stable.

## Explicitly defer

Do not prioritize native UI framework, GPU compiler, custom cryptography/TLS, broad macro system, or self-hosting ahead of P0–P2. Do not build a giant standard library before package/versioning and API stability exist. Do not advertise Blood's benchmark numbers as WORST goals; create reproducible WORST benchmarks against relevant alternatives and publish complete test conditions.

## Definition of done for each milestone

- Specification updated with IMPLEMENTED / LIMITED / EXPERIMENTAL / PLANNED status.
- Positive and negative regression tests.
- Source-located actionable diagnostics.
- Backend differential tests where applicable.
- GCC and Clang CI; sanitizer coverage for unsafe/runtime/compiler paths.
- Fuzz seeds and minimized regression corpus updated.
- Benchmarks include baseline, workload, hardware, compiler flags, and correctness checks.
- README and examples reflect only verified behavior.

## The 95% production-readiness target

The 95% target is an engineering acceptance target, not a marketing score. It is reached only when P0 is complete, P1's supported safety model is documented and regression-tested, P2's core developer workflow is dependable, and P3/P4's selected stable features have cross-platform CI evidence. Features explicitly deferred above are not required for the 95% target.

A 95% claim must be supported by:
- all required CI jobs passing on the exact release commit;
- no known critical/high compiler, runtime, memory-safety, or miscompilation issue in the supported feature set;
- reproducible builds and package resolution;
- sustained fuzzing with no unexplained crash (the project currently requires a full 24-hour campaign before 1.0);
- documented target support and a clean first-program installation path;
- release notes that distinguish stable, limited, and experimental features.

The remaining 5% is reserved for ongoing ecosystem breadth, additional targets, performance refinement, and long-tail edge cases. It is not permission to ship known critical defects.
