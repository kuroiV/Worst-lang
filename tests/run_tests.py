#!/usr/bin/env python3
import platform
import glob
import os
import random
import re
import subprocess
import sys
import tempfile

WORST = "./worst"
passed = 0
failed = 0

def ok(name):
    global passed
    passed += 1
    print(f"  [PASS] {name}")

def fail(name, detail=""):
    global failed
    failed += 1
    print(f"  [FAIL] {name}: {detail}")

print("=== 1. Positive Conformance Tests (x86_64 & C11 backends) ===")
for path in sorted(glob.glob("tests/pass/*.wr")):
    results = {}
    for backend in (["x86_64", "c"] if platform.machine().lower() in ("x86_64", "amd64") else ["c"]):
        res = subprocess.run([WORST, "run", path, f"--backend={backend}"],
                             capture_output=True, text=True, errors="replace", timeout=15)
        if "�" in res.stdout or "�" in res.stderr:
            fail(f"{os.path.basename(path)} [{backend}]", 
                 f"non-UTF-8 process output: stdout={res.stdout!r} stderr={res.stderr!r}")
            continue
        results[backend] = (res.stdout, res.returncode)
        if res.returncode != 0:
            fail(f"{os.path.basename(path)} [{backend}]",
                 f"rc={res.returncode} stdout={res.stdout!r} stderr={res.stderr.strip()}")
        else:
            ok(f"{os.path.basename(path)} [{backend}]")
    if len(results) == 2 and results["x86_64"] != results["c"]:
        fail(f"{os.path.basename(path)} [differential]",
             f"x86_64=(stdout={results['x86_64'][0]!r}, rc={results['x86_64'][1]}) "
             f"vs c=(stdout={results['c'][0]!r}, rc={results['c'][1]})")

# A non-zero program result is a valid program outcome, not a test-harness
# failure. Compare it explicitly so backend parity covers process exit status.
print("\n=== 1b. Differential Program Exit Status ===")
exit_backends = ["x86_64", "c"] if platform.machine().lower() in ("x86_64", "amd64") else ["c"]
for exit_value, expected_status in [(7, 7), (42, 42), (-1, 255)]:
    exit_source = f"module main; fn main() -> i64 {{ return {exit_value}; }}"
    with tempfile.NamedTemporaryFile("w", suffix=".wr", delete=False) as tf:
        tf.write(exit_source)
        exit_path = tf.name
    try:
        exit_results = {}
        for backend in exit_backends:
            res = subprocess.run([WORST, "run", exit_path, f"--backend={backend}"],
                                 capture_output=True, text=True, errors="replace", timeout=15)
            exit_results[backend] = (res.stdout, res.returncode)
            if res.returncode != expected_status:
                fail(f"program_exit_status {exit_value} [{backend}]",
                     f"expected process rc={expected_status}, got rc={res.returncode}; stderr={res.stderr.strip()}")
            else:
                ok(f"program_exit_status {exit_value} [{backend}] -> {expected_status}")
        if len(exit_results) == 2 and exit_results["x86_64"] != exit_results["c"]:
            fail(f"program_exit_status {exit_value} [differential]",
                 f"x86_64={exit_results['x86_64']!r} vs c={exit_results['c']!r}")
    finally:
        os.unlink(exit_path)

print("\n=== 2. Negative Safety Tests (Ownership, Borrow Checker, Lifetimes, Unsafe) ===")
for path in sorted(glob.glob("tests/fail/*.wr")):
    res = subprocess.run([WORST, "check", path], capture_output=True, text=True, timeout=10)
    if res.returncode == 0:
        fail(os.path.basename(path), "expected compile-time rejection, but succeeded")
    elif res.returncode < 0:
        fail(os.path.basename(path), f"compiler crashed with signal {-res.returncode}")
    else:
        first_line = res.stderr.strip().splitlines()[0] if res.stderr.strip() else ""
        if not re.search(r":\d+:\d+: error:", first_line):
            fail(os.path.basename(path), f"diagnostic lacks source:line:column: {first_line!r}")
            continue
        hint_by_test = {
            "04_dangling_ref_return.wr": "return an owned value",
            "05_unsafe_deref_outside_unsafe.wr": "validate pointer provenance",
            "11_inner_scope_borrow_assignment.wr": "keep the borrow within",
            "13_duplicate_mut_borrow_call.wr": "pass one mutable borrow",
            "14_double_free_bytes.wr": "ownership was transferred earlier",
            "16_unterminated_block_comment.wr": "unterminated block comment",
            "32_indentation_unterminated_block_comment.wr": "unterminated block comment",
            "20_deep_statement_nesting.wr": "maximum statement nesting depth exceeded",
            "21_deep_type_nesting.wr": "maximum type nesting depth exceeded",
            "22_deep_unary_nesting.wr": "maximum unary nesting depth exceeded",
            "23_reinitialize_from_moved_value.wr": "use of moved value 'ptr'",
            "24_duplicate_mut_reborrow.wr": "cannot borrow 'value' as mutable more than once",
            "25_duplicate_mut_reborrow_call.wr": "cannot pass overlapping mutable borrows of 'value'",
            "26_method_receiver_argument_alias.wr": "method receiver and argument create overlapping borrows of 'counter'",
            "27_read_while_mutably_borrowed.wr": "cannot read 'value' while it is mutably borrowed",
            "33_empty_character_literal.wr": "empty character literal",
            "34_newline_character_literal.wr": "newline in character literal",
            "35_incomplete_character_escape.wr": "incomplete character escape",
            "36_multibyte_character_literal.wr": "character literal must contain exactly one byte",
            "37_comparison_type_mismatch.wr": "comparison type mismatch",
            "38_logical_non_bool.wr": "logical operator requires bool operands",
            "39_borrow_assignment_transaction.wr": "cannot borrow 'a' as mutable more than once",
            "40_move_while_borrowed.wr": "cannot move 'ptr' while it is borrowed",
            "41_array_type_size_overflow.wr": "array type size overflows the target address space",
            "42_missing_postfix_member.wr": "expected field or method name",
        }
        expected_hint = hint_by_test.get(os.path.basename(path))
        if expected_hint and expected_hint not in res.stderr:
            fail(os.path.basename(path), f"missing actionable hint {expected_hint!r}: {res.stderr.strip()}")
        else:
            ok(f"{os.path.basename(path)} -> {first_line}")

print("\n=== 3. Numeric Literal Range Validation ===")
for label, source in [
    ("integer_u64_overflow", "module main; fn main() -> i64 { return 18446744073709551616; }"),
    ("integer_decimal_overflow", "module main; fn main() -> i64 { return 999999999999999999999999999999; }"),
    ("integer_binary_overflow", "module main; fn main() -> i64 { return 0b11111111111111111111111111111111111111111111111111111111111111111; }"),
    ("integer_hex_overflow", "module main; fn main() -> i64 { return 0x10000000000000000; }"),
    ("float_overflow", "module main; fn main() -> f64 { return 1e9999; }"),
]:
    with tempfile.NamedTemporaryFile("w", suffix=".wr", delete=False) as tf:
        tf.write(source)
        numeric_path = tf.name
    try:
        res = subprocess.run([WORST, "check", numeric_path], capture_output=True, text=True, timeout=10)
        if res.returncode != 0 and ("out of range" in res.stderr or "supported u64 range" in res.stderr):
            ok(label)
        else:
            fail(label, f"rc={res.returncode} stderr={res.stderr.strip()}")
    finally:
        os.unlink(numeric_path)

print("\n=== 4. Numeric Separator and Malformed Literal Validation ===")
invalid_numeric_literals = [
    ("decimal_double_separator", "1__2"), ("decimal_trailing_separator", "12_"),
    ("hex_leading_separator", "0x_FF"), ("binary_invalid_digit", "0b102"),
    ("binary_double_separator", "0b1__0"), ("identifier_after_number", "123abc"),
    ("float_double_separator", "1.2__5"),
]
for label, literal in invalid_numeric_literals:
    source = f"module main; fn main() -> i64 {{ return {literal}; }}"
    with tempfile.NamedTemporaryFile("w", suffix=".wr", delete=False) as tf:
        tf.write(source)
        numeric_path = tf.name
    try:
        res = subprocess.run([WORST, "check", numeric_path], capture_output=True, text=True, timeout=10)
        if res.returncode != 0 and ("numeric separators" in res.stderr or "invalid character following numeric literal" in res.stderr):
            ok(label)
        else:
            fail(label, f"rc={res.returncode} stderr={res.stderr.strip()}")
    finally:
        os.unlink(numeric_path)

