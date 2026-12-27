# WORST Language Specification

Version: 0.2.3  
Status: living specification for the Stage 0/Stage 1 compiler.

## Status vocabulary
- **[IMPLEMENTED]**: present in the compiler/runtime and covered by repository tests.
- **[LIMITED]**: implemented with documented restrictions or conservative analysis.
- **[EXPERIMENTAL]**: incomplete, target-dependent, or insufficiently validated for a stable guarantee.
- **[PLANNED]**: not implemented.

An implemented feature is not a claim of complete soundness across every target. See docs/MEMORY_MODEL.md.

## 1. Source and lexical structure [IMPLEMENTED]
- Source files use UTF-8 and the .wr extension.
- Identifiers use [A-Za-z_][A-Za-z0-9_]*.
- Line comments begin with //; block comments use /* ... */ and may nest.
- Integer literals support decimal (including leading zeroes), hexadecimal (0x), and binary (0b) forms. Underscores may separate digits but may not lead, trail, or repeat.
- Floating-point literals support decimal fractions and exponents.
- String and character literals support newline, carriage-return, tab, quote, backslash, and NUL escapes. Unknown or incomplete escapes are compile-time errors. Raw line breaks are not allowed inside character literals, and an empty character literal is invalid. The NUL escape is lexed, but embedded-NUL preservation in string values is **[EXPERIMENTAL]** because the current AST stores string data as NUL-terminated text; do not use it to represent bytes after a NUL.
- Character literals contain exactly one byte and represent byte values. Full Unicode scalar-value character semantics are [PLANNED].

Malformed numeric separators, invalid digits, numeric overflow beyond the supported literal range, and invalid characters following a number are diagnosed.

## 2. Types [IMPLEMENTED]
### 2.1 Primitive types
- void, bool
- Signed integers: i8, i16, i32, i64
- Unsigned integers: u8, u16, u32, u64, usize
- Floating point: f32, f64
- str: immutable byte string represented as pointer plus length.

Integer widths are fixed by their names. usize has the width of the target's native pointer-sized unsigned integer.

### 2.2 Compound types
- Fixed arrays: [N]T.
- Slices: []T, represented as pointer plus element count.
- Shared references: &T.
- Mutable references: &mut T.
- Raw pointers: *T and *mut T.
- Structs: struct Name { ... }; ordinary structs are Copy when their fields are Copy.
- Owned structs: own struct Name { ... }; these use move semantics.
- Tagged enums: enum Name { Variant, Variant(T), ... }.

Generic parameter syntax is parsed, but generic type checking and monomorphization are [EXPERIMENTAL] and must not be relied upon.

## 3. Integer and floating-point semantics
### 3.1 Integer representation [IMPLEMENTED]
Integer values use fixed-width two's-complement representation on supported targets. Unsigned values use the full range from zero through 2^N-1. Signed values use the range from -2^(N-1) through 2^(N-1)-1.

Comparisons require operands of exactly the same type; implicit signed/unsigned or width conversions are not performed. Ordered comparisons are restricted to numeric operands. Equality comparisons may compare matching scalar/pointer types. Logical && and || require bool operands. Comparisons are signed for signed integer types and unsigned for unsigned integer types. In particular, u64 division, remainder, and relational comparisons are unsigned operations.

### 3.2 Arithmetic and overflow [LIMITED]
- Unsigned addition, subtraction, and multiplication wrap modulo 2^N.
- Signed addition, subtraction, and multiplication that overflow the representable range are undefined behavior in version 0.2.3. Programs must not rely on the machine's apparent wraparound.
- Signed division truncates toward zero. The remainder has the sign of the dividend.
- Division or remainder by a statically known zero is rejected during semantic analysis.
- A zero divisor known only at runtime, and signed minimum divided by negative one, are not yet guaranteed to produce a defined language-level trap. Treat these cases as [EXPERIMENTAL] and guard them in programs.
- Shift counts outside the range 0 .. N-1 are [EXPERIMENTAL]; do not rely on their behavior.
- Floating-point operations follow the host IEEE-754 implementation where available. Ordered comparisons with NaN (`<`, `<=`, `>`, `>=`, `==`) are false; `!=` is true. NaN payload preservation and cross-target bit-identical results are not guaranteed.

### 3.3 Casts and integer widths [LIMITED]
Explicit integer casts are required when changing integer types. Narrowing keeps the destination-width low bits on supported two's-complement targets; destination signedness determines how the resulting bit pattern is interpreted. Widening extends signed values by sign and unsigned values by zero. Cross-target differential tests remain required before this is promoted to an unconditional portability guarantee.

Assignments and compound assignments must leave a value represented at the declared destination width. Backend regressions for narrow integers are covered by dedicated tests.

## 4. Expressions and evaluation order
### 4.1 Function and method calls [IMPLEMENTED]
For a call f(a, b, c), the callee is evaluated first, then arguments are evaluated exactly once from left to right. A method call evaluates its receiver first, then explicit arguments from left to right. This order is part of the language contract and must be preserved by every backend.

