#!/usr/bin/env python3
"""Sums up how a lockstep game's input delay and waits went, from the game's log: how much of the time it waited for the other machine, how long its delay was, and how quickly the delay came back down after a lag spike.

For local test groups, pass all the logs from --trace-dir to match each dispatch to
remote receipt of the individual contribution. Compare only processes on the same
machine. Upload counts UDP payload offered to the link including retries and forwarding.

Run it on the logs that the game writes, LogMultiplayerHost.txt and LogMultiplayerJoiner.txt. Only the last game in each is looked at. For example:
    python Tools/lockstep_delay_report.py LogMultiplayerHost.txt LogMultiplayerJoiner.txt --spike 1800 150 1
"""

import argparse
import math
import re
import sys
from collections import defaultdict

TIMING = re.compile(r"Lockstep timing: update (\d+), delay (\d+).*?waited (\d+) ms in all")
ELAPSED = re.compile(r"Lockstep timing: update (\d+),.*?(?:at most over |Speed: \d+ updates in )([\d.]+) ms")
CLOCK = re.compile(r"Lockstep clock: match ([0-9a-f]{16}) P([1-4])")
EVENT = re.compile(r"Lockstep (dispatch|receive): (\d+) (\d+) P([1-4]) (\d+)")
UPLOAD = re.compile(r"Lockstep host upload: (\d+) bytes")
TRAFFIC = re.compile(r"Lockstep traffic: (partial|final) upload (\d+) bytes, max (\d+), changes (\d+), duplicates (\d+)\.")
INPUTS = re.compile(r"Mesh inputs to P(\d): direct (\d+), host (\d+), relay (\d+)\.")
STALLS = re.compile(r"Lockstep: (\d+) updates waited for the other player's input, for (\d+) ms in total")
LINK = re.compile(r"Lockstep link: P(\d) waited ([\d.]+) ms for P(\d)")
WAIT = re.compile(r"Lockstep wait: update (\d+), waited (\d+) ms")
DELAY = re.compile(r"Lockstep delay: update (\d+), from (\d+) to (\d+) updates")
END = re.compile(r"waited for the other machine's input ([\d.]+)% of the time")


def last_game(text):
    """Gets the last game of a log, which starts with its === Lockstep: line."""
    start = text.rfind("=== Lockstep:")
    return text[start:] if start >= 0 else text


def summarize(game_text, spike):
    """Sums up one game's log. The spike is (update, ms, seconds), as given to the game's -net-spike, or None."""
    timings = [(int(update), int(delay), int(waited)) for update, delay, waited in TIMING.findall(game_text)]
    waits = [(int(update), int(waited)) for update, waited in WAIT.findall(game_text)]
    changes = [(int(update), int(old), int(new)) for update, old, new in DELAY.findall(game_text)]
    end = END.search(game_text)
    # Each timing line covers the 60 updates before it, so the one at update 360 is the first one after the first 5 s.
    elapsed = {int(update): float(ms) for update, ms in ELAPSED.findall(game_text)}
    late_waits = [(waited, elapsed.get(update, 1000)) for update, _, waited in timings if update >= 360]
    late_ms = sum(duration for _, duration in late_waits)
    stalls = STALLS.search(game_text)
    result = {
        "stalled_updates": int(stalls[1]) if stalls else None,
        "stalled_ms": int(stalls[2]) if stalls else None,
        "waiting_percent": float(end.group(1)) if end else None,
        "waiting_percent_after_5s": 100 * sum(wait for wait, _ in late_waits) / late_ms if late_ms else None,
        "average_delay": sum(delay for _, delay, _ in timings) / len(timings) if timings else None,
        # The wait at update 1 is the other machine loading.
        "longest_wait_first_10s_ms": max((waited for update, waited in waits if 1 < update <= 600), default=0),
        "delay_changes_after_10s": sum(update > 600 for update, _, _ in changes),
        "start_delay": timings[0][1] if timings else None,
        "end_delay": timings[-1][1] if timings else None,
        "spike_recovery_s": None,
        "went_back_up": False,
    }
    if spike:
        spike_start, _, seconds = spike
        spike_end = spike_start + 60 * seconds
        delays_before = [new for update, _, new in changes if update < spike_start] or [delay for update, delay, _ in timings if update <= spike_start]
        if not delays_before:
            result["spike_recovery_s"] = math.inf
            return result
        before = delays_before[-1]
        # Samples can reach the host just after the injected latency ends.
        # Require a measured rise before crediting recovery.
        peak = next((update for update, _, new in changes if spike_start <= update <= spike_end + 60 and new > before + 1), None)
        if peak is None:
            result["spike_recovery_s"] = math.inf
            return result
        at_end = ([new for update, _, new in changes if update <= spike_end] or [before])[-1]
        back = spike_end if peak <= spike_end and at_end <= before + 1 else next(
            (update for update, _, new in changes if update >= max(peak, spike_end) and new <= before + 1), None)
        result["spike_recovery_s"] = math.inf if back is None else (back - spike_end) / 60
        result["went_back_up"] = back is not None and any(update > back and new > before + 1 for update, _, new in changes)
    return result