valid_numeric_literals = [
    ("decimal_separator", "1_000", "i64"), ("decimal_leading_zero", "08", "i64"),
    ("hex_separator", "0xCA_FE", "i64"),
    ("binary_separator", "0b1010_0101", "i64"), ("float_separator", "1.2_5", "f64"),
    ("exponent_separator", "1e1_2", "f64"),
]
for label, literal, result_type in valid_numeric_literals:
    source = f"module main; fn main() -> {result_type} {{ return {literal}; }}"
    with tempfile.NamedTemporaryFile("w", suffix=".wr", delete=False) as tf:
        tf.write(source)
        numeric_path = tf.name
    try:
        res = subprocess.run([WORST, "check", numeric_path], capture_output=True, text=True, timeout=10)
        if res.returncode == 0:
            ok(label)
        else:
            fail(label, f"rc={res.returncode} stderr={res.stderr.strip()}")
    finally:
        os.unlink(numeric_path)

print("\n=== 5. Compile-Time Division-by-Zero Diagnostics ===")
for label, source in [
    ("integer_division_by_zero", "module main; fn main() -> i64 { return 9 / 0; }"),
    ("integer_remainder_by_zero", "module main; fn main() -> i64 { return 9 % 0; }"),
    ("float_division_by_zero", "module main; fn main() -> f64 { return 9.0 / 0.0; }"),
]:
    with tempfile.NamedTemporaryFile("w", suffix=".wr", delete=False) as tf:
        tf.write(source)
        divzero_path = tf.name
    try:
        res = subprocess.run([WORST, "check", divzero_path], capture_output=True, text=True, timeout=10)
        if res.returncode != 0 and "constant zero" in res.stderr:
            ok(label)
        else:
            fail(label, f"rc={res.returncode} stderr={res.stderr.strip()}")
    finally:
        os.unlink(divzero_path)

print("\n=== 6. Runtime Bounds-Check Panic Test ===")
oob_src = """module main;
fn main() -> i64 {
    let arr: [3]i64 = [1, 2, 3];
    let idx: i64 = 5;
    let x: i64 = arr[idx];
    return x;
}
"""
with tempfile.NamedTemporaryFile("w", suffix=".wr", delete=False) as tf:
    tf.write(oob_src)
    oob_path = tf.name
try:
    panic_results = {}
    for backend in (["x86_64", "c"] if platform.machine().lower() in ("x86_64", "amd64") else ["c"]):
        res = subprocess.run([WORST, "run", oob_path, f"--backend={backend}"],
                             capture_output=True, text=True, timeout=10)
        panic_results[backend] = (res.stdout, res.returncode)
        if res.returncode != 0 and "index out of bounds" in res.stderr:
            ok(f"oob_panic [{backend}]")
        else:
            fail(f"oob_panic [{backend}]", f"rc={res.returncode} stderr={res.stderr}")
    if len(panic_results) == 2 and panic_results["x86_64"] != panic_results["c"]:
        fail("oob_panic [differential]", f"x86_64={panic_results['x86_64']!r} vs c={panic_results['c']!r}")
finally:
    os.unlink(oob_path)


print("\n=== 6d. Slice range validation ===")
for label, bounds, expected in [
    ("slice_start_after_end", "2..1", "slice start exceeds end"),
    ("slice_end_out_of_bounds", "1..4", "slice end out of bounds"),
]:
    source = f"module main; fn main() -> i64 {{ let arr: [3]i64 = [1, 2, 3]; let s = arr[{bounds}]; return s.len as i64; }}"
    with tempfile.NamedTemporaryFile("w", suffix=".wr", delete=False) as tf:
        tf.write(source)
        slice_path = tf.name
    try:
        for backend in (["x86_64", "c"] if platform.machine().lower() in ("x86_64", "amd64") else ["c"]):
            res = subprocess.run([WORST, "run", slice_path, f"--backend={backend}"], capture_output=True, text=True, timeout=10)
            if res.returncode != 0 and expected in res.stderr:
                ok(f"{label} [{backend}]")
            else:
                fail(f"{label} [{backend}]", f"rc={res.returncode} stderr={res.stderr}")
    finally:
        os.unlink(slice_path)

print("\n=== 6b. Standard-library alignment contract ===")
align_src = "module main; import bits; fn main() -> i64 { return align_up(13 as usize, 3 as usize) as i64; }"
with tempfile.NamedTemporaryFile("w", suffix=".wr", delete=False) as tf:
    tf.write(align_src)
    align_path = tf.name
try:
    align_results = {}
    for backend in (["x86_64", "c"] if platform.machine().lower() in ("x86_64", "amd64") else ["c"]):
        res = subprocess.run([WORST, "run", align_path, f"--backend={backend}"],
                             capture_output=True, text=True, timeout=10)
        align_results[backend] = (res.stdout, res.returncode)
        if res.returncode != 0 and "align_up requires a nonzero power-of-two alignment" in res.stderr:
            ok(f"align_up_rejects_non_power_of_two [{backend}]")
        else:
            fail(f"align_up_rejects_non_power_of_two [{backend}]",
                 f"rc={res.returncode} stderr={res.stderr}")
    if len(align_results) == 2 and align_results["x86_64"] != align_results["c"]:
        fail("align_up [differential]", f"x86_64={align_results['x86_64']!r} vs c={align_results['c']!r}")
finally:
    os.unlink(align_path)

