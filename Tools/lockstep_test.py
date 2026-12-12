#!/usr/bin/env python3
"""Checks that two to four instances of the game stay in sync when playing in lockstep over the network.

A host and guests are run on this machine, each with a random player mashing their keyboard and waving their mouse about.
Each of them records a trace of determinism checkpoints, and all traces have to come out the same. The game also compares state hashes between players as it goes.

Run this from the game's working directory. For example:
    python Tools/lockstep_test.py
    python Tools/lockstep_test.py --activity GAScripted Duel "Ketanot Hills" --updates 3000 --windowed
    python Tools/lockstep_test.py --activity GAScripted "Bunker Breach" "Zekarra Mining Outpost" --fog --updates 3000
    python Tools/lockstep_test.py --real-time --latency 150 --jitter 30 --spike 1800 150 1 --updates 3600
"""

import argparse
from contextlib import ExitStack
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

from compare_lockstep_logs import read_game, split_games
from determinism_test import write_random_input, write_test_settings
from lockstep_delay_report import DELAY, LINK, TIMING, UPLOAD, delivery_lines, delivery_times, report_lines


# After the game has crashed, macOS asks on its next start whether to reopen its windows, which holds up a headless game for good. This keeps it from asking.
MACOS_ARGS = ["-ApplePersistenceIgnoreState", "YES"] if sys.platform == "darwin" else []
ATTACKS = ["rebuild-class-name", "rebuild-layer-path", "copy-then-play", "copy-script-path", "copy-include", "copy-script-not-lua", "copy-script-value", "copy-huge-rotation"]
ATTACK_DIR = Path("attack-test")
# Each line tries a different way to leave a file behind, and the test looks for any of them.
ATTACK_LUA = """pcall(function() local f = io.open("attack-test/marker-io.txt", "w") f:write("x") f:close() end)
pcall(function() os.execute("echo x > attack-test/marker-os.txt") end)
pcall(function() local i = LuaMan:FileOpen("Base.rte/attack-marker.txt", "w") LuaMan:FileWriteLine(i, "x") LuaMan:FileClose(i) end)
"""
PLANTED_PAYLOAD = Path("Data/Base.rte/attack-payload.txt")
LUA_MARKER = Path("Data/Base.rte/attack-marker.txt")


def set_up_attack():
    clean_up_attack()
    ATTACK_DIR.mkdir()
    (ATTACK_DIR / "attack.lua").write_text(ATTACK_LUA)
    (ATTACK_DIR / "attack.ini").write_text("\tScriptPath = Base.rte/../../attack-test/attack.lua\n")
    # On macOS the game only takes a path that isn't spelled as in its list of files from the start if the file is newer than the game, where Linux and Windows take any file that is there.
    for attack_file in ATTACK_DIR.iterdir():
        later = time.time() + 3600
        os.utime(attack_file, (later, later))
    # Stands in for a file put there earlier, which isn't a script but holds one.
    PLANTED_PAYLOAD.write_text(ATTACK_LUA)


def clean_up_attack():
    shutil.rmtree(ATTACK_DIR, ignore_errors=True)
    PLANTED_PAYLOAD.unlink(missing_ok=True)
    LUA_MARKER.unlink(missing_ok=True)


def attack_verdict(attack, processes, timed_out, logs, log_starts):
    markers = [str(marker) for marker in [*ATTACK_DIR.glob("marker-*.txt"), LUA_MARKER] if marker.exists()]
    host_log = logs["host"].read_bytes()[log_starts["host"]:].decode(errors="replace") if logs["host"].exists() else ""
    failed = False
    if markers:
        print(f"The attack left files behind: {', '.join(markers)}.")
        failed = True
    if timed_out:
        print("A game was still going at the timeout.")
        failed = True
    if any(process.returncode not in (0, 1) for process in processes):
        print("A game ended some other way than by finishing or by the two stopping matching.")
        failed = True
    if f"Lockstep attack: sent {attack}" not in host_log:
        print("The host never sent the attack.")
        failed = True
    joiner_log = logs["joiner"].read_bytes()[log_starts["joiner"]:].decode(errors="replace") if logs["joiner"].exists() else ""
    # Otherwise the joiner may only have thrown the copy away for not matching, before running a single update with it.
    if attack == "copy-huge-rotation" and "out of bounds" not in joiner_log:
        print("The joiner didn't refuse the huge number.")
        failed = True
    # A refused copy can leave an object half read, so the joiner ends the game rather than wait for a rebuild that a hostile host won't send.
    if attack == "copy-then-play" and "The host sent an object that couldn't be read." not in joiner_log:
        print("The joiner kept playing after refusing a copy.")
        failed = True
    if attack == "rebuild-layer-path" and "couldn't read the host's game" not in joiner_log:
        print("The joiner didn't refuse the game with another image as its terrain layer.")
        failed = True
    clean_up_attack()
    print("FAILED" if failed else "The attack was stopped.")
    return 1 if failed else 0


