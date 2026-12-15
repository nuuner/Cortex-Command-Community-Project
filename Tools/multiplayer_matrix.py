#!/usr/bin/env python3
"""Run lockstep release checks serially from the game directory, with local clients only.

    python Tools/multiplayer_matrix.py --exe build/CortexCommand --report timing.json
    python Tools/multiplayer_matrix.py --quick --trace-dir multiplayer-traces
"""

import argparse
import json
import math
import re
import subprocess
import sys
import tempfile
from pathlib import Path

from lockstep_delay_report import LINK, delivery_times, summarize, traffic


def skirmish(players):
    return ["--players", str(players), "--teams", *map(str, range(1, players + 1)),
            "--activity", "GAScripted", "Skirmish Defense", "Ketanot Hills"]


def quick_cases() -> list[list[str]]:
    return [
        skirmish(3) + ["--loss", "3", "--updates", "600"],
        skirmish(4) + ["--loss", "3", "--updates", "600"],
        skirmish(4) + ["--drop", "2", "300", "--updates", "900"],
        skirmish(4) + ["--force-desync", "301", "--desync-slots", "2", "4", "--loss", "3", "--updates", "900"],
        skirmish(3) + ["--mesh-case", "switch", "--loss", "3", "--latency", "10",
                       "--joiner-latency", "25", "--jitter", "3", "--updates", "300"],
    ]


def cases() -> list[list[str]]:
    # Keep Duel's defaults, including input seeds 1 and 2, for the three baseline comparisons.
    baseline = ["--real-time", "--latency", "50", "--jitter", "10", "--loss", "3", "--updates", "1500"]
    pairs = [["--players", "2", *baseline] for _ in range(3)]
    brains = ["--activity", "GAScripted", "Brain vs Brain", "Fredeleig Bunkers", "--updates", "600"]
    return quick_cases() + pairs + [
        skirmish(2) + ["--two-cpus", "--force-resync", "302", "--updates", "600"],
        skirmish(4) + baseline,
        skirmish(3) + ["--real-time", "--jitter", "10", "--spike", "400", "80", "1", "--updates", "1200"],
        skirmish(3) + ["--real-time", "--host-slow", "20", "--updates", "600"],
        skirmish(3) + ["--latency", "250", "--input-burst", "300", "--force-resync", "302", "--updates", "900"],
        skirmish(3) + ["--bandwidth", "64", "--delay", "5", "--force-resync", "302", "--updates", "600", "--timeout", "120"],
        skirmish(3) + ["--loss", "3", "--latency", "50", "--jitter", "10", "--force-resync", "302", "--updates", "600", "--timeout", "120"],
        # The dropout fixture finishes editing, checks brain retention and verifies that the preset CPU survives.
        ["--players", "4", "--teams", "2", "2", "2", "2", "--activity", "GAScripted",
         "Wave Defense", "Ketanot Hills", "--fog", "--drop", "2", "600", "--updates", "900"],
        skirmish(3) + baseline,
        ["--players", "3", "--teams", "1", "2", "2", *brains],
        ["--players", "4", "--teams", "1", "1", "2", "2", *brains],
        skirmish(4) + ["--mesh-case", "partial-drop", "--updates", "600"],
        skirmish(3) + ["--mesh-case", "terminal-drop", "--updates", "300"],
        ["--players", "2", "--teams", "2", "2", "--activity", "GAScripted", "Wave Defense",
         "Ketanot Hills", "--mesh-case", "lone-host", "--updates", "900"],
        skirmish(4) + ["--drop", "2", "300", "--drop", "3", "300", "--updates", "600"],
        skirmish(3) + ["--force-fog-desync", "301", "--desync-slots", "3", "--updates", "600"],
        skirmish(3) + ["--force-resync", "302", "--fail-rebuild", "3", "--updates", "600"],
        skirmish(4) + ["--force-resync", "302", "--drop-during-rebuild", "3", "--updates", "600"],
        skirmish(3) + ["--mesh-case", "conflict", "--updates", "300"],
        skirmish(3) + ["--force-resync", "302", "--fail-host-verification", "--updates", "600"],
        skirmish(3) + ["--drop", "1", "300", "--updates", "600"],
        skirmish(4) + ["--force-resync", "302", "--fail-rebuild", "2", "--fail-rebuild", "3",
                       "--drop-during-rebuild", "4", "--updates", "600"],
        ["--players", "2", "--teams", "2", "2", "--activity", "GAScripted", "Wave Defense",
         "Ketanot Hills", "--mesh-case", "release-drop", "--updates", "300", "--timeout", "45"],
        ["--players", "4", "--teams", "2", "2", "2", "2", "--activity", "GAScripted", "Wave Defense",
         "Ketanot Hills", "--mesh-case", "reconnect", "--updates", "600", "--fog"],
        skirmish(3) + ["--mesh-case", "reconnect", "--fail-correction", "--updates", "600"],
    ]