print("\n=== 6c. Standard-library runtime guards ===")
overflow_cases = [
    ("arena_size_overflow",
     "module main; import mem; fn main() -> i64 { let mut a = arena_new(16 as usize); a.alloc((0 as usize) - (1 as usize)); return 0; }",
     "Arena allocation size overflow"),
    ("json_length_overflow",
     "module main; import json; fn main() -> i64 { let mut b = json_buf_new(); b.len = (0 as usize) - (1 as usize); b.push_byte(1 as u8); return 0; }",
     "JsonBuf length overflow"),
    ("csv_length_overflow",
     "module main; import csv; fn main() -> i64 { let mut b = csv_buf_new(); b.len = (0 as usize) - (1 as usize); b.push_byte(1 as u8); return 0; }",
     "CsvBuf length overflow"),
    ("vec_capacity_overflow",
     "module main; import vec; fn main() -> i64 { let mut v = vec_i64_new(8 as usize); v.cap = (0 as usize) - (1 as usize); v.len = v.cap; v.push(1); return 0; }",
     "VecI64 capacity overflow"),
    ("strbuf_capacity_overflow",
     "module main; import string; fn main() -> i64 { let mut b = strbuf_new(8 as usize); b.cap = (0 as usize) - (1 as usize); b.len = b.cap; b.push_byte(1 as u8); return 0; }",
     "StrBuf capacity overflow"),
    ("map_capacity_overflow",
     "module main; import map; fn main() -> i64 { let mut m = map_i64_new(); m.rehash((1 as usize) << 63); return 0; }",
     "HashMapI64 capacity overflow or too small"),
    ("map_signed_index_capacity_overflow",
     "module main; import map; fn main() -> i64 { let mut m = map_i64_new(); m.rehash(1152921504606846976 as usize); return 0; }",
     "HashMapI64 capacity overflow or too small"),
    ("map_non_power_of_two_capacity",
     "module main; import map; fn main() -> i64 { let mut m = map_i64_new(); m.rehash(24 as usize); return 0; }",
     "HashMapI64 capacity must be a power of two"),
    ("nn_null_relu_input",
     "module main; import nn; fn main() -> i64 { relu_inplace(0 as *mut f64, 1 as usize); return 0; }",
     "relu_inplace received a null input pointer"),
    ("tensor_null_output",
     "module main; import tensor; fn main() -> i64 { tensor_fill(0 as *mut f64, 1 as usize, 0.0); return 0; }",
     "tensor_fill received a null output pointer"),
    ("hash_null_input",
     "module main; import hash; fn main() -> i64 { fnv1a_64(0 as *u8, 1 as usize); return 0; }",
     "fnv1a_64 received a null input pointer"),
    ("sort_null_input",
     "module main; import sort; fn main() -> i64 { sort_i64(0 as *mut i64, 2 as usize); return 0; }",
     "sort_i64 received a null input pointer"),
    ("base64_length_overflow",
     "module main; import base64; fn main() -> i64 { b64_encoded_len((0 as usize) - (1 as usize)); return 0; }",
     "base64 encoded length input overflow"),
    ("base64_null_buffer",
     "module main; import base64; fn main() -> i64 { b64_encode(0 as *u8, 1 as usize, 0 as *mut u8); return 0; }",
     "b64_encode received a null buffer pointer"),
    ("tensor_dimension_exceeds_i64",
     "module main; import tensor; fn main() -> i64 { tensor_fill(1 as *mut f64, ((0 as usize) - (1 as usize)), 0.0); return 0; }",
     "tensor dimension exceeds supported i64 index range"),
    ("tensor_element_count_overflow",
     "module main; import tensor; fn main() -> i64 { tensor_transpose(0 as *f64, 0 as *mut f64, 4294967296 as usize, 4294967296 as usize); return 0; }",
     "tensor element count exceeds supported i64 index range"),
    ("nn_dimension_exceeds_i64",
     "module main; import nn; fn main() -> i64 { relu_inplace(1 as *mut f64, ((0 as usize) - (1 as usize))); return 0; }",
     "NN dimension exceeds supported i64 index range"),
    ("nn_matrix_element_count_overflow",
     "module main; import nn; fn main() -> i64 { dense_forward(0 as *f64, 0 as *f64, 0 as *f64, 0 as *mut f64, 4294967296 as usize, 4294967296 as usize); return 0; }",
     "NN matrix element count exceeds supported i64 index range"),
    ("hash_len_exceeds_i64",
     "module main; import hash; fn main() -> i64 { fnv1a_64(1 as *u8, ((0 as usize) - (1 as usize))); return 0; }",
     "hash input length exceeds supported i64 index range"),
    ("sort_len_exceeds_i64",
     "module main; import sort; fn main() -> i64 { is_sorted_i64(1 as *i64, ((0 as usize) - (1 as usize))); return 0; }",
     "sort length exceeds supported i64 index range"),
    ("cli_eq_null_buffer",
     "module main; import cli; fn main() -> i64 { eq_bytes(0 as *u8, 1 as *u8, 1 as usize); return 0; }",
     "eq_bytes received a null buffer pointer"),
    ("cli_parse_null_buffer",
     "module main; import cli; fn main() -> i64 { parse_i64_bytes(0 as *u8, 1 as usize, 0); return 0; }",
     "parse_i64_bytes received a null input pointer"),
    ("csv_length_exceeds_i64",
     "module main; import csv; fn main() -> i64 { let mut b = csv_buf_new(); b.len = 9223372036854775807 as usize; b.cap = b.len; b.push_byte(1 as u8); return 0; }",
     "CsvBuf length exceeds supported i64 index range"),
    ("csv_push_raw_null_input",
     "module main; import csv; fn main() -> i64 { let mut b = csv_buf_new(); b.push_raw_field(0 as *u8, 1 as usize); return 0; }",
     "CsvBuf::push_raw_field received a null input pointer"),
    ("vec_initial_capacity_overflow",
     "module main; import vec; fn main() -> i64 { let v = vec_i64_new(2305843009213693952 as usize); return 0; }",
     "VecI64 allocation exceeds supported i64 index range"),
    ("json_length_exceeds_i64",
     "module main; import json; fn main() -> i64 { let mut b = json_buf_new(); b.len = 9223372036854775807 as usize; b.cap = b.len; b.push_byte(1 as u8); return 0; }",
     "JsonBuf length exceeds supported i64 index range"),
    ("strbuf_initial_capacity_exceeds_i64",
     "module main; import string; fn main() -> i64 { let b = strbuf_new(9223372036854775808 as usize); return 0; }",
     "StrBuf allocation exceeds supported i64 index range"),
]
for case_name, case_source, expected_message in overflow_cases:
    with tempfile.NamedTemporaryFile("w", suffix=".wr", delete=False) as tf:
        tf.write(case_source)
        case_path = tf.name
    try:
        case_results = {}
        for backend in (["x86_64", "c"] if platform.machine().lower() in ("x86_64", "amd64") else ["c"]):
            res = subprocess.run([WORST, "run", case_path, f"--backend={backend}"],
                                 capture_output=True, text=True, timeout=10)
            case_results[backend] = (res.stdout, res.returncode)
            if res.returncode != 0 and expected_message in res.stderr:
                ok(f"{case_name} [{backend}]")
            else:
                fail(f"{case_name} [{backend}]", f"rc={res.returncode} stderr={res.stderr}")
        if len(case_results) == 2 and case_results["x86_64"] != case_results["c"]:
            fail(f"{case_name} [differential]", f"x86_64={case_results['x86_64']!r} vs c={case_results['c']!r}")
    finally:
        os.unlink(case_path)

print("\n=== 6d. Runtime POSIX socket failure handling ===")
repo_root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
runtime_test_src = os.path.join(os.path.dirname(__file__), "runtime_net_sigpipe.c")
runtime_test_bin = os.path.join(tempfile.gettempdir(), "worst_runtime_net_sigpipe_test")
runtime_cc = os.environ.get("WORST_CC", "cc")
runtime_compile = subprocess.run(
    [runtime_cc, "-std=c11", "-Wall", "-Wextra", "-Werror",
     "-I", os.path.join(repo_root, "runtime"),
     runtime_test_src, os.path.join(repo_root, "runtime", "worst_rt.c"),
     "-pthread", "-lm", "-o", runtime_test_bin],
    capture_output=True, text=True, timeout=60)
if runtime_compile.returncode != 0:
    fail("runtime_net_sigpipe_compile", runtime_compile.stderr)
else:
    runtime_result = subprocess.run([runtime_test_bin], capture_output=True, text=True, timeout=5)
    if runtime_result.returncode == 0:
        ok("runtime_net_send_closed_peer_returns_error")
    elif runtime_result.returncode < 0:
        fail("runtime_net_send_closed_peer_returns_error",
             f"terminated by signal {-runtime_result.returncode}")
    else:
        fail("runtime_net_send_closed_peer_returns_error",
             f"rc={runtime_result.returncode} stderr={runtime_result.stderr}")
    try:
        os.unlink(runtime_test_bin)
    except OSError:
        pass

# Non-zero process status is part of backend conformance, not just stdout.
status_src = "module main; fn main() -> i64 { println_i64(42); return 7; }"
with tempfile.NamedTemporaryFile("w", suffix=".wr", delete=False) as tf:
    tf.write(status_src)
    status_path = tf.name
try:
    status_results = {}
    for backend in (["x86_64", "c"] if platform.machine().lower() in ("x86_64", "amd64") else ["c"]):
        res = subprocess.run([WORST, "run", status_path, f"--backend={backend}"],
                             capture_output=True, text=True, timeout=10)
        status_results[backend] = (res.stdout, res.returncode)
        if res.stdout == "42\n" and res.returncode == 7:
            ok(f"nonzero_exit_status [{backend}]")
        else:
            fail(f"nonzero_exit_status [{backend}]", f"stdout={res.stdout!r} rc={res.returncode}")
    if len(status_results) == 2 and status_results["x86_64"] != status_results["c"]:
        fail("nonzero_exit_status [differential]", f"x86_64={status_results['x86_64']!r} vs c={status_results['c']!r}")
finally:
    os.unlink(status_path)

print("\n=== 7. Adversarial & Fuzzing Tests (Crash Resistance) ===")
deep_expr = "module main;\nfn main() -> i64 {\n    let x: i64 = " + ("(" * 400) + "1" + (")" * 400) + ";\n    return x;\n}\n"
with tempfile.NamedTemporaryFile("w", suffix=".wr", delete=False) as tf:
    tf.write(deep_expr)
    deep_path = tf.name
try:
    res = subprocess.run([WORST, "check", deep_path], capture_output=True, text=True, timeout=10)
    if res.returncode < 0:
        fail("deep_nesting_400", f"crashed with signal {-res.returncode}")
    elif res.returncode == 0 or "maximum expression nesting depth exceeded" not in res.stderr:
        fail("deep_nesting_400", f"expected bounded-depth diagnostic, got rc={res.returncode} stderr={res.stderr.strip()}")
    else:
        ok("deep_nesting_400 (bounded-depth diagnostic, no stack overflow)")
finally:
    os.unlink(deep_path)

rng = random.Random(42)
corpus = [
    "module main; fn main() -> i64 { return 0; }",
    "struct A { x: i64 } enum B { X(i64), Y }",
    "fn f(a: &mut [4]i64) -> void { let p = &a[0]; }",
]
fuzz_crashes = 0
for i in range(300):
    base = list(rng.choice(corpus))
    for _ in range(rng.randint(1, 8)):
        pos = rng.randint(0, max(0, len(base) - 1))
        op = rng.choice(["ins", "del", "rep"])
        ch = rng.choice("abcdefghijklmnopqrstuvwxyz0123456789{}()[];:&*+-=<>\"'\\/\n\t ")
        if op == "ins":
            base.insert(pos, ch)
        elif op == "del" and base:
            base.pop(pos)
        elif base:
            base[pos] = ch
    with tempfile.NamedTemporaryFile("w", suffix=".wr", delete=False) as tf:
        tf.write("".join(base))
        fpath = tf.name
    try:
        res = subprocess.run([WORST, "check", fpath], capture_output=True, text=True, timeout=5)
        if res.returncode < 0:
            fuzz_crashes += 1
            fail(f"fuzz_{i}", f"crashed with signal {-res.returncode}")
    finally:
        os.unlink(fpath)
