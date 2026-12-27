# WORST — Security Audit Report

- **Date**: 2026-12-27
- **Target**: `worst 0.1.0-stage1` (`src/`, `runtime/`)
- **Verification**: `make clean && make` (`-Wall -Wextra -Werror`), `python3 tests/run_tests.py` (**82/82 passed**), ASan + UBSan smoke check (`ASAN+UBSAN CHECK OK`).

## Findings & Remediation Status

| ID | Severity | CWE | Location | Issue | Fix | Status |
|---|---|---|---|---|---|---|
| W-SEC-01 | **Critical** | CWE-78 | `src/main.c:249` | `system(cmd)` interpolated `-o`, `rt_dir`, and `tmp_src` into a shell string (command injection). | Replaced with `run_argv()` (`fork` + `execvp` + `waitpid`). Verified with regression test `cmd_injection_output_path`. | **FIXED** |
| W-SEC-02 | **High** | CWE-78 | `src/main.c:295,397,400,403,462,465,506` | Remaining 7 `system()` calls in `pkg list`, `doctor`, `test`, `bench`, `run`. | Replaced with `opendir`/`readdir` (`pkg list`), `pipe`+`fork`+`execvp` (`doctor`), and `run_argv()` (`test`, `bench`, `run`). Confirmed `grep "system(" src/ runtime/` returns 0 matches. | **FIXED** |
| W-SEC-03 | **Medium** | CWE-377 / CWE-59 | `src/main.c:216,238,503` | Predictable PID-only temp file paths (`worst_out_<pid>.s/.c`, `worst_run_<pid>`). | Replaced with atomic `mkdtemp()` (`worst_XXXXXX`, mode `0700`) and cleanup via `unlink()` + `rmdir()`. | **FIXED** |
| W-SEC-04 | **Medium** | CWE-22 | `src/main.c:139,258,302` | Module imports, `worst new`, and `worst pkg add` did not validate names against `..` or `/` traversal. | Added `is_safe_name()` restricting names to `[a-zA-Z0-9_-]` without `..` or leading `-`. Verified with `path_traversal_new_rejected`. | **FIXED** |
| W-SEC-05 | **Low** | CWE-426 / Info leak | `src/main.c:122` | Hardcoded build-machine fallback path in `find_rt_dir()`. | Changed fallback to relative `"runtime"`. | **FIXED** |
| W-SEC-06 | **Info** | — | `src/main.c:227` | `-Wformat-truncation=` hint under ASan build for `cand[512]` in `resolve_imports()`. | Non-exploitable because `is_safe_name()` + `snprintf` bound the write; candidate buffer can be widened to `1024` in next pass. | **FIXED** (widened `cand` to `1024`) |

## Dynamic & Fuzz Verification
- **Deep nesting (`400` levels)**: Gracefully rejected without stack overflow.
- **300 mutated fuzz inputs**: 0 crashes.
- **ASan + UBSan** (`-fsanitize=address,undefined`): Clean on `check tests/pass/19_std_nn.wr`, `ir tests/pass/01_hello_arith.wr`, and `doc tests/pass/02_structs_methods.wr`.
