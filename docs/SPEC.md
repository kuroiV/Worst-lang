# WORST Language Specification (v0.1.0-stage0)

Status markers used throughout this document:
- **[IMPLEMENTED]**: Working in `worstc` Stage 0 and verified by `tests/run_tests.py`.
- **[PLANNED]**: Specified for Stage 1 / Stage 2; not yet implemented in Stage 0.

## 1. Lexical Structure [IMPLEMENTED]
- **Encoding**: UTF-8 source files (`.wr`).
- **Comments**: Line comments `// ...` and nestable block comments `/* ... */`.
- **Identifiers**: `[A-Za-z_][A-Za-z0-9_]*`.
- **Literals**:
  - Decimal (`123`, `1_000_000`), Hex (`0xff`), Binary (`0b1010`).
  - Floats (`3.14`, `1e-5`).
  - Strings (`"hello\n"`) with escapes (`\n`, `\r`, `\t`, `\\`, `\"`, `\0`).
  - Characters (`'a'`, `'\n'`), evaluated as integer byte values.

## 2. Type System [IMPLEMENTED]
- **Primitives**: `void`, `bool`, `i8`, `i16`, `i32`, `i64`, `u8`, `u16`, `u32`, `u64`, `usize`, `f32`, `f64`, `str` (fat pointer `{ ptr: *const u8, len: usize }`).
- **Compound Types**:
  - Fixed arrays: `[N]T` (value type, stack-allocated, bounds-checked indexing).
  - Slices: `[]T` (fat pointer `{ ptr: *T, len: usize }`, runtime bounds-checked).
  - References: `&T` (shared immutable), `&mut T` (exclusive mutable, linear/non-Copy).
  - Raw pointers: `*T`, `*mut T` (dereferencing and indexing require `unsafe { ... }`).
  - Structs: `struct Name { field: Type, ... }` (Copy by default) and `own struct Name { ... }` (move semantics, non-Copy).
  - Tagged Unions / Enums: `enum Name { Variant, Variant(Type), ... }`.
- **Generics**: Syntax parsed for `<T>` type parameters; full monomorphization is **[PLANNED]** for Stage 1.

## 3. Declarations & Control Flow [IMPLEMENTED]
- `module <name>;`, `import <name>;`, `const NAME: Type = expr;`
- `fn name(params...) -> RetType { ... }`
- `impl Type { fn method(self: &Type, ...) -> RetType { ... } }`
- `extern "C" fn name(params...) -> RetType;`
- `let [mut] x[: Type] = expr;` (local type inference from initializer).
- `if cond { ... } else { ... }`
- `while cond { ... }`
- `for i in lo..hi { ... }`
- `match expr { Enum::Variant(bind) => { ... }, _ => { ... } }`
- `defer stmt;` (deterministic LIFO execution on block exit and before `return`).
- `unsafe { ... }` (required for raw pointer dereference `*p` and raw pointer indexing `p[i]`).

## 4. Built-in Runtime Intrinsics [IMPLEMENTED]
- `print_str(s: str)`, `println_str(s: str)`
- `print_i64(v: i64)`, `println_i64(v: i64)`
- `print_f64(v: f64)`, `println_f64(v: f64)`
- `alloc_bytes(size: usize) -> *mut u8`, `free_bytes(ptr: *mut u8)`
- `panic(msg: str) -> void`
- `clock_ns() -> u64`