if fuzz_crashes == 0:
    ok("fuzz_300_mutated_inputs (0 crashes)")

# Mutation smoke tests that enter the code-generation path. Rejection is expected;
# a signal or timeout is a compiler failure. This is not coverage-guided fuzzing.
codegen_crashes = 0
codegen_attempts = 0
for i in range(80):
    base = list(rng.choice(corpus))
    for _ in range(rng.randint(1, 6)):
        pos = rng.randint(0, max(0, len(base) - 1))
        op = rng.choice(["ins", "del", "rep"])
        ch = rng.choice("abcdefghijklmnopqrstuvwxyz0123456789{}()[];:&*+-=<> ")
        if op == "ins":
            base.insert(pos, ch)
        elif op == "del" and base:
            base.pop(pos)
        elif base:
            base[pos] = ch
    with tempfile.NamedTemporaryFile("w", suffix=".wr", delete=False) as tf:
        tf.write("".join(base))
        fpath = tf.name
    out_path = fpath + ".out"
    try:
        codegen_attempts += 1
        try:
            res = subprocess.run([WORST, "build", fpath, "--backend=c", "-o", out_path],
                                 capture_output=True, text=True, errors="replace", timeout=5)
            if res.returncode < 0:
                codegen_crashes += 1
                fail(f"codegen_fuzz_{i}", f"compiler crashed with signal {-res.returncode}")
        except subprocess.TimeoutExpired:
            codegen_crashes += 1
            fail(f"codegen_fuzz_{i}", "compiler timed out")
    finally:
        os.unlink(fpath)
        if os.path.exists(out_path):
            os.unlink(out_path)
if codegen_crashes == 0:
    ok(f"codegen_fuzz_{codegen_attempts}_mutated_inputs (0 crashes/timeouts)")

print("\n=== 8. Toolchain CLI Tests ===")
for args in [["doctor"], ["target"], ["fmt", "tests/pass/01_hello_arith.wr"],
             ["lint", "tests/pass/02_structs_methods.wr"], ["doc", "tests/pass/02_structs_methods.wr"], ["ir", "tests/pass/01_hello_arith.wr"], ["profile", "tests/pass/01_hello_arith.wr"], ["pkg", "list"], ["pkg", "lock", os.path.join(tempfile.gettempdir(), "worst_test.lock")], ["build", "tests/pass/48_backend_integer_semantics.wr", "--backend=wasm", "-o", os.path.join(tempfile.gettempdir(), "worst_test.wat")], ["build", "tests/pass/48_backend_integer_semantics.wr", "--backend=arm64", "-o", os.path.join(tempfile.gettempdir(), "worst_test_arm64.s")]]:
    res = subprocess.run([WORST] + args, capture_output=True, text=True, timeout=10)
    if res.returncode == 0:
        ok(f"cli {' '.join(args[:2])}")
    else:
        fail(f"cli {' '.join(args[:2])}", res.stderr)

print("\n=== 8a. Experimental Backend Codegen Semantics ===")
backend_fixture = "tests/pass/48_backend_integer_semantics.wr"
for backend, suffix, expected in [
    ("wasm", "wat", ["i64.div_u", "i64.rem_u", "i64.shr_u", "i64.lt_u",
                     "i64.extend_i32_u", "(if (result i64)", "(if (i64.ne "]),
    ("arm64", "s", ["udiv x0", "msub x0", "lsr x0", "cset x0, lo",
                    "movz x0", "movk x0", "b.eq .Larm", "b.ne .Larm"]),
]:
    output = os.path.join(tempfile.gettempdir(), f"worst_backend_semantics.{suffix}")
    res = subprocess.run([WORST, "build", backend_fixture, f"--backend={backend}",
                          "-o", output], capture_output=True, text=True, timeout=10)
    if res.returncode != 0:
        fail(f"{backend} backend semantic codegen", res.stderr)
        continue
    try:
        with open(output, encoding="utf-8") as generated:
            code = generated.read()
        missing = [marker for marker in expected if marker not in code]
        if missing:
            fail(f"{backend} backend semantic codegen", f"missing markers: {missing}")
        else:
            ok(f"{backend} unsigned arithmetic/comparison and logical codegen")
    finally:
        if os.path.exists(output):
            os.unlink(output)


print("\n=== 8a.1 Experimental ARM64 Unsupported-Feature Guard ===")
arm64_unsupported_output = os.path.join(tempfile.gettempdir(), "worst_arm64_unsupported.s")
res = subprocess.run([WORST, "build", "tests/pass/04_enums_match.wr",
                      "--backend=arm64", "-o", arm64_unsupported_output],
                     capture_output=True, text=True, timeout=10)
if res.returncode != 0 and not os.path.exists(arm64_unsupported_output):
    ok("ARM64 rejects unsupported enum/match lowering without leaving assembly")
else:
    fail("ARM64 unsupported enum/match guard",
         f"returncode={res.returncode}, output_exists={os.path.exists(arm64_unsupported_output)}")
    if os.path.exists(arm64_unsupported_output):
        os.unlink(arm64_unsupported_output)

print("\\n=== 8a.2 Experimental WASM Unsupported-Feature Guard ===")
wasm_unsupported_output = os.path.join(tempfile.gettempdir(), "worst_wasm_unsupported.wat")
res = subprocess.run([WORST, "build", "tests/pass/04_enums_match.wr",
                      "--backend=wasm", "-o", wasm_unsupported_output],
                     capture_output=True, text=True, timeout=10)
if res.returncode != 0 and not os.path.exists(wasm_unsupported_output):
    ok("WASM rejects unsupported enum/match lowering without leaving WAT")
else:
    fail("WASM unsupported enum/match guard",
         f"returncode={res.returncode}, output_exists={os.path.exists(wasm_unsupported_output)}")
    if os.path.exists(wasm_unsupported_output):
        os.unlink(wasm_unsupported_output)

print("\n=== 8a.3 Experimental WASM Local-Name Collision Guard ===")
shadow_source = """module main;
fn main() -> i64 {
    let value: i64 = 1;
    {
        let value: i64 = 2;
    }
    return value;
}
"""
with tempfile.NamedTemporaryFile("w", suffix=".wr", delete=False) as tf:
    tf.write(shadow_source)
    shadow_path = tf.name
shadow_output = os.path.join(tempfile.gettempdir(), "worst_wasm_shadowed_local.wat")
try:
    if os.path.exists(shadow_output):
        os.unlink(shadow_output)
    res = subprocess.run([WORST, "build", shadow_path, "--backend=wasm",
                          "-o", shadow_output], capture_output=True, text=True, timeout=10)
    if res.returncode != 0 and not os.path.exists(shadow_output):
        ok("WASM rejects shadowed locals instead of aliasing distinct variables")
    else:
        fail("WASM shadowed-local guard",
             f"returncode={res.returncode}, output_exists={os.path.exists(shadow_output)}, stderr={res.stderr!r}")
finally:
    os.unlink(shadow_path)
    if os.path.exists(shadow_output):
        os.unlink(shadow_output)

print("\n=== 8a.4 Experimental WASM External-Call Guard ===")
extern_source = """module main;
extern "C" fn host_value(x: i64) -> i64;
fn main() -> i64 {
    return host_value(7);
}
"""
with tempfile.NamedTemporaryFile("w", suffix=".wr", delete=False) as tf:
    tf.write(extern_source)
    extern_path = tf.name
extern_output = os.path.join(tempfile.gettempdir(), "worst_wasm_extern_call.wat")
try:
    if os.path.exists(extern_output):
        os.unlink(extern_output)
    res = subprocess.run([WORST, "build", extern_path, "--backend=wasm",
                          "-o", extern_output], capture_output=True, text=True, timeout=10)
    if res.returncode != 0 and not os.path.exists(extern_output):
        ok("WASM rejects external calls without a declared runtime import")
    else:
        fail("WASM external-call guard",
             f"returncode={res.returncode}, output_exists={os.path.exists(extern_output)}, stderr={res.stderr!r}")
finally:
    os.unlink(extern_path)
    if os.path.exists(extern_output):
        os.unlink(extern_output)

