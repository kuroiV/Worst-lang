# Indentation Syntax — Implementation Contract

Status: design contract for the 0.3 parser/lexer work. The existing brace-and-semicolon syntax remains supported and is the compatibility baseline.

## Goals

- Add optional indentation-delimited blocks without changing the meaning of existing programs.
- Keep the lexer deterministic and make indentation errors source-located diagnostics.
- Preserve source locations and token text lifetimes.
- Do not silently reinterpret indentation inside expressions, strings, comments, or explicit brace blocks.

## Surface syntax

```worst
fn add(a: i64, b: i64) -> i64:
    return a + b

fn main() -> i64:
    let answer = add(20, 22)
    println_i64(answer)
    return 0
```

The colon terminating a declaration/control-flow header opens an indentation block. A dedent closes it. A newline terminates a simple statement when the lexer is not inside a continued expression.

## Compatibility rules

1. Existing `{ ... }` blocks and `;` terminators continue to work unchanged.
2. Indentation mode is activated only by a header-ending colon followed by a more-indented nonblank logical line.
3. Tabs in indentation are rejected; indentation uses spaces only.
4. Indentation levels must match a previously observed level exactly when dedenting.
5. Blank lines and comment-only lines do not alter indentation.
6. Newlines inside parentheses and brackets are continuation whitespace.
7. Explicit brace blocks retain their existing grammar; indentation tokens must not be emitted for their interior.
8. EOF emits all pending dedents before EOF.

## Lexer contract

The lexer will emit synthetic block-open, block-close, and statement-terminator tokens while retaining original source locations. The implementation must use a dynamically sized indentation stack (not a fixed nesting limit), track delimiter depth, and distinguish physical from logical newlines. Nested block comments must update physical line state. A malformed dedent or tab indentation is a hard lexical error.

## Parser contract

The parser will accept either explicit braces or the synthetic block delimiters at every block-bearing grammar site: function bodies, `if/else`, `while`, `for`, `unsafe`, and statement blocks. Top-level declarations remain newline-separated in indentation form. Match-arm syntax is not part of the first indentation release unless it can be added without ambiguity.

## Required tests

- Nested blocks at multiple indentation depths.
- Empty files, trailing newline, no trailing newline, blank lines, and comment-only lines.
- Tabs, mixed tabs/spaces, inconsistent dedent, and unexpected indentation.
- Multiline parenthesized calls and array expressions.
- Nested and multiline block comments.
- Brace syntax regression corpus unchanged.
- Parser recovery after a malformed indentation block.
- Identical program behavior from C and native backends for equivalent brace and indentation fixtures.

## Release gate

Do not advertise indentation syntax as supported until lexer/parser, formatter, LSP diagnostics, examples, and regression tests agree. Run `make clean && make`, `make test`, `make check`, and the fuzz suite; record exact outputs and platform/compiler versions. Keep the feature on a branch until all gates pass.
