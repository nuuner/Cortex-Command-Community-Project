#!/usr/bin/env python3
"""Check multiplayer release coverage and the evidence required for timing reports."""

import math
import tempfile
from pathlib import Path

from lockstep_delay_report import summarize
from multiplayer_matrix import cases, quick_cases, timing_report


def has(run, *args):
    return any(run[i:i + len(args)] == list(args) for i in range(len(run)))


runs = cases()
assert {run[run.index("--players") + 1] for run in runs} == {"2", "3", "4"}
assert all(any(flag in run for run in runs) for flag in
           ("--loss", "--force-desync", "--host-slow", "--bandwidth", "--drop"))

quick = quick_cases()
assert all(run in runs for run in quick)
assert {run[run.index("--players") + 1] for run in quick
        if "Skirmish Defense" in run and has(run, "--loss", "3")} == {"3", "4"}
assert any(has(run, "--drop", "2") for run in quick)
assert any("--force-desync" in run for run in quick)

pair = ["--players", "2", "--real-time", "--latency", "50", "--jitter", "10",
        "--loss", "3", "--updates", "1500"]
assert runs.count(pair) == 3
assert any("--two-cpus" in run and "--force-resync" in run for run in runs)
assert any(has(run, "Wave Defense", "Ketanot Hills") and has(run, "--teams", "2", "2", "2", "2")
           and "--fog" in run and "--drop" in run for run in runs)
assert any(has(run, "--latency", "250", "--input-burst", "300", "--force-resync", "302") for run in runs)
assert any(has(run, "--bandwidth", "64") and "--force-resync" in run and has(run, "--timeout", "120")
           for run in runs)
assert any(has(run, "--loss", "3") and "--force-resync" in run for run in runs)
assert any(has(run, "--delay", "5") for run in runs)
assert any(has(run, "--host-slow", "20") and "--real-time" in run for run in runs)
assert any(has(run, "--jitter", "10", "--spike", "400", "80", "1", "--updates", "1200") for run in runs)

# Both sides receive input. The guest's own input makes the round trip.
with tempfile.TemporaryDirectory() as scratch:
    root = Path(scratch)
    common = """Lockstep timing: update 60, delay 5, waited 1 ms in all
Lockstep: waited for the other machine's input 0.1% of the time
Lockstep: largest datagram sent 1200 bytes
"""
    host = common + """Lockstep clock: match 0123456789abcdef P1
Lockstep dispatch: 0 7 P1 1000
Lockstep receive: 0 7 P2 4000
Lockstep link: P1 waited 1.5 ms for P2
Lockstep host upload: 6000 bytes
"""
    guest = common + """Lockstep clock: match 0123456789abcdef P2
Lockstep dispatch: 0 7 P2 2000
Lockstep receive: 0 7 P1 5000
Lockstep receive: 0 7 P2 5000
Lockstep link: P2 waited 0.5 ms for P1
"""
    host_log = root / "LogMultiplayerHost.txt"
    host_log.write_text(host)
    (root / "LogMultiplayerJoiner.txt").write_text(guest)
    result = timing_report(pair, root)
    assert result["host_upload_bytes"] == 6000
    assert result["slots"]["P1"]["waited_ms"] == {"P2": 1.5}
    assert result["input_delivery"]["P2 to P2"]["p95_ms"] == 3.0
    for old, new in (("1200 bytes", "1201 bytes"), ("host upload", ""), ("link", ""), ("receive", "")):
        host_log.write_text(host.replace(old, new))
        try:
            timing_report(pair, root)
        except ValueError:
            continue
        raise AssertionError(f"Accepted invalid evidence for {old}")

steady = "Lockstep timing: update 360, delay 3, waited 0 ms in all\n"
spike = (400, 80, 1)
assert math.isinf(summarize(steady, spike)["spike_recovery_s"])
raised = steady + "Lockstep delay: update 430, from 3 to 9 updates\n"
assert math.isinf(summarize(raised, spike)["spike_recovery_s"])
assert summarize(raised + "Lockstep delay: update 520, from 9 to 3 updates\n", spike)["spike_recovery_s"] == 1
print("Multiplayer matrix checks passed.")
