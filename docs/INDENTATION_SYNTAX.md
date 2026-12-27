# WORST Indentation Syntax Proposal

Status: PROPOSED — grammar migration has not started.
Target: post-0.2.x syntax transition.
Decision owner: repository maintainer.

This document defines a candidate grammar. It does not change the current compiler grammar. Implementation must not begin until this proposal is accepted.

## 1. Goals

- Blocks use indentation rather than braces.
- One indentation level is exactly four ASCII spaces.
- Tabs in leading indentation are rejected.
- Statement-ending semicolons are removed.
- Existing types, expression precedence, ownership rules, and runtime semantics are preserved.
- The transition is reversible through a source converter and compatibility window.

## 2. Canonical example

    module main
    import math

    fn jumlah(a: i64, b: i64) -> i64:
        return a + b

    fn main() -> i64:
        let hasil = jumlah(3, 4)
        println_i64(hasil)
        return 0

## 3. Block introducers

A block header ends with a colon followed by a physical newline. The next non-blank, non-comment line must be indented exactly one level deeper.

    fn calculate(x: i64) -> i64:
        if x > 0:
            return x
        else:
            return 0

    while condition:
        work()

    for item in items:
        consume(item)

    impl Counter:
        fn increment(self: &mut Counter):
            self.value += 1

    unsafe:
        raw_write(ptr, value)

    match result:
        Ok(value):
            use(value)
        Err(error):
            report(error)

Struct fields and enum variants are one item per indented line:

    struct Point:
        x: f64
        y: f64

    enum Outcome:
        Success(i64)
        Failure(str)

A block cannot be empty. A pass statement must be added to the language before migration is complete.

## 4. Indentation rules

- One level is exactly four ASCII spaces.
- A tab in leading indentation is an error with line and column.
- Indentation may increase only by four spaces at a block boundary.
- Dedentation must match a previous indentation level exactly.
- Unexpected indentation is an error.
- Blank and comment-only lines do not affect the indentation stack.
- Trailing whitespace is ignored.
- LF and CRLF are accepted.
- Lexer emits NEWLINE, INDENT, and DEDENT. All pending DEDENT tokens are emitted before EOF.

## 5. Newlines and continuation

A newline terminates a statement unless the lexer is inside balanced parentheses or brackets, or the previous significant token requires continuation.

    let total = first +
        second +
        third

    let value = calculate(
        input,
        options,
    )

Continuation indentation is cosmetic and does not open a block. A colon inside a type annotation, slice, or expression is not a block introducer; only a recognized block header ending in a colon opens indentation.

## 6. Statement separation

- Semicolons are not part of the new grammar.
- Each simple statement occupies one logical line.
- Multiple statements on one physical line are rejected.
- Newlines inside parentheses or brackets are continuation.
- Line comments end at the physical newline.
- Existing nested block comments remain supported.

## 7. Lexer contract

The lexer must preserve source locations and emit:
- NEWLINE: end of a logical statement.
- INDENT: exactly one four-space indentation increase.
- DEDENT: close one indentation level.
- EOF: after a synthetic final NEWLINE, if needed, and all pending DEDENT tokens.

The lexer must not emit indentation tokens inside parentheses/brackets or while consuming multiline block comments. It diagnoses inconsistent indentation before parser execution.

## 8. Parser contract

- Parser consumes indentation tokens; it does not infer indentation from source columns.
- A block parser consumes INDENT, statements, and matching DEDENT.
- All block-bearing AST constructs share the same block parser.
- Struct and enum members use the same indentation boundary model.
- Error recovery synchronizes at NEWLINE, DEDENT, and EOF.
- Semantic analysis and code generation remain syntax-agnostic.

## 9. Migration and compatibility

1. Freeze this proposal and add golden lexer/parser tests.
2. Implement indentation tokenization behind a feature flag or separate parser entry point.
3. Add a converter from brace/semicolon syntax. Preserve comments where possible and refuse ambiguous constructs rather than silently corrupting source.
4. Run old and new syntax through semantic analysis and both backends; compare stdout and exit status.
5. Migrate std, tests, examples, bootstrap, docs, and tooling only after parity is established.
6. Update formatter, LSP, and syntax highlighting.
7. Keep a compatibility window; remove the old grammar only in a versioned breaking release.

## 10. Required tests

- Nested blocks at depths 1, 2, 3, and 256.
- Missing, extra, mixed, and inconsistent indentation.
- Tabs in leading indentation.
- Blank/comment-only lines after block headers.
- EOF with and without final newline.
- CRLF and LF.
- Multiline calls, arrays, types, and expressions.
- Colons in slices, struct literals during transition, and match patterns.
- Nested block comments across lines.
- Parser recovery after malformed indentation.
- Formatter idempotence.
- Converter round-trip and refusal cases.
- Differential x86-64/C execution.

## 11. Acceptance gate

Migration is complete only when all tests pass on x86-64 and C, stdlib and bootstrap are migrated, formatter output is stable, LSP diagnostics use correct positions, and the converter has regression coverage.

No performance, safety, or feature-completeness claim is implied by this proposal.
