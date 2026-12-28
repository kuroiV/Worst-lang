# Repository structure

This document is the canonical map of the WORST repository. Keep implementation, user-facing language modules, tests, and historical project records in their dedicated areas.

```text
.
├── .github/workflows/   CI, sanitizer, and fuzz workflows
├── assets/              Project artwork
├── benchmarks/          Benchmark harness and inputs
├── bootstrap/           Bootstrap compiler sources written in WORST
├── docs/
│   ├── releases/         Version changelogs and release notes
│   ├── reports/          Historical audits and development reports
│   ├── SPEC.md           Language and compiler specification
│   ├── MEMORY_MODEL.md   Ownership, borrowing, and safety boundaries
│   ├── BOOTSTRAP.md      Self-hosting and bootstrap plan
│   ├── PHASE2_PLAN.md    Hardening and validation plan
│   └── ROADMAP_STAGE1.md Stage roadmap
├── runtime/              C runtime implementation and public header
├── src/                  C11 compiler frontend, IR, and code generators
├── std/                  Standard-library modules written in WORST
├── tests/
│   ├── pass/              Executable conformance programs
│   ├── fail/              Programs expected to be rejected
│   └── run_tests.py       Test and differential-test harness
├── tools/                 LSP and developer utilities
├── Makefile               Build, test, fuzz, benchmark, and install targets
└── README.md              Project overview and quick start
```

## Placement rules

- Keep the repository root limited to entry-point documentation, build metadata, and community/security policy.
- Put language design and engineering guides directly in `docs/`.
- Put version history in `docs/releases/`; put dated audits and historical status snapshots in `docs/reports/`.
- Keep executable fixtures under `tests/pass/` or `tests/fail/`; keep test harnesses at `tests/`.
- Keep runtime code separate from compiler implementation. Do not move C translation units without updating the Makefile and every platform workflow.
- Treat `std/` and `bootstrap/` as language source inputs, not compiler C sources.

## Build entry points

Run these from the repository root:

- `make` — build the compiler.
- `make test` — run the conformance and backend regression suite.
- `make check` — syntax-check developer Python tools.
- `make fuzz FUZZ_SECONDS=60` — run mutation/stress fuzzing.
- `make bench` — run the benchmark harness.

The C compiler source list is intentionally explicit in the root Makefile. When adding or moving a compiler translation unit, update that list and the CI build commands in the same change.