def timing_report(args, directory):
    players = int(args[args.index("--players") + 1])
    spike = None
    if "--spike" in args:
        start = args.index("--spike") + 1
        spike = list(map(int, args[start:start + 3]))
    names = ("Host", "Joiner", "P3", "P4")[:players]
    logs = [(directory / f"LogMultiplayer{name}.txt").read_text(errors="replace") for name in names]
    departures = {int(args[i + 1]) for i, flag in enumerate(args)
                  if flag in ("--drop", "--drop-during-rebuild", "--fail-rebuild")}
    if "--mesh-case" in args and args[args.index("--mesh-case") + 1] in ("partial-drop", "lone-host", "terminal-drop", "release-drop"):
        departures.add(2)
    survivors = set(range(1, players + 1)) - departures
    slots = {f"P{slot}": traffic(log) for slot, log in enumerate(logs, 1)}
    result = {"args": args, "players": players, "host_upload_bytes": slots["P1"]["upload_bytes"],
              "aggregate_upload_bytes": sum(slot["upload_bytes"] for slot in slots.values()),
              "upload_complete": all(slot["upload_complete"] for slot in slots.values()), "slots": slots}
    # These cases check exit status and trace prefixes. They have no completed match to time.
    if "conflict" in args or "--fail-host-verification" in args or args.count("--fail-rebuild") >= 2 or 1 in departures:
        return dict(result, outcome="expected abort")
    for slot, log in enumerate(logs, 1):
        data = slots[f"P{slot}"]
        if slot in departures:
            continue
        required = survivors - {slot}
        if not data["upload_complete"] or any(not sum(data["path_inputs"].get(f"P{peer}", {}).values()) for peer in required):
            raise ValueError(f"Incomplete input paths for P{slot}")
        metrics = summarize(log, spike)
        if metrics["average_delay"] is None or metrics["waiting_percent"] is None:
            raise ValueError(f"Missing timing for P{slot}")
        if metrics["spike_recovery_s"] == math.inf:
            raise ValueError(f"P{slot} did not recover from the delay spike")
        largest = re.search(r"Lockstep: largest datagram sent (\d+) bytes", log)
        if not largest or not 0 < int(largest[1]) <= 1200:
            raise ValueError(f"Missing or invalid datagram size for P{slot}")
        waits = {int(peer): float(ms) for local, ms, peer in LINK.findall(log) if int(local) == slot}
        # A terminal disconnect has no subsequent removal tick. Ignore waits for the departed peer.
        if not required <= waits.keys() or slot in waits:
            raise ValueError(f"Incomplete link waits for P{slot}")
        data.update(metrics, waited_ms={f"P{peer}": waits[peer] for peer in sorted(required)})

    paths = delivery_times(logs)
    delivery = {}
    for origin in sorted(survivors):
        for destination in sorted(survivors):
            if origin == destination:
                continue
            samples = paths.get((origin, destination))
            if not samples or min(samples) < 0:
                raise ValueError(f"Missing or negative delivery timings from P{origin} to P{destination}")
            delivery[f"P{origin} to P{destination}"] = {
                "samples": len(samples), "mean_ms": sum(samples) / len(samples),
                "p95_ms": sorted(samples)[math.ceil(len(samples) * 0.95) - 1],
            }
    return dict(result, input_delivery=delivery)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--exe", default="Cortex Command.exe")
    parser.add_argument("--quick", action="store_true", help="run only the short Windows CI cases")
    parser.add_argument("--report", type=Path, help="write timing summaries as JSON")
    parser.add_argument("--trace-dir", type=Path, help="keep a directory of logs and traces for each run")
    options = parser.parse_args()
    runs = quick_cases() if options.quick else cases()
    results = []
    failures = []
    with tempfile.TemporaryDirectory() as scratch:
        root = options.trace_dir or Path(scratch)
        root.mkdir(parents=True, exist_ok=True)
        for number, args in enumerate(runs, 1):
            print(f"Case {number}/{len(runs)}: {args}", flush=True)
            directory = Path(tempfile.mkdtemp(prefix=f"case-{number:02d}-", dir=root))
            # The runner checks deadlines, slot assignment, state hashes and every post-recovery checkpoint.
            try:
                subprocess.run([sys.executable, Path(__file__).with_name("lockstep_test.py"), "--exe", options.exe,
                                "--trace-dir", directory, *args], check=True)
                results.append(timing_report(args, directory))
            except (subprocess.CalledProcessError, ValueError, OSError) as exc:
                failures.append(number)
                print(f"Case {number} failed: {exc}", flush=True)
                results.append({"args": args, "outcome": "failed", "error": str(exc)})
            if options.report:
                options.report.write_text(json.dumps(results, indent=2, allow_nan=False) + "\n")
    if failures:
        sys.exit(f"Failed multiplayer cases: {failures}")
    print(f"All {len(results)} multiplayer cases passed.")


if __name__ == "__main__":
    main()
