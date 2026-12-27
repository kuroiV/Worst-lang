# WORST Memory Model & Safety Boundaries

Version 0.2.3 status: **LIMITED / EXPERIMENTAL**. The current compiler implements useful static ownership and borrow checks, but this document is not a claim of complete memory safety or a sound Rust-like type system.

## 1. Ownership and moves [LIMITED]

- Ordinary structs are Copy when their fields are Copy.
- own structs and mutable references use non-Copy/move semantics.
- Moving a tracked non-Copy local marks the source as moved; later use is rejected.
- alloc_bytes returns a tracked owned mutable byte pointer. free_bytes consumes that tracked owner.
- Supported pointer casts and selected owned-aggregate field paths preserve ownership state.

Known limitations:
- This is not whole-program alias analysis. Raw pointer copies, pointer arithmetic, foreign calls, and aliases hidden in unsupported aggregates can escape tracking.
- Partial moves of individual struct fields are not independently modeled.
- Move state is conservative across control-flow paths; full path-sensitive dataflow is not implemented.

## 2. Borrowing [LIMITED]

- Multiple shared borrows of the same tracked root are permitted.
- A mutable borrow conflicts with shared or mutable borrows of that root.
- Direct mutation while a tracked borrow is active is rejected.
- Multiple mutable borrows of the same tracked root passed to one call are rejected.

The checker primarily uses lexical scopes and tracked root variables. It is not a complete Non-Lexical Lifetime (NLL) implementation. Reborrowing, field-sensitive borrowing, aliasing through arbitrary expressions, and concurrency traits such as Send/Sync are incomplete or planned.

## 3. Lifetime escape checks [LIMITED]

The checker rejects known cases where references or slices derived from local variables escape through supported assignments, struct fields, or return expressions. This does not prove safety for raw pointers, foreign functions, unsafe blocks, or aliasing forms that the current checker cannot trace.

Do not store a reference or slice beyond the lifetime of its source. Prefer returning owned values or borrowing from an input whose lifetime is externally guaranteed.

## 4. Unsafe boundary [LIMITED]

Raw pointer dereference and raw pointer indexing require an unsafe block. Within unsafe code, the programmer is responsible for:
- pointer validity and provenance;
- alignment and initialized memory;
- allocation bounds and lifetime;
- aliasing and mutation rules;
- correct interaction with C/OS APIs.

The unsafe keyword is an explicit audit boundary, not a runtime sandbox and not a guarantee that the operation is valid.

## 5. Bounds checking [IMPLEMENTED]

Safe array, slice, and string indexing emits runtime bounds checks. Out-of-range access terminates through a deterministic runtime panic path. Unsafe raw pointer indexing is outside this guarantee.

## 6. Integer overflow [LIMITED]

Unsigned fixed-width arithmetic wraps modulo the type width. Signed overflow is undefined behavior in the current language version; programs must not depend on the observed hardware wraparound. Runtime division by zero and signed minimum divided by negative one are not yet guaranteed to produce a defined language-level trap.

## 7. Validation status

The conformance suite exercises known positive and negative cases. GCC/Clang, ASan, UBSan, differential testing, and mutation fuzzing are being added as CI gates. These checks improve defect discovery but do not prove absence of memory-safety or miscompilation bugs.

Before a 1.0 safety claim, WORST still needs:
- NLL or an explicitly narrower and formally documented lifetime model;
- field-sensitive and alias-aware borrow checking;
- comprehensive ownership tracking across all pointer and aggregate operations;
- systematic sanitizer and long-running fuzz campaigns;
- independent review of unsafe intrinsics and runtime boundaries.


## 8. Transactional borrow-state replacement

Replacing a reference held by a local binding validates the new loan before releasing the previous loan. If the replacement conflicts with another active borrow, the destination retains its previous loan and the original owner remains protected. Regression coverage is in tests/fail/39_borrow_assignment_transaction.wr.


## 9. Moving borrowed owners

A tracked value cannot be moved while any shared or mutable borrow of its storage remains active. Ownership transfer is rejected without changing the source state. This applies to owned pointers and owned aggregates tracked by the semantic analyzer; raw-pointer aliases and unsafe/foreign code remain outside the checker guarantee. Regression coverage is in tests/fail/40_move_while_borrowed.wr.


## 10. Checked aggregate layout arithmetic

Array type and literal sizes, struct field offsets and final padding, and enum payload layouts are checked before size arithmetic. Layout overflow produces a source-located semantic error instead of wrapping size_t calculations and emitting an undersized object layout. This is a compiler layout guarantee, not a runtime bounds or allocator guarantee. Regression coverage is in tests/fail/41_array_type_size_overflow.wr.


## 11. Slice range validation

Every checked slice operation validates both endpoints: the start must not exceed the end, and the end must not exceed the source length. The runtime computes the resulting length only after validation, preventing size_t underflow for reversed ranges. Raw-pointer slices remain the responsibility of unsafe code.


## 12. Validate before C slice pointer arithmetic

The C backend constructs slices through `worst_slice_make`: it validates endpoint ordering and bounds, checks the element-offset multiplication, and only then forms the resulting pointer. This avoids evaluating potentially invalid pointer arithmetic as a separate compound-literal initializer before the bounds check. The guarantee applies to checked array/slice values; raw pointers remain unsafe.

- Slice construction also checks `lo * element_size` and integer-address addition before forming the result pointer; zero-offset null slices avoid null-pointer arithmetic.