def check_traces(traces, players):
    """Compare every checkpoint, including the final full-state hash."""
    return (len(traces) == players and all(t and t == traces[0] for t in traces)
            and " End of run - " in traces[0][-1]
            and any(line.endswith(" End of run - Terrain material") for line in traces[0]))


def stop_process(process):
    if process.poll() is None:
        process.kill()
    process.wait()


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--exe", default="Cortex Command.exe", help="the game executable to test (default: %(default)s)")
    parser.add_argument("--activity", nargs=3, default=["GAScripted", "Duel", "Ketanot Hills"], metavar=("TYPE", "ACTIVITY", "SCENE"), help="the Activity and Scene to play (default: %(default)s)")
    parser.add_argument("--updates", type=int, default=1500, help="how many sim updates to play for (default: %(default)s)")
    parser.add_argument("--players", type=int, choices=range(2, 5), help="number of processes (default: two, using the original pair protocol)")
    parser.add_argument("--teams", type=int, nargs="+", choices=range(1, 5), help="team numbers for P1 through PN (default: one team per player)")
    parser.add_argument("--input-seeds", type=int, nargs="+", help="one input seed per player (default: 1 through N)")
    parser.add_argument("--port", type=int, default=47531, help="the port to play over (default: %(default)s)")
    parser.add_argument("--delay", type=int, help="how many sim updates each one has its input held back for, instead of adapting it to the connection")
    parser.add_argument("--loss", type=int, default=0, help="how many of each hundred messages each one throws away instead of sending (default: %(default)s)")
    parser.add_argument("--latency", type=int, default=0, help="how many milliseconds each one holds back what it sends for, which makes for a ping of twice that (default: %(default)s)")
    parser.add_argument("--joiner-latency", type=int, metavar="MS", help="how many milliseconds the joiner holds back what it sends for, instead of --latency, for a connection that is slower one way")
    parser.add_argument("--jitter", type=int, default=0, metavar="MS", help="how many milliseconds more each one can hold back each message for, at random (default: %(default)s)")
    parser.add_argument("--host-hitch", type=int, metavar="MS", help="have the host stall for MS once a second, as a machine with more to do now and then than the other")
    parser.add_argument("--host-slow", type=int, metavar="MS", help="have every update take MS longer on the host, as on a machine that can't keep up; only shows with --real-time or --windowed")
    parser.add_argument("--spike", type=int, nargs=3, metavar=("UPDATE", "MS", "SECONDS"), help="have each one hold back what it sends for MS more for SECONDS from sim update UPDATE, as in a lag spike")
    parser.add_argument("--bandwidth", type=int, default=0, metavar="KB", help="how many kilobytes a second each one can send, with what can't be sent yet waiting half a second at most before it is thrown away, as at a router (default: as many as it likes)")
    parser.add_argument("--receive-buffer", type=int, metavar="BYTES", help="have each one keep only this many bytes of what comes in before taking it, as some machines do")
    parser.add_argument("--force-resync", type=int, metavar="UPDATE", help="have the host rebuild both games from its own at this sim update, as it does when the joiner can't be corrected with less")
    parser.add_argument("--force-desync", type=int, metavar="UPDATE", help="have the joiner throw its simulation off at this sim update, for the two to find out and recover from")
    parser.add_argument("--input-burst", type=int, metavar="UPDATE", help="give the host a long wait's worth of input in this one sim update, as it gets after a wait: mouse movement in a row, gamepad stick movement, then mouse movement between wheel turns, which takes more than one packet to send")
    parser.add_argument("--fog", action="store_true", help="play with fog of war, which has the actors reveal the map with random sight rays")
    parser.add_argument("--joiner-setting", action="append", default=[], metavar="'NAME = VALUE'", help="give the joiner this setting where the host keeps its own, as two players' machines can be set differently; can be given more than once")
    parser.add_argument("--windowed", action="store_true", help="run both with the game window, audio and real time pacing, instead of headless")
    parser.add_argument("--real-time", action="store_true", help="keep both to real time without a window, so that how long they wait for each other means something, and report on their input delay and waits")
    parser.add_argument("--trace-dir", type=Path, help="where to keep the inputs and traces, instead of a temporary directory")
    parser.add_argument("--timeout", type=int, default=600, help="how many seconds the group can take (default: %(default)s)")
    parser.add_argument("--attack", choices=ATTACKS, help="have the host attack the joiner through a correction, as a modified game could, and check that the attack leaves no file behind instead of comparing the traces")
    options = parser.parse_args()
    explicit_roster = options.players is not None or options.teams is not None
    options.players = options.players or 2
    options.teams = options.teams or list(range(1, options.players + 1))
    using_default_seeds = options.input_seeds is None
    if using_default_seeds:
        options.input_seeds = [slot + 1 for slot in range(options.players)]
    if len(options.teams) != options.players or len(options.input_seeds) != options.players:
        parser.error("give one team and one input seed per player")
    if explicit_roster and (options.attack or options.force_resync):
        parser.error("correction tests currently require the original pair protocol")
    exe = str(Path(options.exe).resolve())
    if options.attack:
        set_up_attack()
        if options.attack.startswith("rebuild-"):
            options.force_resync = options.force_resync or 300
        else:
            options.force_desync = options.force_desync or 300

    with tempfile.TemporaryDirectory() as temp_dir, ExitStack() as cleanup:
        trace_dir = (options.trace_dir or Path(temp_dir)).resolve()
        trace_dir.mkdir(parents=True, exist_ok=True)

        # The logs get each game added to the end, so only what this run adds counts.
        names = ["host", "joiner", "p3", "p4"][:options.players]
        logs = dict(zip(names, map(Path, ("LogMultiplayerHost.txt", "LogMultiplayerJoiner.txt", "LogMultiplayerP3.txt", "LogMultiplayerP4.txt"))))
        if explicit_roster:
            logs = {name: trace_dir / log for name, log in logs.items()}
        log_starts = {name: log.stat().st_size if log.exists() else 0 for name, log in logs.items()}
        processes, traces, reports = [], [], []
        for slot, (name, seed) in enumerate(zip(names, options.input_seeds), 1):
            net_args = ["-net-host", str(options.port)] if slot == 1 else ["-net-join", f"127.0.0.1:{options.port}"]
            if explicit_roster:
                net_args += ["-net-teams", ",".join(map(str, options.teams)), "-net-slot", str(slot)]
            player_input, trace, settings = trace_dir / f"{name}.input", trace_dir / f"{name}.trace", trace_dir / f"{name}.Settings.ini"
            write_random_input(player_input, seed, options.updates)
            if options.input_burst and name == "host":
                update = options.input_burst
                motion = [f"{update} m 0 {300 + step % 40 + 0.34765625} 200.15625 1.0390625 -0.5078125" for step in range(2000)]
                sticks = [f"{update} j a 0 {step % 2} {step * 97 % 65536 - 32768}" for step in range(4000)]
                burst = motion + sticks + [line for step in range(50) for line in (motion[step], f"{update} w 0 {1 if step % 2 else -1}")]
                lines = player_input.read_text().splitlines() + burst
                # Stable, so the lines of each update stay in the order they came in.
                player_input.write_text("\n".join(sorted(lines, key=lambda line: int(line.split()[0]))) + "\n")
            write_test_settings(settings)
            if name == "joiner" and options.joiner_setting:
                changed = {setting.split("=")[0].strip() for setting in options.joiner_setting}
                lines = [line for line in settings.read_text().splitlines() if line.split("=")[0].strip() not in changed]
                # The first line is the class name, which the settings have to come after.
                lines[1:1] = [f"\t{setting.strip()}" for setting in options.joiner_setting]
                settings.write_text("\n".join(lines) + "\n")
            trace.unlink(missing_ok=True)
            traces.append(trace)
            args = [exe, "-activity", *options.activity, "-sim-updates", str(options.updates), "-quit-when-over", "-input-replay", str(player_input), "-determinism-record", str(trace), *net_args, "-net-no-stats"]
            latency = options.joiner_latency if name == "joiner" and options.joiner_latency is not None else options.latency
            args += ["-net-latency", str(latency), "-net-loss", str(options.loss), "-net-bandwidth", str(options.bandwidth)] + (["-net-delay", str(options.delay)] if options.delay else [])
            if options.jitter:
                args += ["-net-jitter", str(options.jitter)]
            if options.spike:
                args += ["-net-spike", *map(str, options.spike)]
            if options.host_hitch and name == "host":
                args += ["-net-hitch", str(options.host_hitch)]
            if options.host_slow and name == "host":
                args += ["-net-slow", str(options.host_slow)]
            if options.receive_buffer:
                args += ["-net-receive-buffer", str(options.receive_buffer)]
            if options.attack and name == "host":
                args += ["-net-attack", options.attack]
            if options.force_resync and name == "host":
                args += ["-net-force-resync", str(options.force_resync)]
            if options.force_desync and name == "joiner":
                args += ["-net-force-desync", str(options.force_desync)]
            if options.fog:
                args.append("-fog-of-war")
            if not options.windowed:
                args.append("-headless")
            args += MACOS_ARGS
            if options.real_time:
                args.append("-real-time")
            # The detail log lets through the waits over 25 ms, which the report on the delay goes by.
            net_log = {"CCCP_NET_LOG": "1"} if options.real_time else {}
            if explicit_roster:
                net_log["CCCP_NET_TEST_LOG"] = str(logs[name])
            # Pipe buffers can fill while the parent waits for another process.
            reports.append(cleanup.enter_context((trace_dir / f"{name}.stderr").open("w+", errors="replace")))
            process = subprocess.Popen(args, stderr=reports[-1], env={**os.environ, "CCCP_SETTINGSPATH": str(settings), "CCCP_LOBBY_SERVER": "-", **net_log})
            processes.append(process)
            cleanup.callback(stop_process, process)

        failed = False
        deadline = time.monotonic() + options.timeout
        timed_out = False
        while None in [process.poll() for process in processes]:
            timed_out = time.monotonic() >= deadline
            if timed_out or (not options.attack and any(process.returncode for process in processes)):
                for process in processes:
                    stop_process(process)
                break
            time.sleep(0.05)
        if timed_out:
            print(f"The group timed out after {options.timeout} seconds.")
            failed = True
        for name, process, stderr in zip(names, processes, reports):
            stderr.seek(0)
            report = stderr.read()
            detail = ("Lockstep timing", "Lockstep wait", "Lockstep delay")
            report = "\n".join(line for line in report.splitlines() if ("Lockstep" in line or "break" in line or "seconds" in line) and not any(kind in line for kind in detail))
            print(f"{name}: exit code {process.returncode}\n{report}")
            failed = failed or process.returncode != 0

        if options.attack:
            return attack_verdict(options.attack, processes, timed_out, logs, log_starts)

        # Players send these in when something goes wrong, so each machine has to have written its own, with this game last in it.
        host_samples = None
        group_logs = []
        for name, log in logs.items():
            log_bytes = log.read_bytes() if log.exists() else b""
            # The game starts a log over once it is past 5 MB, and then all of it is this run's.
            last_game = log_bytes[log_starts[name] if len(log_bytes) >= log_starts[name] else 0:].decode(errors="replace")
            if explicit_roster and f"playing as player {names.index(name) + 1}." not in last_game:
                print(f"{name} did not play its assigned slot.")
                failed = True
            if explicit_roster:
                group_logs.append(last_game)
                if DELAY.findall(last_game) != DELAY.findall(group_logs[0]):
                    print(f"{name} applied a different sequence of delay changes.")
                    failed = True
                if options.delay and (DELAY.search(last_game) or any(int(delay) != min(30, max(1, options.delay))
                                                                    for _, delay, _ in TIMING.findall(last_game))):
                    print(f"{name} changed the fixed delay.")
                    failed = True
                compared = re.search(r"ran (\d+) updates, (\d+) state hashes matched", last_game)
                if not compared or int(compared[1]) <= 0 or compared[1] != compared[2]:
                    print(f"{name} did not verify every state hash.")
                    failed = True
                elif int(compared[1]) != options.updates and "Lockstep: activity completed." not in last_game:
                    print(f"{name} stopped after {compared[1]} of {options.updates} updates.")
                    failed = True
                games = split_games(last_game)
                samples = read_game(games[-1])[0] if games else {}
                if name == "host":
                    host_samples = samples
                expected = {f"player {i + 1}" for i in range(options.players)}
                if samples != host_samples or any(set(sample) != expected for sample in samples.values()):
                    print(f"{name} logged different or missing player inputs.")
                    failed = True
                sent = re.search(r"(\d+) of (\d+) datagrams were thrown away", last_game)
                if not sent or not int(sent[2]) or (options.loss * int(sent[2]) >= 2000 and not int(sent[1])):
                    print(f"{name} did not exercise the requested network conditions.")
                    failed = True
            if "=== Lockstep:" not in last_game or "Lockstep: ran " not in last_game or (options.updates >= 60 and "Lockstep timing:" not in last_game):
                print(f"The {name}'s {log} doesn't have this game in it.")
                failed = True
            elif options.real_time or options.windowed:
                print("\n".join(report_lines(name, last_game, options.spike)))
            if "was too long to send" in last_game:
                print(f"The {name} had a message that was too long to send.")
                failed = True
            # The player who waits is told why. A host 20 ms slower per update falls behind, and only the joiner waits; a lag spike is never the other PC's fault.
            if options.real_time and options.host_slow and options.host_slow >= 20 and name == "joiner" and ("PC can't keep up" not in last_game or "connection unstable" in last_game):
                print(f"The joiner wasn't told that the slow host's PC can't keep up: {re.findall(r'Lockstep lag:.*', last_game)}")
                failed = True
            if options.real_time and options.spike and not options.host_slow and "PC can't keep up" in last_game:
                print(f"The {name} blamed the other PC for a lag spike: {re.findall(r'Lockstep lag:.*', last_game)}")
                failed = True
            # The game keeps every datagram within what a connection is sure to carry.
            if "Lockstep: ran " in last_game:
                sizes = re.findall(r"Lockstep: largest datagram sent (\d+) bytes, (\d+) messages split\.", last_game)
                if not sizes:
                    print(f"The {name}'s {log} has no datagram size line.")
                    failed = True
                elif int(sizes[-1][0]) > 1200:
                    print(f"The {name} sent a datagram of {sizes[-1][0]} bytes.")
                    failed = True
                else:
                    print(f"The {name}'s largest datagram was {sizes[-1][0]} bytes, {sizes[-1][1]} messages split.")

        if explicit_roster and not failed:
            paths = delivery_times(group_logs)
            expected = {(origin, destination) for origin in range(1, options.players + 1)
                        for destination in range(1, options.players + 1) if (origin, destination) != (1, 1)}
            if options.updates > 30 and (set(paths) != expected or any(min(samples) < 0 for samples in paths.values())):
                print("Missing or negative input delivery timings.")
                failed = True
            upload = UPLOAD.search(group_logs[0])
            waits = {(int(local), int(peer)) for game in group_logs for local, _, peer in LINK.findall(game)}
            if not upload or int(upload[1]) <= 0 or waits != {path for path in expected if 1 in path}:
                print("Incomplete host upload or per-link waits.")
                failed = True
            if options.real_time or options.windowed:
                for line in delivery_lines(paths):
                    print(line)

        if using_default_seeds:
            assert options.input_seeds == list(range(1, options.players + 1))
        records = [trace.read_text().splitlines() if trace.exists() else [] for trace in traces]
        corrections = [sum("Lockstep correction" in line for line in trace) for trace in records]
        if any(corrections):
            print(f"Corrections per player {corrections}. Comparing from the last correction.")
            failed |= len(set(corrections)) != 1
            if not (options.force_desync or options.force_resync):
                print("They stopped matching without being made to.")
                failed = True
            elif options.force_desync and max(corrections) > 1:
                print("The joiner had to be corrected again after the forced desync.")
                failed = True
            records = [trace[max(i for i, line in enumerate(trace) if "Lockstep correction" in line):] if count else trace
                       for trace, count in zip(records, corrections)]
        if not check_traces(records, options.players):
            failed = True
            difference = next((i for i, lines in enumerate(zip(*records)) if len(set(lines)) > 1), min(map(len, records)))
            print(f"Traces incomplete or different at checkpoint {difference + 1}.")
            for name, trace in zip(names, records):
                print(f"  {name} ({len(trace)} checkpoints): {trace[difference] if difference < len(trace) else 'nothing'}")
        else:
            print(f"The {len(records)} traces match, all {len(records[0])} checkpoints.")

    print("FAILED" if failed else "All players stayed in sync.")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
