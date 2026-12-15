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

# Common-clock, remote-only input receipts. Killed peers leave a partial upload sample.
with tempfile.TemporaryDirectory() as scratch:
    root = Path(scratch)
    files = [root / f"LogMultiplayer{name}.txt" for name in ("Host", "Joiner", "P3", "P4")]

    def write_logs(players, survivors):
        for slot in range(1, players + 1):
            state = "final" if slot in survivors else "partial"
            log = f"""Lockstep clock: match 0123456789abcdef P{slot}
Lockstep dispatch: 0 7 P{slot} 1000
Lockstep traffic: {state} upload 6000 bytes, max 1200, changes 0, duplicates 0.
"""
            if state == "final":
                log += """Lockstep timing: update 60, delay 5, waited 1 ms in all
Lockstep: waited for the other machine's input 0.1% of the time
Lockstep: largest datagram sent 1200 bytes
"""
                for peer in sorted(survivors - {slot}):
                    log += f"Lockstep receive: 0 7 P{peer} 4000\n"
                    log += f"Lockstep link: P{slot} waited 1.5 ms for P{peer}\n"
                    log += f"Mesh inputs to P{peer}: direct 60, host 0, relay 0.\n"
            files[slot - 1].write_text(log)

    write_logs(4, {1, 2, 3, 4})
    args = ["--players", "4"]
    result = timing_report(args, root)
    assert len(result["input_delivery"]) == 12
    assert "P2 to P2" not in result["input_delivery"]
    assert result["input_delivery"]["P2 to P3"]["p95_ms"] == 3.0
    abort = timing_report(args + ["--mesh-case", "conflict"], root)
    assert abort["outcome"] == "expected abort" and "input_delivery" not in abort
    assert result["host_upload_bytes"] == 6000 and result["aggregate_upload_bytes"] == 24000
    assert result["upload_complete"]
    for slot in result["slots"].values():
        assert slot["upload_bytes"] > 0 and slot["largest_datagram_bytes"] <= 1200
        assert slot["active_paths"] == {"direct": 3, "host": 0, "relay": 0}
        assert slot["route_changes"] == slot["duplicate_inputs"] == 0
    guest = files[1].read_text()
    for old, new in (("1200 bytes", "1201 bytes"), ("6000 bytes", "0 bytes"), ("link", ""),
                     ("receive: 0 7 P3", ""), ("inputs to P3", ""), ("max 1200", "max 1201")):
        files[1].write_text(guest.replace(old, new))
        try:
            timing_report(args, root)
        except ValueError:
            continue
        raise AssertionError(f"Accepted invalid evidence for {old}")

    write_logs(4, {1, 4})
    result = timing_report(args + ["--drop", "2", "30", "--drop", "3", "30"], root)
    assert result["slots"]["P4"]["waited_ms"] == {"P1": 1.5}
    assert not result["upload_complete"] and result["aggregate_upload_bytes"] == 24000
    assert not result["slots"]["P2"]["upload_complete"]
    write_logs(2, {1})
    assert timing_report(pair + ["--drop", "2", "30"], root)["input_delivery"] == {}
    assert timing_report(pair + ["--mesh-case", "release-drop"], root)["input_delivery"] == {}

assert {run[run.index("--mesh-case") + 1] for run in runs if "--mesh-case" in run} == {
    "switch", "partial-drop", "conflict", "terminal-drop", "release-drop", "lone-host", "reconnect"}
assert any(has(run, "--mesh-case", "switch") for run in quick)
assert any(has(run, "--drop", "1") for run in runs)
assert any(run.count("--drop") == 2 for run in runs)
assert any(run.count("--fail-rebuild") == 2 and "--drop-during-rebuild" in run for run in runs)
assert any(has(run, "--teams", "1", "2", "2") and "Brain vs Brain" in run for run in runs)
assert any(has(run, "--teams", "1", "1", "2", "2") and "Brain vs Brain" in run for run in runs)

steady = "Lockstep timing: update 360, delay 3, waited 0 ms in all\n"
spike = (400, 80, 1)
assert math.isinf(summarize(steady, spike)["spike_recovery_s"])
raised = steady + "Lockstep delay: update 430, from 3 to 9 updates\n"
assert math.isinf(summarize(raised, spike)["spike_recovery_s"])
assert summarize(raised + "Lockstep delay: update 520, from 9 to 3 updates\n", spike)["spike_recovery_s"] == 1
print("Multiplayer matrix checks passed.")
