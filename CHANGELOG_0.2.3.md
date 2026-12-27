# WORST 0.2.3

## Lexer correctness and hardening

- Reject numeric separators unless each underscore is between valid digits for the literal base.
- Reject invalid alphanumeric suffixes and invalid base digits instead of silently tokenizing the remainder as a separate identifier or number.
- Accept separators in decimal exponents (for example, `1e1_2`).
- Add positive and negative regression coverage for decimal, hexadecimal, binary, and floating-point literals.

Generic monomorphization and full lifetime analysis remain planned work; this release does not claim those features are implemented.

## Semantic and backend correctness

- Require exact operand-type agreement for comparisons; reject implicit signed/unsigned or width mixing.
- Require boolean operands for logical `&&` and `||` and numeric operands for ordered comparisons.
- Fix x86-64 IEEE-754 comparisons so unordered NaN values produce false for ordered predicates and equality, and true for inequality.
- Add a cross-backend NaN comparison regression test.
- Make the experimental AArch64 backend select signed or unsigned division, remainder, shifts, and ordered comparisons from operand types; add short-circuit logical operators.
- Make the experimental WebAssembly backend select signed or unsigned integer operations, widen comparison results to the language's i64 boolean representation, and preserve short-circuit behavior.
- Add generated-code assertions for unsigned arithmetic, comparisons, and logical operators. These checks validate emitted text, not native ARM64 execution or WebAssembly runtime behavior.
