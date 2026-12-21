#!/usr/bin/env python3
"""Run two clean builds' registered MAC diagnostics in one bounded worker pool.

Use tools/run_locked.sh high python3 tools/compare_mac.py OLD NEW. Only
CTest registrations are run, including the quick versions of the long gates.
"""
from __future__ import annotations

import argparse
from concurrent.futures import ThreadPoolExecutor, as_completed
from dataclasses import dataclass
import difflib
import json
import os
from pathlib import Path
import re
import subprocess
import time


@dataclass(frozen=True)
class Check:
    command: tuple[str, ...]
    cwd: Path
    environment: tuple[str, ...]
    timeout: float | None

    def signature(self, build: Path):
        return (tuple(arg.replace(str(build), "<build>") for arg in self.command),
                self.cwd.relative_to(build), self.environment, self.timeout)


def discover(build: Path) -> dict[str, Check]:
    listing = json.loads(subprocess.check_output(
        ["ctest", "--test-dir", str(build), "--show-only=json-v1"], text=True))
    checks = {}
    for test in listing["tests"]:
        name = test["name"]
        command = tuple(test.get("command", ()))
        if not name.startswith("mac_") and not any(Path(arg).name.startswith("ma_mac_") for arg in command):
            continue
        if not command or name in checks:
            raise ValueError(f"{build} missing executable or duplicate test {name}")
        properties = {p["name"]: p["value"] for p in test["properties"]}
        cwd = Path(properties.pop("WORKING_DIRECTORY", build))
        env = tuple(properties.pop("ENVIRONMENT", ()))
        timeout = properties.pop("TIMEOUT", None)
        # Stop if a future registration needs more CTest semantics.
        if properties:
            raise ValueError(f"{name} has unsupported CTest properties {sorted(properties)}")
        checks[name] = Check(command, cwd, env, timeout)
    if not checks:
        raise ValueError(f"No MAC checks in {build}")
    return checks


def run(check: Check) -> tuple[int, bytes, bytes]:
    env = os.environ.copy()
    env.update(item.split("=", 1) for item in check.environment)
    try:
        child = subprocess.run(check.command, cwd=check.cwd, env=env,
                               capture_output=True, timeout=check.timeout)
        return child.returncode, child.stdout, child.stderr
    except subprocess.TimeoutExpired as error:
        return -1, error.stdout or b"", (error.stderr or b"") + b"\nTimed out"


def normalize(name: str, output: bytes) -> bytes:
    # The oracle prints machine time alongside physical residuals. Preserve
    # every other value, including simulated time and all iteration counts.
    if name == "mac_production_kernel_oracle":
        return re.sub(rb"\b((?:ref|prod)_ms=)[0-9]+(?:\.[0-9]*)?(?:[eE][+-]?[0-9]+)?(?=\s|$)",
                      rb"\1<time>", output)
    return output


def compare(old: Path, new: Path, jobs: int) -> int:
    if old.samefile(new):
        raise ValueError("Use two different clean build directories")
    left, right = discover(old), discover(new)
    if left.keys() != right.keys():
        raise ValueError(f"Different test sets {sorted(left.keys() ^ right.keys())}")
    for name in left:
        if left[name].signature(old) != right[name].signature(new):
            raise ValueError(f"Different CTest commands or properties for {name}")

    # Get the two longest checks underway in both builds before shorter
    # checks. A single pool bounds concurrency across the pair.
    longest = {"mac_gate_g2_species_separation", "mac_gate_m5_stefan_coarse"}
    names = sorted(left, key=lambda name: name not in longest)
    failed = 0
    started = time.monotonic()
    with ThreadPoolExecutor(max_workers=jobs) as pool:
        pairs = {name: (pool.submit(run, left[name]), pool.submit(run, right[name])) for name in names}
        waiting = {job: name for name, pair in pairs.items() for job in pair}
        finished = set()
        for job in as_completed(waiting):
            name = waiting[job]
            if name not in finished:
                finished.add(name)
                continue
            a, b = pairs[name]
            ra, rb = a.result(), b.result()
            if ra[0] or rb[0]:
                print(f"FAIL {name} exit codes {ra[0]}, {rb[0]}", flush=True)
                for result in (ra, rb):
                    if result[0]:
                        print(b"".join(result[1:]).decode(errors="replace"))
                failed += 1
                continue
            different = False
            for stream, first, second in zip(("stdout", "stderr"), ra[1:], rb[1:]):
                before, after = normalize(name, first), normalize(name, second)
                if before != after:
                    different = True
                    print(f"DIFF {name} {stream}", flush=True)
                    for line in difflib.diff_bytes(difflib.unified_diff, before.splitlines(True), after.splitlines(True)):
                        print(line.decode(errors="replace").rstrip("\n"))
            if different:
                failed += 1
            else:
                print(f"PASS {name}", flush=True)
    print(f"{len(names) - failed}/{len(names)} matched in {time.monotonic() - started:.2f} s")
    return int(bool(failed))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("old", type=Path)
    parser.add_argument("new", type=Path)
    parser.add_argument("-j", "--jobs", type=int, default=8)
    args = parser.parse_args()
    raise SystemExit(compare(args.old.resolve(), args.new.resolve(), args.jobs))
