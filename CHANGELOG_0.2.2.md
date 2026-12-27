# WORST 0.2.2

## Safety improvement

- Semantic analysis now rejects statically-known zero divisors for `/` and `%` before code generation.
- Handles integer and floating-point literal zero; emits a source-located diagnostic instead of leaving behavior to backend traps or C undefined behavior.
- Added regression cases for integer division, integer remainder, and floating-point division by zero.

## Validation

- Clean GCC build with `-std=c11 -O2 -Wall -Wextra -Werror`.
- Full regression suite: 89 passed, 0 failed.
- 300 mutated-input fuzz cases: no crashes.

## Scope

This does not yet detect zero values hidden behind variables or arbitrary constant expressions. Generic monomorphization, traits, closures, full NLL/RAII, async/await, debugger, GPU/autograd, and production self-hosting remain incomplete.
