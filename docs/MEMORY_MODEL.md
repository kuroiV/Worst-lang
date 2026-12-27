# WORST Memory Model & Adversarial Audit

## 1. Hybrid Ownership & Borrowing Architecture
WORST enforces memory safety in safe code without a garbage collector through three compile-time mechanisms and one runtime invariant:

1. **Affine / Move Semantics (`own struct`, `&mut T`) [IMPLEMENTED]**:
   - Types marked `own struct` (and `&mut T` references) are non-Copy.
   - Assigning, passing by value, or returning a non-Copy variable transitions its ownership state to `OWN_MOVED`.
   - Any subsequent read or use of a moved variable is rejected at compile time (`use of moved value`).
2. **Aliasing XOR Mutability (`&T` vs `&mut T`) [IMPLEMENTED]**:
   - Multiple simultaneous shared borrows (`&T`) are permitted.
   - An exclusive mutable borrow (`&mut T`) requires zero active shared or mutable borrows on the target root variable in the current lexical scope.
   - Direct mutation of a variable while any `&T` or `&mut T` borrow is active is rejected at compile time.
3. **Lifetime Escape Analysis [IMPLEMENTED]**:
   - Returning `&local` or `&mut local` from a function is rejected at compile time (`dangling reference`).
4. **Bounds-Checked Arrays & Slices [IMPLEMENTED]**:
   - Every safe array (`[N]T`), slice (`[]T`), and `str` index/slice operation invokes `worst_bounds_check` / `worst_slice_check` and aborts deterministically on out-of-bounds access.
5. **Explicit `unsafe` Boundary [IMPLEMENTED]**:
   - Raw pointer dereference (`*p`) and raw pointer indexing (`p[i]`) are forbidden outside `unsafe { ... }`.

## 2. Adversarial Audit: Known Stage 0 Limitations
To remain strictly honest about safety boundaries:
- **Lexical vs. Non-Lexical Lifetimes (NLL)**: Stage 0 tracks borrows per lexical scope (`push_scope`/`pop_scope`) rather than fine-grained control-flow liveness.
- **Control-Flow-Sensitive Move Tracking**: Moving a variable inside only one branch of an `if` marks it moved in the enclosing state conservatively, or requires re-initialization.
- **Struct Field Partial Moves**: Moving a single field of an `own struct` is not yet tracked independently of the parent struct.
- **Interior Mutability / Concurrency (`Send`/`Sync`)**: Thread-safety marker traits are **[PLANNED]** for Stage 1.
- **Integer Overflow**: Signed integer overflow in Stage 0 follows two's-complement wraparound in assembly / C11; checked/saturating arithmetic intrinsics are **[PLANNED]**.