def traffic(game):
    samples = TRAFFIC.findall(game)
    if not samples:
        raise ValueError("Missing traffic counters")
    phase, sent, size, changes, duplicates = samples[-1]
    if int(sent) <= 0 or not 0 < int(size) <= 1200:
        raise ValueError("Invalid upload or datagram size")
    paths = ("direct", "host", "relay")
    inputs = {f"P{peer}": dict(zip(paths, map(int, counts))) for peer, *counts in INPUTS.findall(game)}
    # Count peers with data on each path. One peer can use multiple paths over a run.
    active = {path: sum(count[path] > 0 for count in inputs.values()) for path in paths}
    return dict(upload_bytes=int(sent), upload_complete=phase == "final", largest_datagram_bytes=int(size),
                route_changes=int(changes), duplicate_inputs=int(duplicates), active_paths=active, path_inputs=inputs)


def report_lines(name, game_text, spike):
    """Says what summarize found, one line for the delay and one for the spike if there was one."""
    result = summarize(game_text, spike)
    number = lambda value, digits: "?" if value is None else f"{value:.{digits}f}"
    lines = [f"{name} delay: waiting {number(result['waiting_percent'], 1)}% ({number(result['waiting_percent_after_5s'], 1)}% after 5 s), average delay {number(result['average_delay'], 1)}, "
             f"longest wait in the first 10 s {result['longest_wait_first_10s_ms']:.0f} ms, {result['delay_changes_after_10s']} delay changes after 10 s, start delay {result['start_delay']}, end delay {result['end_delay']}"]
    if spike:
        recovery = result["spike_recovery_s"]
        if recovery == math.inf:
            lines.append(f"{name} spike: not back within 1 update by the end")
        else:
            lines.append(f"{name} spike: back within 1 update {recovery:.1f} s after it ended" + (", then went up again" if result["went_back_up"] else ""))
    for local, waited, peer in LINK.findall(game_text):
        lines.append(f"P{local} waited {waited} ms for P{peer}")
    upload = UPLOAD.search(game_text)
    if TRAFFIC.search(game_text):
        data = traffic(game_text)
        lines.append(f"{name} upload: {data['upload_bytes']:,} bytes" + ("" if data["upload_complete"] else " (partial)") +
                     f", {data['route_changes']} path changes, {data['duplicate_inputs']} overlap copies")
    elif upload:
        lines.append(f"Aggregate host upload: {int(upload[1]):,} bytes")
    return lines


def delivery_times(games):
    """Match only events from the same local test run. Skip padding and unreceived future ticks."""
    dispatched = {}
    received = []
    for game in games:
        clock = CLOCK.search(game)
        if not clock:
            continue
        match, local = clock.groups()
        for kind, epoch, tick, origin, micros in EVENT.findall(game):
            key = match, epoch, tick, origin
            if kind == "dispatch" and local == origin:
                dispatched[key] = int(micros)
            elif kind == "receive" and local != origin:
                received.append((key, int(local), int(micros)))
    paths = defaultdict(list)
    for key, local, end in received:
        if key in dispatched:
            paths[int(key[-1]), local].append((end - dispatched[key]) / 1000)
    return dict(paths)


