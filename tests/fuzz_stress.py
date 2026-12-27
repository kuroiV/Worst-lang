#!/usr/bin/env python3
"""Deterministic mutation smoke-fuzzer for WORST compiler frontends/backends.

This is crash-finding infrastructure, not a coverage-guided fuzzer or a proof
of correctness. Rejected source programs are expected; crashes, sanitizer
reports, and timeouts are failures and are preserved for triage.
"""
import argparse
import glob
import platform
import random
import subprocess
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
WORST = str(ROOT / "worst")
ALPHABET = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_{}()[];,:.&*+-=<>!|%^~ \"'\n\t"


def mutate(source, rng):
    chars = list(source)
    if not chars:
        chars = list("module main; fn main() -> i64 { return 0; }")
    operations = rng.randint(1, min(24, max(1, len(chars) // 12 + 1)))
    for _ in range(operations):
        operation = rng.choice(("insert", "delete", "replace", "duplicate"))
        pos = rng.randrange(len(chars) + 1)
        if operation == "insert":
            chars.insert(pos, rng.choice(ALPHABET))
        elif operation == "delete" and chars:
            if pos == len(chars):
                pos -= 1
            chars.pop(pos)
        elif operation == "replace" and chars:
            if pos == len(chars):
                pos -= 1
            chars[pos] = rng.choice(ALPHABET)
        elif operation == "duplicate" and chars:
            if pos == len(chars):
                pos -= 1
            chars[pos:pos] = chars[pos:pos + 1]
    return "".join(chars)


def sanitizer_report(stderr):
    return ("ERROR: AddressSanitizer" in stderr or
            "runtime error:" in stderr or
            "UndefinedBehaviorSanitizer" in stderr)


def preserve_failure(out_dir, iteration, source, command, result, reason):
    out_dir.mkdir(parents=True, exist_ok=True)
    stem = f"crash-{iteration:09d}"
    (out_dir / f"{stem}.wr").write_text(source, encoding="utf-8")
    (out_dir / f"{stem}.txt").write_text(
        f"reason: {reason}\ncommand: {command!r}\n"
        f"returncode: {getattr(result, 'returncode', None)}\n"
        f"stdout:\n{getattr(result, 'stdout', '')}\n"
        f"stderr:\n{getattr(result, 'stderr', '')}\n",
        encoding="utf-8",
    )


def run_one(command, timeout):
    try:
        result = subprocess.run(
            command, cwd=ROOT, capture_output=True, text=True,
            errors="replace", timeout=timeout,
        )
        if result.returncode < 0:
            return result, f"terminated by signal {-result.returncode}"
        if sanitizer_report(result.stderr):
            return result, "sanitizer diagnostic"
        return result, None
    except subprocess.TimeoutExpired as exc:
        class TimeoutResult:
            returncode = None
            stdout = exc.stdout or ""
            stderr = exc.stderr or ""
        return TimeoutResult(), f"timeout after {timeout}s"


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--duration-seconds", type=int, default=60)
    parser.add_argument("--seed", type=int, default=20261227)
    parser.add_argument("--timeout-seconds", type=float, default=4.0)
    parser.add_argument("--build-every", type=int, default=8)
    parser.add_argument("--artifact-dir", default="fuzz-artifacts")
    args = parser.parse_args()

    if args.duration_seconds <= 0 or args.timeout_seconds <= 0 or args.build_every <= 0:
        parser.error("duration, timeout, and build interval must be positive")

    # Seed mutations from conformance tests plus real library and bootstrap
    # modules so parser/sema fuzzing reaches larger, production-shaped inputs.
    corpus_paths = sorted(glob.glob(str(ROOT / "tests" / "pass" / "*.wr")))
    corpus_paths += sorted(glob.glob(str(ROOT / "tests" / "fail" / "*.wr")))
    corpus_paths += sorted(glob.glob(str(ROOT / "std" / "*.wr")))
    corpus_paths += sorted(glob.glob(str(ROOT / "bootstrap" / "*.wr")))
    corpus_paths += sorted(glob.glob(str(ROOT / "examples" / "**" / "*.wr"), recursive=True))
    corpus = []
    for path in corpus_paths:
        try:
            data = Path(path).read_text(encoding="utf-8")
            if data:
                corpus.append(data)
        except (OSError, UnicodeError):
            continue
    if not corpus:
        parser.error("no readable WORST seed files found in tests/pass or tests/fail")

    rng = random.Random(args.seed)
    artifact_dir = (ROOT / args.artifact_dir).resolve()
    artifact_dir.mkdir(parents=True, exist_ok=True)
    tmp_dir = Path(tempfile.mkdtemp(prefix="worst-fuzz-"))
    start = time.monotonic()
    deadline = start + args.duration_seconds
    iterations = 0
    build_count = 0
    machine = platform.machine().lower()
    backends = ["c"]
    if machine in ("x86_64", "amd64"):
        backends = ["x86_64", "c"]

    print(f"WORST fuzz start seed={args.seed} duration={args.duration_seconds}s "
          f"seeds={len(corpus)} (tests/std/bootstrap/examples) backends={','.join(backends)}", flush=True)
    try:
        while time.monotonic() < deadline:
            iterations += 1
            source = mutate(rng.choice(corpus), rng)
            source_path = tmp_dir / f"input-{iterations}.wr"
            output_path = tmp_dir / f"output-{iterations}"
            source_path.write_text(source, encoding="utf-8")

            check_cmd = [WORST, "check", str(source_path)]
            result, reason = run_one(check_cmd, args.timeout_seconds)
            if reason:
                preserve_failure(artifact_dir, iterations, source, check_cmd, result, reason)
                print(f"FAIL iteration={iterations}: {reason}", flush=True)
                return 1

            if iterations % args.build_every == 0:
                backend = backends[build_count % len(backends)]
                build_cmd = [WORST, "build", str(source_path),
                             f"--backend={backend}", "-o", str(output_path)]
                result, reason = run_one(build_cmd, args.timeout_seconds)
                build_count += 1
                if reason:
                    preserve_failure(artifact_dir, iterations, source, build_cmd, result, reason)
                    print(f"FAIL iteration={iterations}: {reason}", flush=True)
                    return 1
                try:
                    output_path.unlink(missing_ok=True)
                except OSError:
                    pass

            try:
                source_path.unlink(missing_ok=True)
            except OSError:
                pass

            if iterations % 100 == 0:
                elapsed = int(time.monotonic() - start)
                print(f"progress iterations={iterations} builds={build_count} elapsed={elapsed}s",
                      flush=True)

    finally:
        for path in tmp_dir.iterdir():
            try:
                path.unlink()
            except OSError:
                pass
        try:
            tmp_dir.rmdir()
        except OSError:
            pass

    elapsed = int(time.monotonic() - start)
    print(f"PASS iterations={iterations} builds={build_count} elapsed={elapsed}s "
          f"seed={args.seed}", flush=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
