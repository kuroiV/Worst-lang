# Security Policy — WORST

## Supported Versions
| Version | Status |
|---|---|
| `0.1.0-stage1` | Active development (experimental, not production-hardened for untrusted multi-tenant inputs) |

## Compiler & Toolchain Security Guarantees
- **Zero shell invocation**: The compiler driver (`src/main.c`) invokes external tools (`gcc`, `as`, `ld`, `python3`) and compiled binaries exclusively via POSIX `fork()` + `execvp()` with argument arrays.
- **Isolated temporary directories**: Intermediate `.s`/`.c` files and `worst run` executables are placed in atomic `mkdtemp()` directories (`0700` permissions) inside the first writable temp directory (`$TMPDIR`, `$PREFIX/tmp`, `/tmp`, etc.).
- **Path validation**: `worst new <name>`, `worst pkg add <name>`, and `import <mod>` reject `..`, `/`, `\`, leading `-`, and non-`[a-zA-Z0-9_-]` characters.
- **Memory safety boundary**: Safe WORST code enforces ownership/move checks, basic borrow exclusivity, dangling-reference rejection, bounds checking, and requires `unsafe { ... }` for raw pointer dereferences. Raw pointers and FFI inside `unsafe` are the programmer's responsibility.

## Reporting a Vulnerability
Please report security issues privately with a minimal `.wr` or CLI reproducer, affected version (`worst --version`), OS/arch, and compiler version (`gcc --version` / `clang --version`). Do not publish exploit payloads for unpatched issues before coordination.