def delivery_lines(paths):
    for (origin, destination), samples in sorted(paths.items()):
        p95 = sorted(samples)[math.ceil(len(samples) * 0.95) - 1]
        yield (f"P{origin} to P{destination} input: {len(samples)} samples, "
               f"mean {sum(samples) / len(samples):.1f} ms, p95 {p95:.1f} ms")


def self_check():
    lines = ["10:00:00 === Lockstep: game 7.0.0, built Dec  5 2026 10:00:00, on macOS 64-bit. The times are UTC."]
    lines.append("10:00:01 Lockstep wait: update 1, waited 900 ms for input through it, had it through 0 when the wait began. This machine took 0 ms over the update before, apart from waiting. Delay 3, own input complete through 4.")
    lines.append("10:00:04 Lockstep wait: update 200, waited 60 ms for input through it, had it through 199 when the wait began. This machine took 16 ms over the update before, apart from waiting. Delay 10, own input complete through 210.")
    for update in range(60, 601, 60):
        lines.append(f"10:00:{update // 60:02} Lockstep timing: update {update}, delay 10 (allowance 0), worst ping 300 ms, longest gap between updates 20 ms, waited {30 if update == 360 else 0} ms in all and {30 if update == 360 else 0} ms at most.")
    lines.append("10:00:05 Lockstep delay: update 310, from 10 to 19 updates, worst ping 600 ms.")
    for step, update in enumerate(range(400, 429, 4)):
        lines.append(f"10:00:07 Lockstep delay: update {update}, from {19 - step} to {18 - step} updates, worst ping 300 ms.")
    lines.append("10:00:11 Lockstep: waited for the other machine's input 0.5% of the time, 50 ms over 10 s.")
    game = "\n".join(lines) + "\n"

    result = summarize(game, (300, 150, 1))
    assert result["waiting_percent"] == 0.5, result
    assert abs(result["waiting_percent_after_5s"] - 0.6) < 1e-9, result  # 30 ms over the 5 lines from update 360 on
    assert result["average_delay"] == 10 and result["start_delay"] == 10 and result["end_delay"] == 10, result
    assert result["longest_wait_first_10s_ms"] == 60, result  # update 1 is the loading wait and doesn't count
    assert result["delay_changes_after_10s"] == 0, result
    assert abs(result["spike_recovery_s"] - (428 - 360) / 60) < 1e-9 and not result["went_back_up"], result

    went_up = game + "10:00:09 Lockstep delay: update 500, from 11 to 14 updates, worst ping 400 ms.\n"
    assert summarize(went_up, (300, 150, 1))["went_back_up"], "a later rise above the delay before the spike should count"
    assert summarize(game, None)["spike_recovery_s"] is None
    measured = game.replace("30 ms in all and 30 ms at most.", "1200 ms in all and 1200 ms at most over 2000.0 ms.")
    assert summarize(measured, None)["waiting_percent_after_5s"] == 20.0

    clocks = ["Lockstep clock: match 0123456789abcdef P2\nLockstep dispatch: 0 7 P2 1000\nLockstep dispatch: 1 7 P2 9000",
              "Lockstep clock: match 0123456789abcdef P3\nLockstep receive: 0 7 P2 4000\nLockstep receive: 1 7 P2 10000",
              "Lockstep clock: match fedcba9876543210 P4\nLockstep receive: 1 7 P2 20000"]
    assert delivery_times(clocks) == {(2, 3): [3.0, 1.0]}
    print("Self-check passed.")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("logs", nargs="*", help="the logs to sum up the last game of")
    parser.add_argument("--spike", type=int, nargs=3, metavar=("UPDATE", "MS", "SECONDS"), help="the lag spike the game was given, to say how quickly the delay came back down after it")
    parser.add_argument("--self-check", action="store_true", help="check this script on made up log lines")
    options = parser.parse_args()
    if options.self_check:
        self_check()
        return 0
    if not options.logs:
        parser.error("give at least one log")
    games = []
    for path in options.logs:
        text = open(path, encoding="utf-8", errors="replace").read()
        games.append(last_game(text))
        print("\n".join(report_lines(path, games[-1], options.spike)))
    for line in delivery_lines(delivery_times(games)):
        print(line)
    return 0


if __name__ == "__main__":
    sys.exit(main())
