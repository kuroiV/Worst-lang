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
- Add generated-code assertions for unsigned arithmetic, comparisons, and logical operators.
- Normalize i64-backed boolean conditions before emitting WebAssembly `if` instructions.
- Keep ARM64 locals anchored to a stable frame pointer while expression temporaries use the stack, and use an encodable prologue/epilogue frame sequence.
- Add a dedicated CI job that assembles emitted AArch64 and validates WAT with WABT; passing this job verifies target syntax and module validation, not full target runtime semantics.

- Make borrow replacement transactional: a rejected reference assignment no longer releases the destination's existing loan or corrupts source borrow counters.
- Add a regression proving a failed replacement cannot make the previous owner appear available for a conflicting mutable borrow.

- Reject ownership moves while the source has active shared or mutable borrows; failed moves preserve the source ownership state.
- Add a regression for moving an allocated owner while a reference to its binding remains active.

- Reject array type/literal sizes and struct/enum layouts that overflow the target address space; use checked alignment and addition before computing aggregate offsets.
- Add a compile-fail regression for an array field whose element-count multiplication overflows size_t.

- Validate both slice endpoints in the native runtime: reject reversed ranges and ends beyond the source length before computing the resulting length.
- Update C11 and x86-64 code generation to use the shared range-check helper and add runtime regressions for both invalid cases.

- Route C backend slice construction through `worst_slice_make`, which checks both endpoints and offset multiplication before performing pointer arithmetic.

- Harden slice construction against element-offset multiplication and pointer-address overflow; avoid undefined null-pointer arithmetic for zero-offset slices.
- Fix C backend slice lowering to pass the element byte size itself (not `sizeof` an integer literal), preserving correct offsets for element types such as `i64`.
