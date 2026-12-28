# WORST 0.2.0-dev — Engineering Upgrade

## Implemented in this package

- LSP document indexing now spans all currently open documents for definition lookup.
- LSP references and rename now return edits across all open documents, not only the active file.
- Rename rejects invalid identifiers instead of constructing edits for malformed names.
- LSP server version advanced to 0.4.0.
- Added `make test`, `make check`, `make install`, and `make uninstall` targets.
- Added GitHub Actions build/test workflow with compiler warnings treated as errors.
- Preserved the existing x86-64 and C11 backend conformance suite, borrow/ownership tests, fuzz tests, security regressions, and bootstrap checks.

## Verified

- Native build with `-Wall -Wextra -Werror`.
- Python syntax validation for LSP, tests, and benchmark runner.
- Cross-document LSP test: diagnostics on two open documents, cross-file definition, references across files, and multi-file rename.
- Full existing suite: 86 passed, 0 failed.

## Explicit limitations (not claimed as implemented)

The compiler still does not provide production-ready generic monomorphization, traits/interfaces, closures, NLL/Drop/RAII, async/await runtime, debugger, GPU/autograd, or a self-hosted production compiler. The bootstrap programs remain bootstrap prototypes. ARM64/WASM backends remain experimental and require target-specific execution validation.
