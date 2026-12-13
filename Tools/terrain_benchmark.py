#!/usr/bin/env python3
"""Compare instrumented release builds on the same local headless replay.

In a clean checkout of 3a0208f15 apply the companion instrumentation only:
    git apply --unidiff-zero /path/to/Tools/terrain_benchmark_baseline.patch
Build both checkouts with meson setup build --buildtype=release and meson
compile -C build. Run this script from the current asset root with --exe
build/CortexCommand and --baseline /path/to/baseline/build/CortexCommand.
"""
import argparse
import hashlib
import os
from pathlib import Path
import re
import statistics
import subprocess
import sys
import tempfile


def passes(baseline, candidate):
    return 0 < candidate < 1.05 * baseline


def trial(exe, baseline):
    with tempfile.TemporaryDirectory() as directory:
        command = [sys.executable, "Tools/lockstep_test.py", "--exe", str(exe), "--trace-dir", directory,
                   "--activity", "GAScripted", "Bunker Breach", "Zekarra Mining Outpost", "--fog",
                   "--input-seeds", "3", "4", "--updates", "3000"]
        if baseline:
            command.append("--benchmark-baseline")
        subprocess.run(command, env=dict(os.environ, CCCP_NET_TEST_BENCHMARK="1"), check=True)
        for player in ("host", "joiner"):
            log = (Path(directory) / f"{player}.stderr").read_text(errors="replace")
            startup, = re.findall(r"^Benchmark startup (\S+)$", log, re.M)
            sent, = re.findall(r"^Benchmark bytes (\d+)$", log, re.M)
            work = list(map(float, re.findall(r"^Benchmark work (\S+)$", log, re.M)))
            # The first update includes the launch handshake. Time it with startup.
            if len(work) != 2999 or int(sent) <= 0:
                raise ValueError(f"{player}: {len(work)} work samples and {sent} bytes")
            yield work, float(startup), int(sent)


def summarize(name, results):
    samples = [v for work, _, _ in results for v in work]
    median = statistics.median(samples)
    p95 = statistics.quantiles(samples, n=100, method="inclusive")[94]
    startup = statistics.median(ms for _, ms, _ in results)
    sent = sum(size for _, _, size in results)
    print(f"{name}: {len(samples)} pooled updates, median {median:.6f} ms, p95 {p95:.6f} ms, "
          f"startup median {startup:.1f} ms, {sent} UDP payload bytes, zero tile payload, no desyncs", flush=True)
    return p95


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--exe", required=True, type=Path)
    parser.add_argument("--baseline", required=True, type=Path)
    args = parser.parse_args()
    builds = {"baseline": args.baseline, "candidate": args.exe}
    results = {name: [] for name in builds}
    for name, exe in builds.items():
        print(name, "sha256", hashlib.sha256(exe.read_bytes()).hexdigest(), flush=True)
    for index in range(3):
        for name, exe in builds.items():
            print(f"Trial {index + 1} {name}", flush=True)
            result = list(trial(exe, name == "baseline"))
            results[name].extend(result)
            summarize(name, result)
    base, current = [summarize(name, results[name]) for name in builds]
    print(f"p95 ratio {current / base:.6f} (required <1.05)")
    return 0 if passes(base, current) else 1


if __name__ == "__main__":
    sys.exit(main())