print("\n=== 8b. Indentation Syntax Tooling Integration ===")
indent_fixture = "tests/pass/42_indentation_blocks.wr"
for args, marker in [
    (["check", indent_fixture], None),
    (["lint", indent_fixture], None),
    (["doc", indent_fixture], "# Module"),
    (["ir", indent_fixture], "fn"),
    (["fmt", indent_fixture], "{"),
]:
    res = subprocess.run([WORST] + args, capture_output=True, text=True, timeout=10)
    if res.returncode == 0 and (marker is None or marker in res.stdout):
        ok(f"indentation {args[0]}")
    else:
        fail(f"indentation {args[0]}",
             f"rc={res.returncode} marker={marker!r} stdout={res.stdout!r} stderr={res.stderr!r}")

# Exercise the same CLI paths with nested multiline block comments, including
# braces and indentation-looking syntax inside the comments.
decoy_fixture = "tests/pass/45_block_comment_header_decoy.wr"
decoy = subprocess.run([WORST, "check", decoy_fixture],
                       capture_output=True, text=True, timeout=10)
if decoy.returncode == 0:
    ok("brace syntax ignores indentation-like block-comment contents")
else:
    fail("brace syntax ignores indentation-like block-comment contents",
         f"rc={decoy.returncode} stdout={decoy.stdout!r} stderr={decoy.stderr!r}")


comment_fixture = "tests/pass/44_indentation_block_comments.wr"
for args, marker in [
    (["check", comment_fixture], None),
    (["lint", comment_fixture], None),
    (["doc", comment_fixture], "# Module"),
    (["ir", comment_fixture], "fn"),
    (["fmt", comment_fixture], "{"),
]:
    res = subprocess.run([WORST] + args, capture_output=True, text=True, timeout=10)
    if res.returncode == 0 and (marker is None or marker in res.stdout):
        ok(f"indentation block-comments {args[0]}")
    else:
        fail(f"indentation block-comments {args[0]}",
             f"rc={res.returncode} marker={marker!r} stdout={res.stdout!r} stderr={res.stderr!r}")

prefix_comment_fixture = "tests/pass/46_indentation_comment_prefix.wr"
for args, marker in [
    (["check", prefix_comment_fixture], None),
    (["fmt", prefix_comment_fixture], "{"),
]:
    res = subprocess.run([WORST] + args, capture_output=True, text=True, timeout=10)
    if res.returncode == 0 and (marker is None or marker in res.stdout):
        ok(f"indentation block-comment prefixes {args[0]}")
    else:
        fail(f"indentation block-comment prefixes {args[0]}",
             f"rc={res.returncode} marker={marker!r} stdout={res.stdout!r} stderr={res.stderr!r}")

# CRLF files must preserve line boundaries through indentation normalization.
crlf_source = "module main;\r\nfn main() -> i64:\r\n    return 0\r\n"
with tempfile.NamedTemporaryFile("w", suffix=".wr", delete=False, newline="") as tf:
    tf.write(crlf_source)
    crlf_path = tf.name
try:
    crlf_result = subprocess.run([WORST, "check", crlf_path],
                                 capture_output=True, text=True, timeout=10)
    if crlf_result.returncode == 0:
        ok("indentation blocks accept CRLF source")
    else:
        fail("indentation blocks accept CRLF source",
             f"rc={crlf_result.returncode} stderr={crlf_result.stderr!r}")
finally:
    os.unlink(crlf_path)


invalid_doc = subprocess.run([WORST, "doc", "tests/fail/31_indentation_empty_block_dedent.wr"],
                             capture_output=True, text=True, timeout=10)
if invalid_doc.returncode != 0 and "expected an indented block body" in invalid_doc.stderr:
    ok("doc rejects invalid indentation source")
else:
    fail("doc rejects invalid indentation source",
         f"rc={invalid_doc.returncode} stdout={invalid_doc.stdout!r} stderr={invalid_doc.stderr!r}")


invalid_comment = "tests/fail/32_indentation_unterminated_block_comment.wr"
for command in ("check", "fmt", "doc"):
    res = subprocess.run([WORST, command, invalid_comment],
                         capture_output=True, text=True, timeout=10)
    if res.returncode != 0 and "unterminated block comment" in res.stderr:
        ok(f"{command} rejects unterminated indentation block comment")
    else:
        fail(f"{command} rejects unterminated indentation block comment",
             f"rc={res.returncode} stdout={res.stdout!r} stderr={res.stderr!r}")


print("\n=== 9. Security Regression Tests ===")
marker = os.path.join(tempfile.gettempdir(), "worst_cmd_inj_marker")
if os.path.exists(marker):
    os.unlink(marker)
mal_out = os.path.join(tempfile.gettempdir(), f"w'; touch {marker}; #")
subprocess.run([WORST, "build", "tests/pass/01_hello_arith.wr", "-o", mal_out],
               capture_output=True, text=True, timeout=10)
if os.path.exists(mal_out):
    os.unlink(mal_out)
if os.path.exists(marker):
    os.unlink(marker)
    fail("cmd_injection_output_path", "shell command was executed via -o")
else:
    ok("cmd_injection_output_path (blocked)")

res_trav = subprocess.run([WORST, "new", "../worst_escape_test"],
                          capture_output=True, text=True, timeout=10)
if res_trav.returncode != 0 and "invalid project name" in res_trav.stderr:
    ok("path_traversal_new_rejected")
else:
    fail("path_traversal_new_rejected", f"rc={res_trav.returncode} stderr={res_trav.stderr}")

res_clean = subprocess.run([WORST, "clean"], capture_output=True, text=True, timeout=10)
if res_clean.returncode == 0:
    ok("cli clean")
else:
    fail("cli clean", res_clean.stderr)


print("\n=== 10. Self-Hosting Bootstrap Tests ===")
import platform
boot_backends = ["x86_64", "c"] if platform.machine().lower() in ("x86_64", "amd64") else ["c"]
for bfile, expected in [("bootstrap/lexer.wr", "5"), ("bootstrap/parser.wr", "34"), ("bootstrap/codegen.wr", "34")]:
    for backend in boot_backends:
        res = subprocess.run([WORST, "run", bfile, f"--backend={backend}"],
                             capture_output=True, text=True, timeout=15)
        if res.returncode == 0 and res.stdout.strip() == expected:
            ok(f"{bfile} [{backend}] -> {expected}")
        else:
            fail(f"{bfile} [{backend}]", f"rc={res.returncode} out={res.stdout!r} err={res.stderr}")


print("\n=== 11. Minimal LSP Server Smoke Test ===")
import json
def lsp_frame(obj):
    raw = json.dumps(obj).encode("utf-8")
    return f"Content-Length: {len(raw)}\r\n\r\n".encode("ascii") + raw

def lsp_recv(stream):
    hdrs = {}
    while True:
        ln = stream.readline()
        if not ln: return None
        txt = ln.decode("ascii", errors="replace").strip()
        if not txt: break
        if ":" in txt:
            k, v = txt.split(":", 1)
            hdrs[k.strip().lower()] = v.strip()
    n = int(hdrs.get("content-length", "0"))
    if n <= 0: return None
    return json.loads(stream.read(n).decode("utf-8"))