### 4.2 Other expressions [LIMITED]
Logical && and || are short-circuiting. The relative evaluation order of operands for other binary operators and of independent struct/array literal elements is not yet a stable cross-backend guarantee unless explicitly sequenced by the program. Avoid side effects in those expressions.

## 5. Declarations and control flow [IMPLEMENTED]
- module name;, import name;, and typed constants.
- fn name(params...) -> ReturnType { ... }.
- impl Type { ... } methods.
- extern "C" fn ...;.
- let [mut] name[: Type] = expression.
- if/else, while, range-based for, and enum match.
- break and continue inside loops.
- defer statement: deferred statements execute in last-in-first-out order when the containing scope exits, including a return from that scope.
- unsafe { ... }: explicit unsafe block.

## 6. Ownership, borrowing, and lifetime rules
### 6.1 Moves and Copy [LIMITED]
Primitive scalar values and ordinary structs composed of Copy fields are Copy. own struct values and mutable references are non-Copy. Moving a non-Copy value transfers the compiler's ownership state; subsequent use of the moved source is rejected.

The alloc_bytes intrinsic returns an owned mutable byte pointer. Passing that pointer to free_bytes consumes the tracked ownership. Reusing a tracked moved owner is rejected. Casts and supported aggregate-field paths preserve ownership information, but this is not a complete alias analysis for arbitrary raw pointers.

### 6.2 Borrowing [LIMITED]
- Multiple shared borrows may coexist.
- A mutable borrow is exclusive with all other active borrows of the same tracked root.
- Direct mutation while a tracked borrow is active is rejected.
- Direct reads of a root variable while it has an active mutable borrow are also rejected; access must go through the active mutable reference.
- Passing two mutable borrows of the same tracked root to one call is rejected.
- Reborrows through dereference chains are traced back to the tracked original owner. The current lexical checker conservatively rejects overlapping mutable reborrows while the parent borrow remains active; valid NLL reborrow patterns may therefore be rejected.
- Method receiver borrows are checked against argument borrows and existing tracked borrows. The checker currently treats an entire root variable as one borrow unit; disjoint struct fields are not proven independent.

The current checker is primarily lexical and conservative. It is not a complete Non-Lexical Lifetime (NLL) implementation. Borrow tracking through nested aggregates, pointer arithmetic, unions, and arbitrary unsafe code is incomplete.

### 6.3 Lifetimes and escape [LIMITED]
A reference or slice derived from a local variable must not outlive that local. The checker rejects known escapes through supported assignments, struct fields, and returns. This is not a proof of memory safety for code using raw pointers, foreign functions, or unsupported aliasing patterns.

### 6.4 Unsafe [LIMITED]
Raw pointer dereference and raw pointer indexing require an unsafe block. Unsafe code transfers responsibility for pointer validity, alignment, provenance, bounds, initialization, and aliasing to the programmer. Unsafe does not disable ordinary type checking.

## 7. Runtime intrinsics [IMPLEMENTED]
The compiler provides printing, allocation/free, panic, monotonic clock, file, networking, threading, atomic, and math intrinsics as registered in src/sema.c and implemented by the runtime or platform support.

Exact intrinsic signatures are defined by builtin registration and runtime/worst_rt.h. These low-level APIs are platform-dependent; consult their declarations before use.
The standard-library `thread.parallel_sum_i64` helper accumulates modulo 2^64 and returns the resulting two's-complement `i64` bit pattern; this helper's wraparound contract is explicit and does not change the language's general signed-overflow rules.

## 8. Backends and targets
- Native x86-64 System V assembly backend: [IMPLEMENTED] for the tested Linux x86-64 target.
- C11 backend: [IMPLEMENTED]; output is compiled with the configured host C compiler.
- AArch64 backend: [EXPERIMENTAL]; code generation exists, but execution/ABI validation is incomplete.
- WebAssembly text backend: [EXPERIMENTAL]; WAT emission is not a guarantee of a validated runnable .wasm artifact.
- Windows, macOS, Android/Termux native ABI support: [EXPERIMENTAL] until independently built and tested on those platforms.

## 9. Diagnostics and conformance
Diagnostics include source filename, line, and column, followed by an error or warning message. Error text is not yet a stable machine-readable interface. The compiler should provide a cause and a practical suggestion when it can do so without guessing.

The parser enforces a maximum recursive nesting depth of 256 for expressions, unary operators, types, and statements/blocks. Inputs exceeding the limit are rejected with a source-located diagnostic rather than being allowed to exhaust the compiler process stack. This is an implementation resource limit, not a semantic language limit, and may be adjusted in later compiler versions.

The conformance suite lives in tests/pass and tests/fail. Differential tests compare output and exit status between available backends. Sanitizer and fuzz jobs are quality gates, not proofs that the compiler is free of defects.

## 10. Explicit non-goals for version 0.2.3
Generic monomorphization, traits, closures, automatic Drop/RAII, NLL, complete field-sensitive borrowing, async/await, GPU code generation, and a production self-hosting compiler are not stable features. They remain [PLANNED] or [EXPERIMENTAL] until implemented and tested.
