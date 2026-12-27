# WORST Self-Hosting & Bootstrap Strategy

## 1. Bootstrap Stages
1. **Stage 0 (`worstc` in C11) [IMPLEMENTED]**:
   - Minimal, zero-external-dependency C11 compiler (`src/*.c`, ~2,100 LOC) built with `gcc -std=c11 -O2`.
   - Dual backends:
     - **Native x86-64 System V ABI Assembly (`--backend=x86_64`)**: Emits `.intel_syntax noprefix` assembly assembled and linked via GNU `as`/`ld` (invoked through `gcc` for `crt1.o`/libc linkage).
     - **Optimizing C11 Lowering (`--backend=c`)**: Emits portable C11 compiled with `gcc -O3`.
2. **Stage 1 (Compiler in WORST Subset) [PLANNED]**:
   - Rewrite the lexer, parser, AST, semantic/borrow checker, and x86-64 emitter in the Stage 0 WORST subset.
   - Compile Stage 1 using Stage 0 (`worst build src_sl/main.wr -o worst_stage1`).
3. **Stage 2 (Self-Hosting Verification) [PLANNED]**:
   - Compile Stage 1 source using `worst_stage1` to produce `worst_stage2`.
   - Compile Stage 1 source using `worst_stage2` to produce `worst_stage3`.
   - Verify bit-for-bit reproducibility: `sha256sum worst_stage2 == sha256sum worst_stage3`.

## 2. Unavoidable Platform Dependencies
Self-hosting does not eliminate OS/hardware dependencies:
- **Linux x86-64**: ELF64 object format, System V AMD64 ABI, `crt1.o`, and `libc` (or direct Linux `syscall` runtime profile).
- **Assembler / Linker**: Stage 0 relies on GNU Binutils (`as`, `ld`) and `gcc` driver; direct ELF64 emission is planned for Stage 2.