proc = subprocess.Popen([WORST, "lsp"], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
try:
    proc.stdin.write(lsp_frame({"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {}}))
    proc.stdin.write(lsp_frame({"jsonrpc": "2.0", "method": "textDocument/didOpen", "params": {
        "textDocument": {"uri": "file:///test.wr", "text": "module main;\nfn main() -> i64 {\n  let x: i64 = 1;\n  let y: i64 = helper();\n  x = 2;\n  return y;\n}"}
    }}))
    proc.stdin.write(lsp_frame({"jsonrpc": "2.0", "method": "textDocument/didOpen", "params": {
        "textDocument": {"uri": "file:///lib.wr", "text": "fn helper() -> i64 { return 7; }\nfn other() -> i64 { return x; }"}
    }}))
    proc.stdin.write(lsp_frame({"jsonrpc": "2.0", "id": 2, "method": "textDocument/completion", "params": {}}))
    proc.stdin.write(lsp_frame({"jsonrpc": "2.0", "id": 4, "method": "textDocument/documentSymbol", "params": {"textDocument": {"uri": "file:///test.wr"}}}))
    proc.stdin.write(lsp_frame({"jsonrpc": "2.0", "id": 5, "method": "textDocument/hover", "params": {"textDocument": {"uri": "file:///test.wr"}, "position": {"line": 1, "character": 4}}}))
    proc.stdin.write(lsp_frame({"jsonrpc": "2.0", "id": 6, "method": "textDocument/definition", "params": {"textDocument": {"uri": "file:///test.wr"}, "position": {"line": 1, "character": 4}}}))
    proc.stdin.write(lsp_frame({"jsonrpc": "2.0", "id": 7, "method": "textDocument/references", "params": {"textDocument": {"uri": "file:///test.wr"}, "position": {"line": 2, "character": 6}}}))
    proc.stdin.write(lsp_frame({"jsonrpc": "2.0", "id": 8, "method": "textDocument/rename", "params": {"textDocument": {"uri": "file:///test.wr"}, "position": {"line": 2, "character": 6}, "newName": "val"}}))
    proc.stdin.write(lsp_frame({"jsonrpc": "2.0", "id": 9, "method": "textDocument/definition", "params": {"textDocument": {"uri": "file:///test.wr"}, "position": {"line": 3, "character": 18}}}))
    proc.stdin.write(lsp_frame({"jsonrpc": "2.0", "id": 3, "method": "shutdown", "params": {}}))
    proc.stdin.write(lsp_frame({"jsonrpc": "2.0", "method": "exit", "params": {}}))
    proc.stdin.flush()
    m_init = lsp_recv(proc.stdout)
    m_diag = lsp_recv(proc.stdout)
    m_diag2 = lsp_recv(proc.stdout)
    m_comp = lsp_recv(proc.stdout)
    m_syms = lsp_recv(proc.stdout)
    m_hov  = lsp_recv(proc.stdout)
    m_def  = lsp_recv(proc.stdout)
    m_refs = lsp_recv(proc.stdout)
    m_ren  = lsp_recv(proc.stdout)
    m_cross_def = lsp_recv(proc.stdout)
    m_shut = lsp_recv(proc.stdout)
    proc.wait(timeout=10)
    diags = (m_diag or {}).get("params", {}).get("diagnostics", [])
    comp_labels = {it["label"] for it in (m_comp or {}).get("result", {}).get("items", [])}
    sym_names = {it["name"] for it in (m_syms or {}).get("result", [])}
    hov_ok = "fn main" in ((m_hov or {}).get("result") or {}).get("contents", {}).get("value", "")
    def_ok = ((m_def or {}).get("result") or {}).get("range", {}).get("start", {}).get("line") == 1
    refs = (m_refs or {}).get("result") or []
    refs_n = len(refs)
    ren_changes = ((m_ren or {}).get("result") or {}).get("changes", {})
    ren_n = sum(len(edits) for edits in ren_changes.values())
    cross_def_ok = ((m_cross_def or {}).get("result") or {}).get("uri") == "file:///lib.wr"
    if m_init and m_init.get("id") == 1 and len(diags) >= 1 and m_diag2 and "tensor" in comp_labels and "main" in sym_names and hov_ok and def_ok and refs_n == 3 and ren_n == 3 and len(ren_changes) == 2 and cross_def_ok and m_shut and m_shut.get("id") == 3 and proc.returncode == 0:
        ok("lsp multi-document diagnostics + cross-file definition/references/rename")
    else:
        fail("lsp stdio round-trip", f"diags={diags} rc={proc.returncode}")
finally:
    if proc.poll() is None:
        proc.kill()

print("\n=== 12. SSA Constant-Folding Overflow Safety ===")
overflow_ir_cases = [
    ("ir_add_signed_overflow", "9223372036854775807 + 1", "add"),
    ("ir_sub_signed_overflow", "0 - 9223372036854775807 - 2", "sub"),
    ("ir_mul_signed_overflow", "9223372036854775807 * 2", "mul"),
    ("ir_div_min_by_negative_one", "(0 - 9223372036854775807 - 1) / (0 - 2 + 1)", "sdiv"),
    ("ir_mod_min_by_negative_one", "(0 - 9223372036854775807 - 1) % (0 - 2 + 1)", "srem"),
]
for label, expression, expected_op in overflow_ir_cases:
    source = f"module main; fn main() -> i64 {{ return {expression}; }}"
    with tempfile.NamedTemporaryFile("w", suffix=".wr", delete=False) as tf:
        tf.write(source)
        ir_path = tf.name
    try:
        res = subprocess.run([WORST, "ir", ir_path], capture_output=True, text=True, timeout=10)
        if res.returncode == 0 and expected_op in res.stdout:
            ok(label)
        else:
            fail(label, f"rc={res.returncode} expected IR op {expected_op!r}; stdout={res.stdout!r}; stderr={res.stderr!r}")
    finally:
        os.unlink(ir_path)


print("\n=== 13. Nested-loop LICM preheader regression ===")
nested_loop_source = """module main;
fn main() -> i64 {
    let mut i: i64 = 0;
    while i < 2 {
        while i < 1 {
            let inner: i64 = 9;
            println_i64(inner);
            i = i + 1;
        }
    }
    return 0;
}
"""
with tempfile.NamedTemporaryFile("w", suffix=".wr", delete=False) as tf:
    tf.write(nested_loop_source)
    nested_loop_path = tf.name
try:
    res = subprocess.run([WORST, "ir", nested_loop_path],
                         capture_output=True, text=True, timeout=10)
    blocks = {}
    current = None
    for line in res.stdout.splitlines():
        match = re.match(r"\s*bb(\d+):", line)
        if match:
            current = int(match.group(1))
            blocks[current] = []
        elif current is not None:
            blocks[current].append(line)
    inner_preheader_has_const = any("const 9" in line for line in blocks.get(2, []))
    outer_exit_has_const = any("const 9" in line for line in blocks.get(3, []))
    if res.returncode == 0 and inner_preheader_has_const and not outer_exit_has_const:
        ok("nested_loop_licm_uses_actual_preheader")
    else:
        fail("nested_loop_licm_uses_actual_preheader",
             f"rc={res.returncode} bb2={blocks.get(2)} bb3={blocks.get(3)} stderr={res.stderr!r}")
finally:
    os.unlink(nested_loop_path)

print("\n=== 14. SSA diamond PHI incoming-value regression ===")
ssa_diamond_source = """module main;
fn main() -> i64 {
    let mut value: i64 = 1;
    if 1 == 1 {
        value = 2;
    } else {
        value = 3;
    }
    return value;
}
"""
with tempfile.NamedTemporaryFile("w", suffix=".wr", delete=False) as tf:
    tf.write(ssa_diamond_source)
    ssa_diamond_path = tf.name
try:
    res = subprocess.run([WORST, "ir", ssa_diamond_path],
                         capture_output=True, text=True, timeout=10)
    phi_line = next((line for line in res.stdout.splitlines()
                     if " = phi @value." in line), "")
    incoming = re.findall(r"\[bb\d+:%v\d+\]", phi_line)
    if res.returncode == 0 and len(incoming) == 2:
        ok("ssa_diamond_phi_has_one_value_per_predecessor")
    else:
        fail("ssa_diamond_phi_has_one_value_per_predecessor",
             f"rc={res.returncode} phi={phi_line!r} stderr={res.stderr!r}")
finally:
    os.unlink(ssa_diamond_path)


print("\n=== 15. SSA loop-carried PHI regression ===")
ssa_loop_source = """module main;
fn main() -> i64 {
    let mut i: i64 = 0;
    while i < 3 {
        i = i + 1;
    }
    return i;
}
"""
with tempfile.NamedTemporaryFile("w", suffix=".wr", delete=False) as tf:
    tf.write(ssa_loop_source)
    ssa_loop_path = tf.name
try:
    res = subprocess.run([WORST, "ir", ssa_loop_path],
                         capture_output=True, text=True, timeout=10)
    phi_line = next((line for line in res.stdout.splitlines()
                     if " = phi @i." in line), "")
    incoming = re.findall(r"\[bb\d+:%v\d+\]", phi_line)
    if res.returncode == 0 and len(incoming) == 2:
        ok("ssa_loop_phi_has_preheader_and_backedge_values")
    else:
        fail("ssa_loop_phi_has_preheader_and_backedge_values",
             f"rc={res.returncode} phi={phi_line!r} stdout={res.stdout!r} stderr={res.stderr!r}")
finally:
    os.unlink(ssa_loop_path)


print("\n=== 16. SSA nested-loop iterated-frontier regression ===")
ssa_nested_source = """module main;
fn main() -> i64 {
    let mut x: i64 = 0;
    let mut i: i64 = 0;
    while i < 2 {
        let mut j: i64 = 0;
        while j < 2 {
            if j == 1 {
                x = x + 1;
            } else {
                x = x + 2;
            }
            j = j + 1;
        }
        i = i + 1;
    }
    return x;
}
"""
with tempfile.NamedTemporaryFile("w", suffix=".wr", delete=False) as tf:
    tf.write(ssa_nested_source)
    ssa_nested_path = tf.name
try:
    res = subprocess.run([WORST, "ir", ssa_nested_path],
                         capture_output=True, text=True, timeout=10)
    phi_lines = [line for line in res.stdout.splitlines()
                 if " = phi @x." in line]
    complete_phis = [line for line in phi_lines
                     if "undef" not in line and len(re.findall(r"\[bb\d+:%v\d+\]", line)) >= 2]
    if (res.returncode == 0 and res.stdout.splitlines() and
            "verify=ok" in res.stdout.splitlines()[0] and
            "alloc=ok" in res.stdout.splitlines()[0] and
            len(phi_lines) >= 2 and complete_phis):
        ok("ssa_nested_loop_places_iterated_frontier_phis")
    else:
        fail("ssa_nested_loop_places_iterated_frontier_phis",
             f"rc={res.returncode} phis={phi_lines!r} stdout={res.stdout!r} stderr={res.stderr!r}")
finally:
    os.unlink(ssa_nested_path)


print("\n=== 17. SSA CFG larger than 64 blocks ===")
ssa_large_source = "module main;\nfn main() -> i64 {\n    let mut x: i64 = 0;\n"
for _ in range(300):
    ssa_large_source += "    if 1 == 1 { x = x + 1; }\n"
ssa_large_source += "    return x;\n}\n"
with tempfile.NamedTemporaryFile("w", suffix=".wr", delete=False) as tf:
    tf.write(ssa_large_source)
    ssa_large_path = tf.name
try:
    res = subprocess.run([WORST, "ir", ssa_large_path],
                         capture_output=True, text=True, timeout=15)
    header = res.stdout.splitlines()[0] if res.stdout.splitlines() else ""
    block_match = re.search(r"blocks=(\d+)", header)
    phi_match = re.search(r"phis=(\d+)", header)
    block_count = int(block_match.group(1)) if block_match else 0
    phi_count = int(phi_match.group(1)) if phi_match else 0
    phi_lines = [line for line in res.stdout.splitlines() if " = phi @x." in line]
    if (res.returncode == 0 and "verify=ok" in header and
            "alloc=ok" in header and block_count > 64 and phi_count >= 300 and
            len(phi_lines) >= 300 and all("undef" not in line for line in phi_lines)):
        ok("ssa_deep_cfg_iterative_ssa_renaming")
    else:
        fail("ssa_deep_cfg_iterative_ssa_renaming",
             f"rc={res.returncode} blocks={block_count} phis={phi_count} "
             f"phi_lines={len(phi_lines)} stderr={res.stderr!r}")
finally:
    os.unlink(ssa_large_path)


print("\n=== 18. SSA with more than 64 distinct variables ===")
ssa_many_vars = ["module main;", "fn main() -> i64 {"]
for n in range(70):
    ssa_many_vars.append(f"    let mut v{n}: i64 = 0;")
for n in range(70):
    ssa_many_vars.append(f"    if 1 == 1 {{ v{n} = v{n} + 1; }}")
ssa_many_vars.append("    return " + " + ".join(f"v{n}" for n in range(70)) + ";")
ssa_many_vars.append("}")
with tempfile.NamedTemporaryFile("w", suffix=".wr", delete=False) as tf:
    tf.write("\n".join(ssa_many_vars) + "\n")
    ssa_many_vars_path = tf.name
try:
    res = subprocess.run([WORST, "ir", ssa_many_vars_path],
                         capture_output=True, text=True, timeout=15)
    header = res.stdout.splitlines()[0] if res.stdout.splitlines() else ""
    phi_match = re.search(r"phis=(\d+)", header)
    phi_count = int(phi_match.group(1)) if phi_match else 0
    phi_lines = [line for line in res.stdout.splitlines() if " = phi @v" in line]
    if (res.returncode == 0 and "verify=ok" in header and
            "alloc=ok" in header and phi_count >= 70 and len(phi_lines) >= 70 and
            all("undef" not in line for line in phi_lines)):
        ok("ssa_more_than_64_distinct_variables")
    else:
        fail("ssa_more_than_64_distinct_variables",
             f"rc={res.returncode} phis={phi_count} phi_lines={len(phi_lines)} "
             f"stderr={res.stderr!r}")
finally:
    os.unlink(ssa_many_vars_path)




print("\n=== 19. IR preserves all call arguments beyond eight ===")
ssa_call_source = """module main;
fn sum9(a: i64, b: i64, c: i64, d: i64, e: i64, f: i64, g: i64, h: i64, i: i64) -> i64 {
    return a + b + c + d + e + f + g + h + i;
}
fn main() -> i64 {
    return sum9(1, 2, 3, 4, 5, 6, 7, 8, 9);
}
"""
with tempfile.NamedTemporaryFile("w", suffix=".wr", delete=False) as tf:
    tf.write(ssa_call_source)
    ssa_call_path = tf.name
try:
    res = subprocess.run([WORST, "ir", ssa_call_path],
                         capture_output=True, text=True, timeout=10)
    call_match = re.search(r"call @sum9\(([^)]*)\)", res.stdout)
    call_args = [arg.strip() for arg in call_match.group(1).split(",")] if call_match else []
    header = next((line for line in res.stdout.splitlines() if "fn @main" in line), "")
    if res.returncode == 0 and len(call_args) == 9 and "verify=ok" in header and "alloc=ok" in header:
        ok("ir_call_preserves_more_than_eight_arguments")
    else:
        fail("ir_call_preserves_more_than_eight_arguments",
             f"rc={res.returncode} args={call_args!r} stdout={res.stdout!r} stderr={res.stderr!r}")
finally:
    os.unlink(ssa_call_path)


print("\n=== 20. IR does not add branches after returns ===")
ssa_return_source = """module main;
fn main() -> i64 {
    let mut value: i64 = 0;
    if 1 == 1 {
        return 7;
    } else {
        value = 2;
    }
    return value;
}
"""
with tempfile.NamedTemporaryFile("w", suffix=".wr", delete=False) as tf:
    tf.write(ssa_return_source)
    ssa_return_path = tf.name
try:
    res = subprocess.run([WORST, "ir", ssa_return_path],
                         capture_output=True, text=True, timeout=10)
    blocks = re.split(r"(?m)^  bb\d+:.*$", res.stdout)
    terminator_ok = True
    for block in blocks[1:]:
        instructions = [line.strip() for line in block.splitlines() if line.startswith("    ")]
        for index, instruction in enumerate(instructions):
            if instruction.startswith("ret ") and index != len(instructions) - 1:
                terminator_ok = False
    header = res.stdout.splitlines()[0] if res.stdout.splitlines() else ""
    if res.returncode == 0 and terminator_ok and "verify=ok" in header and "alloc=ok" in header:
        ok("ir_return_remains_block_terminator")
    else:
        fail("ir_return_remains_block_terminator",
             f"rc={res.returncode} terminator_ok={terminator_ok} stdout={res.stdout!r} stderr={res.stderr!r}")
finally:
    os.unlink(ssa_return_path)



print("\n=== 21. Full arithmetic fixture lowers loops and short-circuit logic ===")
res = subprocess.run([WORST, "ir", "tests/pass/01_hello_arith.wr"],
                     capture_output=True, text=True, timeout=15)
fn_headers = [line for line in res.stdout.splitlines() if line.startswith("fn @")]
if (res.returncode == 0 and fn_headers and
        all("verify=ok" in line and "alloc=ok" in line for line in fn_headers) and
        " = phi @?" in res.stdout and " = fconst 0x" in res.stdout):
    ok("ir_arithmetic_fixture_has_verified_loop_and_short_circuit_ssa")
else:
    fail("ir_arithmetic_fixture_has_verified_loop_and_short_circuit_ssa",
         f"rc={res.returncode} headers={fn_headers!r} stdout={res.stdout!r} stderr={res.stderr!r}")



print("\n=== 22. Production C backend executes verified SSA functions ===")
ssa_c_source = """module main;
fn choose(x: i64) -> i64 {
    let mut value: i64 = 1;
    if x > 0 {
        value = 2;
    } else {
        value = 3;
    }
    return value;
}
fn sum_to(n: i64) -> i64 {
    let mut sum: i64 = 0;
    for i in 0..n {
        sum += i;
    }
    return sum;
}
fn sum6(a: i64, b: i64, c: i64, d: i64, e: i64, f: i64) -> i64 {
    return a + b + c + d + e + f;
}
fn choose_bool(flag: bool) -> i64 {
    if flag {
        return 7;
    }
    return 8;
}
fn main() -> i64 {
    let a: i64 = sum_to(5);
    let b: i64 = choose(1);
    let c: i64 = sum6(1, 2, 3, 4, 5, 6);
    let d: i64 = choose_bool(true);
    if a == 10 && b == 2 && c == 21 && d == 7 {
        return 0;
    }
    return 1;
}
"""
with tempfile.TemporaryDirectory() as td:
    src_path = os.path.join(td, "ssa_backend.wr")
    c_bin = os.path.join(td, "ssa_backend_c")
    x86_bin = os.path.join(td, "ssa_backend_x86")
    with open(src_path, "w") as sf:
        sf.write(ssa_c_source)
    strict_env = os.environ.copy()
    strict_env["WORST_SSA_C_REQUIRED"] = "1"
    c_build = subprocess.run([WORST, "build", src_path, "--backend=c", "-o", c_bin],
                             capture_output=True, text=True, timeout=20, env=strict_env)
    if c_build.returncode == 0:
        c_run = subprocess.run([c_bin], capture_output=True, text=True, timeout=10)
    else:
        c_run = None
    is_x86_host = os.uname().machine.lower() in ("x86_64", "amd64")
    x_build = None
    x_run = None
    if is_x86_host:
        x86_env = os.environ.copy()
        x86_env["WORST_SSA_X86_REQUIRED"] = "1"
        x86_env["WORST_SSA_X86_REQUIRE_SPILL"] = "sum6"
        x_build = subprocess.run([WORST, "build", src_path, "--backend=x86_64", "-o", x86_bin],
                                 capture_output=True, text=True, timeout=20, env=x86_env)
        if x_build.returncode == 0:
            x_run = subprocess.run([x86_bin], capture_output=True, text=True, timeout=10)
    x86_ok = (not is_x86_host) or (x_run is not None and x_run.returncode == 0)
    if c_run is not None and c_run.returncode == 0 and x86_ok:
        ok("production_c_backend_executes_ssa_control_flow_and_matches_x86_when_available")
    else:
        fail("production_c_backend_executes_ssa_control_flow_and_matches_x86_when_available",
             f"c_build={c_build.returncode} c_stdout={c_build.stdout!r} c_stderr={c_build.stderr!r} "
             f"c_run={getattr(c_run, 'returncode', None)} "
             f"x_build={getattr(x_build, 'returncode', None)} "
             f"x_stdout={getattr(x_build, 'stdout', None)!r} "
             f"x_stderr={getattr(x_build, 'stderr', None)!r} "
             f"x_run={getattr(x_run, 'returncode', None)}")


print("\n=== 23. Generated SSA control-flow differential matrix ===")
ssa_cases = [
    (0, 0, 1), (1, 1, 2), (2, 4, 3), (3, 7, 1),
    (4, 9, 4), (5, 3, 5), (6, 8, 2), (7, 6, 3),
    (8, 2, 6), (9, 5, 4), (10, 10, 2), (11, 11, 5),
]
ssa_functions = []
ssa_expected = 0
for case_id, seed, factor in ssa_cases:
    n = (case_id % 7) + 3
    acc = seed
    for i in range(n):
        if (i + seed) % 3 == 0:
            acc += i * factor
        else:
            acc -= i
    ssa_expected += acc
    ssa_functions.append(f"""
fn calc_{case_id}(n: i64) -> i64 {{
    let mut acc: i64 = {seed};
    for i in 0..n {{
        if (i + {seed}) % 3 == 0 {{
            acc += i * {factor};
        }} else {{
            acc -= i;
        }}
    }}
    return acc;
}}
""")
ssa_main_calls = "\n".join(
    f"    total += calc_{case_id}({(case_id % 7) + 3});"
    for case_id, _, _ in ssa_cases
)
ssa_diff_source = "module main;\n" + "\n".join(ssa_functions) + f"""
fn main() -> i64 {{
    let mut total: i64 = 0;
{ssa_main_calls}
    if total == {ssa_expected} {{
        return 0;
    }}
    return 1;
}}
"""
with tempfile.TemporaryDirectory() as td:
    src_path = os.path.join(td, "ssa_differential.wr")
    c_bin = os.path.join(td, "ssa_differential_c")
    x_bin = os.path.join(td, "ssa_differential_x86")
    with open(src_path, "w") as sf:
        sf.write(ssa_diff_source)
    c_env = os.environ.copy()
    c_env["WORST_SSA_C_REQUIRED"] = "1"
    c_build = subprocess.run([WORST, "build", src_path, "--backend=c", "-o", c_bin],
                             capture_output=True, text=True, timeout=30, env=c_env)
    c_run = (subprocess.run([c_bin], capture_output=True, text=True, timeout=10)
             if c_build.returncode == 0 else None)
    is_x86_host = os.uname().machine.lower() in ("x86_64", "amd64")
    x_build = x_run = None
    if is_x86_host:
        x_env = os.environ.copy()
        x_env["WORST_SSA_X86_REQUIRED"] = "1"
        x_build = subprocess.run([WORST, "build", src_path, "--backend=x86_64", "-o", x_bin],
                                 capture_output=True, text=True, timeout=30, env=x_env)
        x_run = (subprocess.run([x_bin], capture_output=True, text=True, timeout=10)
                 if x_build.returncode == 0 else None)
    passed_diff = (c_run is not None and c_run.returncode == 0 and
                   (not is_x86_host or (x_run is not None and x_run.returncode == 0)))
    if passed_diff:
        ok("generated_ssa_control_flow_matches_reference_on_c_and_x86_64")
    else:
        fail("generated_ssa_control_flow_matches_reference_on_c_and_x86_64",
             f"expected={ssa_expected} c_build={c_build.returncode} "
             f"c_stdout={c_build.stdout!r} c_stderr={c_build.stderr!r} "
             f"c_run={getattr(c_run, 'returncode', None)} "
             f"x_build={getattr(x_build, 'returncode', None)} "
             f"x_stdout={getattr(x_build, 'stdout', None)!r} "
             f"x_stderr={getattr(x_build, 'stderr', None)!r} "
             f"x_run={getattr(x_run, 'returncode', None)}")


print("\n=== 24. f64 SSA boundary and C AST fallback ===")
f64_source = """module main;
fn twice(x: f64) -> f64 {
    return x * 2.0;
}
fn offset(x: f64) -> f64 {
    if x > 0.0 {
        return x + 0.25;
    }
    return x - 0.25;
}
fn main() -> i64 {
    let a: f64 = twice(1.25);
    let b: f64 = offset(a);
    if b == 2.75 {
        return 0;
    }
    return 1;
}
"""
with tempfile.TemporaryDirectory() as td:
    src_path = os.path.join(td, "f64_fallback.wr")
    c_bin = os.path.join(td, "f64_fallback_c")
    with open(src_path, "w") as sf:
        sf.write(f64_source)
    c_build = subprocess.run([WORST, "build", src_path, "--backend=c", "-o", c_bin],
                             capture_output=True, text=True, timeout=30)
    c_run = (subprocess.run([c_bin], capture_output=True, text=True, timeout=10)
             if c_build.returncode == 0 else None)
    c_strict_env = os.environ.copy()
    c_strict_env["WORST_SSA_C_REQUIRED"] = "1"
    c_strict = subprocess.run([WORST, "build", src_path, "--backend=c",
                                "-o", os.path.join(td, "f64_strict_c")],
                               capture_output=True, text=True, timeout=30,
                               env=c_strict_env)
    x_strict_env = os.environ.copy()
    x_strict_env["WORST_SSA_X86_REQUIRED"] = "1"
    x_strict = subprocess.run([WORST, "build", src_path, "--backend=x86_64",
                               "-o", os.path.join(td, "f64_strict_x86")],
                              capture_output=True, text=True, timeout=30,
                              env=x_strict_env)
    if (c_run is not None and c_run.returncode == 0 and
            c_strict.returncode != 0 and x_strict.returncode != 0):
        ok("f64_c_ast_fallback_executes_and_both_strict_ssa_modes_reject_unsupported_functions")
    else:
        fail("f64_c_ast_fallback_executes_and_both_strict_ssa_modes_reject_unsupported_functions",
             f"c_build={c_build.returncode} c_stderr={c_build.stderr!r} "
             f"c_run={getattr(c_run, 'returncode', None)} "
             f"c_strict={c_strict.returncode} x_strict={x_strict.returncode}")

print(f"\nSUMMARY: {passed} passed, {failed} failed")
sys.exit(0 if failed == 0 else 1)
