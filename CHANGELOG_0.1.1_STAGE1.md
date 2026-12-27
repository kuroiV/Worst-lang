# WORST 0.1.1-stage1

## Numeric lexer hardening

- Integer literals are parsed with explicit end-pointer and range checks.
- Decimal, hexadecimal, and binary integer literals outside the supported `u64` range now produce a source-located compiler diagnostic instead of silently wrapping.
- Full-width `u64` bit patterns remain accepted for hash, bit-mask, and RNG constants used by the standard library.
- Floating-point literals that overflow, underflow with `ERANGE`, parse incompletely, or become non-finite are rejected with a source-located diagnostic.
- Added four regression cases for decimal, binary, and u64 overflow plus floating-point overflow.

## Validation

- Build: `gcc -std=c11 -O2 -Wall -Wextra -Werror` — PASS.
- Test suite: 86 passed, 0 failed.
- Existing x86-64 and C11 positive conformance tests remain passing.
- Existing 300-input mutation fuzz test remains passing (0 crashes).

## Scope note

This is a lexer correctness and robustness patch. It does not implement generics, traits, closures, async/await, a production-grade borrow checker, or a fully self-hosted compiler. Experimental targets remain experimental.
