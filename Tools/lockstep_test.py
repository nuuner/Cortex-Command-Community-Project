#!/usr/bin/env python3
"""Checks that two to four instances of the game stay in sync when playing in lockstep over the network.

A host and guests are run on this machine, each with a random player mashing their keyboard and waving their mouse about.
Each of them records a trace of determinism checkpoints, and all traces have to come out the same. The game also compares state hashes between players as it goes.

Run this from the game's working directory. For example:
    python Tools/lockstep_test.py
    python Tools/lockstep_test.py --activity GAScripted Duel "Ketanot Hills" --updates 3000 --windowed
    python Tools/lockstep_test.py --activity GAScripted "Bunker Breach" "Zekarra Mining Outpost" --fog --updates 3000
    python Tools/lockstep_test.py --real-time --latency 150 --jitter 30 --spike 1800 150 1 --updates 3600
    python Tools/lockstep_test.py --players 4 --activity GAScripted "Skirmish Defense" "Ketanot Hills" --drop 2 300 --drop 3 300 --updates 900
    python Tools/lockstep_test.py --players 2 --teams 2 2 --activity GAScripted "Wave Defense" "Ketanot Hills" --drop 2 300 --updates 900
    python Tools/lockstep_test.py --players 4 --activity GAScripted "Skirmish Defense" "Ketanot Hills" --drop 2 300 --updates 900
    python Tools/lockstep_test.py --players 4 --teams 1 1 2 2 --activity GAScripted "Brain vs Brain" "Fredeleig Bunkers" --drop 2 300 --updates 900
    python Tools/lockstep_test.py --players 2 --force-desync 301 --desync-slots 2
    python Tools/lockstep_test.py --players 2 --force-desync 105 --terrain-case live:foreground:2 --bandwidth 256 --updates 355
    python Tools/lockstep_test.py --players 4 --activity GAScripted "Skirmish Defense" "Ketanot Hills" --force-desync 301 --desync-slots 2 4 --loss 3
    python Tools/lockstep_test.py --players 4 --teams 1 2 3 4 --activity GAScripted "Skirmish Defense" "Ketanot Hills" --force-gold-desync 301 --desync-slots 3 --updates 900
    python Tools/lockstep_test.py --players 3 --activity GAScripted "Skirmish Defense" "Ketanot Hills" --fog --force-fog-desync 301 --desync-slots 3
    python Tools/lockstep_test.py --players 3 --activity GAScripted "Skirmish Defense" "Ketanot Hills" --force-desync 301 --fail-correction
    python Tools/lockstep_test.py --players 3 --activity GAScripted "Skirmish Defense" "Ketanot Hills" --force-resync 302 --fail-host-verification
    python Tools/lockstep_test.py --players 3 --activity GAScripted "Skirmish Defense" "Ketanot Hills" --force-resync 302 --bandwidth 512
    python Tools/lockstep_test.py --players 4 --activity GAScripted "Skirmish Defense" "Ketanot Hills" --force-resync 302 --drop-during-rebuild 3
    python Tools/lockstep_test.py --players 3 --activity GAScripted "Skirmish Defense" "Ketanot Hills" --force-resync 302 --fail-rebuild 3
"""

import argparse
from collections import namedtuple
from contextlib import ExitStack
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

from compare_lockstep_logs import compare, read_game, split_games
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


def check_drop(options, logs, traces, stopped):
    """Observe actual player and team state on both sides of each removal boundary."""
    drops = dict(options.drop)
    survivors = set(range(1, options.players + 1)) - drops.keys()
    assert stopped == drops.keys(), f"Missing drop progress markers for {drops.keys() - stopped}"
    if 1 in stopped:
        assert all("Lost the connection to the host." in log and "DESYNC" not in log for log in logs[1:]), "Guest did not report host loss"
        for log in logs[1:]:
            timeout = re.search(r"Lockstep timeout: update \d+ loading false silent true stalled \w+ waited (\d+) ms", log)
            total = re.search(r"updates waited for the other player's input, for (\d+) ms in total", log)
            assert timeout and total and int(total[1]) >= int(timeout[1]) > 0, "Missing terminal wait in guest stats"
        assert traces[0] and all(trace[:len(traces[0])] == traces[0] for trace in traces[1:]), "Diverged before host loss"
        print("All guests stopped on host loss.")
        return
    observations = re.compile(r"Lockstep roster: (\d+) (before|after|final) (\d+) (\d+) (\d+) (.*)")
    states = observations.findall(logs[0])
    assert states and states[-1][1] == "final", "Missing removal or final state"
    for slot in survivors:
        assert observations.findall(logs[slot - 1]) == states, f"P{slot} saw different player/team state"
        assert traces[slot - 1] == traces[0], f"P{slot} diverged"
    for slot in stopped:
        prefix = traces[slot - 1]
        assert prefix and prefix == traces[0][:len(prefix)], f"P{slot} diverged before leaving"

    Player = namedtuple("Player", "active human team owner held waiting brain actor device")
    Team = namedtuple("Team", "active cpu brains deliveries funds free_brains")
    active = survivors | stopped
    removed = {}
    retained = {}
    before = None
    for tick, phase, editing, humans, count, detail in states:
        fields = dict(row.split("=") for row in detail.split())
        players = {p: Player(*map(int, fields[f"P{p}"].split(","))) for p in range(1, 5)}
        teams = {t: Team(*map(int, fields[f"T{t}"].split(","))) for t in range(1, 5)}
        present = {slot for slot, state in players.items() if state.active}
        playing = {options.teams[p - 1] for p in present}
        assert present == {slot for slot, state in players.items() if state.human}
        assert len(present) == int(humans) and sum(team.active for team in teams.values()) == int(count)
        assert all(players[p].team == options.teams[p - 1] and players[p].owner == p for p in present)
        assert all(teams[t].active for t in playing)
        assert all(players[p].device for p in present), "Survivor switched virtual devices"
        for slot in stopped - present:
            state = players[slot]
            assert not (state.owner or state.held or state.waiting or state.brain or state.actor), f"P{slot} retained controls, editor or assignment"
        if phase == "before":
            assert present == active and before is None
            before = (tick, players, teams, editing)
        elif phase == "after":
            assert before and before[0] == tick and present < active
            _, old_players, old_teams, was_editing = before
            for slot in sorted(active - present):
                assert slot in drops and int(tick) > drops[slot]
                assert old_players[slot].held, f"P{slot} was not holding input"
                if options.activity[1] == "Brain vs Brain":
                    assert was_editing == "1" and old_players[slot].waiting, "Not waiting for the departing editor"
                for observer in survivors:
                    assert logs[observer - 1].count(f"Lockstep removed: P{slot} at ") == 1
                    assert f"Lockstep removed: P{slot} at {tick}. P{slot} timed out." in logs[observer - 1]
                removed[slot] = int(tick)
            for team, state in old_teams.items():
                if state.cpu or team in playing:
                    assert teams[team][:-1] == state[:-1], f"Team {team} lost resources"
                    left = sum(options.teams[p - 1] == team for p in active - present)
                    if left and options.activity[1] in ("Brain vs Brain", "Wave Defense"):
                        assert state.brains > left, "Brain preservation was not exercised"
                        retained[team] = state.brains
                        if options.activity[1] == "Wave Defense":
                            assert teams[team].free_brains == state.free_brains + left, "Former player's brain did not return to AI"
                elif state.active:
                    if options.activity[1] == "Skirmish Defense":
                        assert state.brains and state.deliveries, "Missing brain or queued delivery before elimination"
                    assert not teams[team].active and not teams[team].deliveries, f"Team {team} still active or has deliveries"
            active, before = present, None
        else:
            assert present == active == survivors and removed and before is None
            if options.activity[1] == "Duel" and survivors == {1} and int(tick) == max(removed.values()):
                # Removing the last opposing team can win Duel on that same update.
                assert int(count) == 1 and "Lockstep: activity completed." in logs[0]
                assert f"Lockstep: ran {tick} updates," in logs[0]
            else:
                assert int(tick) > max(removed.values())
            if options.activity[1] in ("Brain vs Brain", "Skirmish Defense"):
                assert editing == "0" and all(players[p].brain for p in present), "Survivors did not start play with brains"
            for team in playing & retained.keys():
                assert teams[team].brains == retained[team] and teams[team].free_brains > 0, "Unassigned team brain was lost"
            if options.activity[1] == "Wave Defense":
                assert teams[1].active and teams[1].cpu, "Lost the CPU opponent"
            for team in set(options.teams) - playing:
                assert not teams[team].active and not teams[team].brains, f"Abandoned team {team} still has a brain"
    for update in set(drops.values()):
        assert len({removed[p] for p in stopped if drops[p] == update}) == 1, "Simultaneous exits split across ticks"
    print(f"Departures {removed}, survivors {sorted(survivors)} through update {tick}.")


def check_recovery(options, logs, records, stopped):
    """Compare before the injected fault and from the verified boundary through the final full state."""
    expected = set(dict(options.drop))
    if options.drop_during_rebuild:
        expected.add(options.drop_during_rebuild)
    for guest in options.fail_rebuild:
        expected.add(guest)
        assert logs[guest - 1].count("Lockstep failed rebuild verification") == 2
        if options.malformed_reply:
            assert logs[0].count(f"Lockstep invalid recovery reply from P{guest}.") == 2
            assert not any("Host verification failed" in log for log in logs)
    assert stopped == expected, f"Departures {stopped} instead of {expected}"
    resumed = re.compile(r"Lockstep resumed: epoch (\d+) update (\d+) hash ([0-9a-f]{16})")
    result = resumed.findall(logs[0])
    repeated = bool(options.live_terrain and options.force_desync)
    assert len(result) == 1 + repeated, f"Unexpected group recoveries {result}"
    epoch, boundary, digest = result[-1]
    rebuild = bool(options.force_resync or options.force_gold_desync or options.fail_correction)
    assert int(epoch) == int(rebuild), f"Unexpected epoch {epoch}"
    repairs = re.findall(r"Lockstep repair: update (\d+) type (\w+) reason ([\w-]+) duration (\d+) ms", logs[0])
    assert [r[0] for r in repairs] == [r[1] for r in result], repairs
    _, kind, reason, _ = repairs[-1]
    assert (kind == "rebuild") == rebuild, repairs
    if repeated:
        # The second repair must complete inside the 90-update object cooldown.
        first = int(result[0][1])
        assert result[0][0] == "0" and repairs[0][1] == "patch" and first < 120 and int(boundary) - first < 90, repairs
        between = [[row for row in trace if first < int(row.split()[0]) < 120] for trace in records]
        assert between[0] and all(segment == between[0] for segment in between)
    if options.live_terrain and not rebuild:
        assert (kind, reason) == ("tiles", "hash-mismatch"), repairs
    if options.force_resync:
        assert reason == "forced", repairs
    if not options.force_resync and options.mesh_case != "reconnect":
        divergent = {int(p) for p in re.findall(r"Lockstep mismatch: P(\d)", logs[0])}
        assert divergent == set(options.desync_slots), f"Unexpected divergent guests {divergent}"
    fault = options.force_desync or options.force_fog_desync or options.force_gold_desync or options.force_resync or 120
    assert int(boundary) >= fault

    def before(trace):
        return [line for line in trace if int(line.split()[0]) < fault]

    prefix = before(records[0])
    assert prefix
    traces = []
    for slot, (log, trace) in enumerate(zip(logs, records), 1):
        if slot in stopped:
            continue
        assert before(trace) == prefix, f"P{slot} diverged before fault"
        assert resumed.findall(log) == result, f"P{slot} resumed differently"
        kinds = re.findall(r"Lockstep repair: update (\d+) type (\w+)", log)
        assert kinds == [r[:2] for r in repairs], f"P{slot} classified repairs differently: {kinds}"
        if options.live_terrain:
            terrain_log = log.split("Lockstep resumed:", 1)[-1] if repeated else log
            if slot > 1:
                assert "Lockstep live P1 tiles " not in log, f"P{slot} claimed a host transfer"
                if slot not in options.desync_slots:
                    assert f"Lockstep live P{slot} tiles " not in log, f"P{slot} received unnecessary tiles"
            else:
                sent = re.findall(r"Lockstep live P1 tiles [1-9]\d* sent to P(\d)", terrain_log)
                assert sorted(map(int, sent)) == sorted(options.desync_slots), sent
            outcome = "rebuilt" if rebuild else "verified"
            assert f"Lockstep live P{slot} {outcome}" in log, f"P{slot} missing final {outcome} outcome"
        for departed in (options.drop_during_rebuild, *options.fail_rebuild):
            if departed:
                assert f"Lockstep removed: P{departed} at {boundary}." in log
        if rebuild:
            cpus = re.findall(r"Lockstep CPUs: (.*)", log)
            assert len(cpus) >= 2 and len(set(cpus)) == 1, f"P{slot} changed CPU teams or skills on rebuild: {cpus}"
            if options.two_cpus:
                assert cpus[0] == "12 3 35 99", cpus
            # Check every post-rebuild frame, including the original delay gap.
            # Each survivor receives every other origin once.
            received = re.findall(r"Lockstep receive: (\d+) (\d+) P(\d+)", log.split("Lockstep resumed:")[-1])
            assert all(e == epoch and int(t) >= int(boundary) for e, t, _ in received)
            last = int(re.search(r"ran (\d+) updates", log)[1])
            for sender in range(1, options.players + 1):
                if sender == slot:
                    continue
                ticks = [int(t) for _, t, player in received if int(player) == sender and int(t) <= last]
                expected_ticks = [] if sender in stopped else list(range(int(boundary), last + 1))
                assert ticks == expected_ticks, f"Wrong replay for P{sender} at P{slot}"
        if options.force_gold_desync:
            assert "Lockstep received correction" not in log, "Gold differences must skip object correction"
            assert ("the gold differs from the host's" in log) == (slot in options.desync_slots)
        elif not options.force_resync and options.mesh_case != "reconnect" and slot > 1:
            assert ("Lockstep received correction" in log) == (slot in options.desync_slots)
        if options.force_fog_desync and slot in options.desync_slots:
            assert re.search(r"copied [1-9]\d* tiles", log)
        if 0 < options.bandwidth <= 512 and rebuild:
            assert re.search(r"Lockstep recovery heartbeats: [1-9]\d*", log)
        markers = [i for i, line in enumerate(trace) if line.endswith(" Lockstep correction")]
        assert [trace[i].split()[0] for i in markers] == [r[1] for r in result]
        after = trace[markers[-1]:]
        assert any(" Activity updated - " in line and int(line.split()[0]) > int(boundary) for line in after)
        traces.append(after)
    if options.force_gold_desync:
        assert logs[0].count("Lockstep: rebuilding games from this one") == 1
        assert all(post and post == traces[0] for post in traces)
    print(f"Verified epoch {epoch} at update {boundary}, hash {digest}, {len(traces)} survivors.")
    return traces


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
    parser.add_argument("--mesh-case", choices=("switch", "partial-drop", "conflict", "terminal-drop", "release-drop", "lone-host", "reconnect"),
                        help="exercise a mesh fault with an explicit roster")
    parser.add_argument("--drop", nargs=2, type=int, action="append", default=[], metavar=("SLOT", "UPDATE"), help="stop a guest after an update (repeatable), or stop P1 to test host loss")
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
    parser.add_argument("--two-cpus", action="store_true", help="rebuild Skirmish Defense with different AI skills on teams 3 and 4")
    parser.add_argument("--force-resync", type=int, metavar="UPDATE", help="have the host rebuild both games from its own at this sim update, as it does when the joiner can't be corrected with less")
    parser.add_argument("--force-desync", type=int, metavar="UPDATE", help="have the joiner throw its simulation off at this sim update, for the two to find out and recover from")
    parser.add_argument("--desync-slots", nargs="+", type=int, metavar="SLOT", help="guests to disturb (default: P2)")
    parser.add_argument("--force-fog-desync", type=int, metavar="UPDATE", help="change only P2's team's fog on the selected guests")
    parser.add_argument("--force-gold-desync", type=int, metavar="UPDATE", help="change a team's gold on the selected guests to force a shared rebuild")
    parser.add_argument("--drop-during-rebuild", type=int, metavar="SLOT", help="kill this guest while receiving the host snapshot")
    parser.add_argument("--fail-rebuild", action="append", default=[], type=int, metavar="SLOT", help="fail a guest through the retry limit (repeat for group abort)")
    parser.add_argument("--malformed-reply", action="store_true", help="send a truncated recovery reply from the --fail-rebuild guest")
    parser.add_argument("--fail-correction", action="store_true", help="fail a guest's correction verification to exercise rebuild fallback")
    parser.add_argument("--fail-host-verification", action="store_true", help="require the host to stop after failing its own verification")
    parser.add_argument("--input-burst", type=int, metavar="UPDATE", help="give the host a long wait's worth of input in this one sim update, as it gets after a wait: mouse movement in a row, gamepad stick movement, then mouse movement between wheel turns, which takes more than one packet to send")
    parser.add_argument("--fog", action="store_true", help="play with fog of war, which has the actors reveal the map with random sight rays")
    parser.add_argument("--joiner-setting", action="append", default=[], metavar="'NAME = VALUE'", help="give the joiner this setting where the host keeps its own, as two players' machines can be set differently; can be given more than once")
    parser.add_argument("--windowed", action="store_true", help="run both with the game window, audio and real time pacing, instead of headless")
    parser.add_argument("--real-time", action="store_true", help="keep both to real time without a window, so that how long they wait for each other means something, and report on their input delay and waits")
    parser.add_argument("--trace-dir", type=Path, help="where to keep the inputs and traces, instead of a temporary directory")
    parser.add_argument("--timeout", type=int, default=600, help="how many seconds the group can take (default: %(default)s)")
    parser.add_argument("--attack", choices=ATTACKS, help="have the host attack the joiner through a correction, as a modified game could, and check that the attack leaves no file behind instead of comparing the traces")
    parser.add_argument("--benchmark-baseline", action="store_true", help=argparse.SUPPRESS)
    parser.add_argument("--terrain-burst", action="store_true", help="drop pair state packets at updates 180-182 on both sides")
    parser.add_argument("--terrain-case", metavar="PHASE:LAYER:SLOT", help="change one terrain pixel during launch or live play")
    options = parser.parse_args()
    explicit_roster = options.players is not None or options.teams is not None or bool(options.drop)
    if options.mesh_case:
        minimum = 2 if options.mesh_case in ("terminal-drop", "release-drop", "lone-host", "reconnect") else 3
        if not options.players or options.players < minimum or options.drop or options.attack:
            parser.error(f"--mesh-case {options.mesh_case} needs at least {minimum} explicit --players and no other drop or attack")
        options.delay = options.delay or 5
        if options.mesh_case == "switch":
            options.input_burst = options.input_burst or 120
        if options.mesh_case == "partial-drop":
            options.drop = [(2, 300)]
        if options.mesh_case in ("lone-host", "release-drop"):
            if options.players != 2 or options.activity[1] != "Wave Defense":
                parser.error(f"--mesh-case {options.mesh_case} needs two players on Wave Defense")
        if options.mesh_case == "lone-host":
            options.drop = [(2, 600)]
    options.players = options.players or 2
    options.live_terrain = None
    terrain_slot = None
    if options.terrain_case:
        case = re.fullmatch(r"(launch|live):(material|foreground|background):([1-4])", options.terrain_case)
        if not case or int(case[3]) > options.players:
            parser.error("expected launch|live:material|foreground|background:participating slot")
        terrain_slot = int(case[3])
        if case[1] == "live":
            options.live_terrain = case[2]
            if options.force_desync and (not explicit_roster or options.players != 2 or terrain_slot != 2 or
                                         not 90 < options.force_desync < 120 or options.fail_correction or options.fail_host_verification):
                parser.error("a preceding object fault needs --players 2 and a guest fault between updates 91 and 119")
            if options.desync_slots or options.force_resync or options.force_fog_desync or options.force_gold_desync:
                parser.error("use the live terrain slot as the fault target")
    options.teams = options.teams or list(range(1, options.players + 1))
    if options.two_cpus and (not explicit_roster or options.activity[1] != "Skirmish Defense" or
                             not options.force_resync or max(options.teams) > 2):
        parser.error("--two-cpus needs Skirmish Defense, explicit players on teams 1 or 2 and --force-resync")
    drops = dict(options.drop)
    if len(drops) != len(options.drop) or any(not 1 <= p <= options.players or not 1 <= u < options.updates for p, u in drops.items()):
        parser.error("drop each player at most once, before the final update")
    if 1 in drops and len(drops) != 1:
        parser.error("test host loss separately from guest departures")
    using_default_seeds = options.input_seeds is None
    if using_default_seeds:
        options.input_seeds = [slot + 1 for slot in range(options.players)]
    if len(options.teams) != options.players or len(options.input_seeds) != options.players:
        parser.error("give one team and one input seed per player")
    recovery = bool(options.live_terrain or options.force_resync or options.force_desync or options.force_fog_desync or options.force_gold_desync or options.fail_correction)
    if options.malformed_reply and not options.fail_rebuild:
        parser.error("--malformed-reply requires --fail-rebuild SLOT")
    if any(not options.force_resync or not 1 < guest <= options.players for guest in options.fail_rebuild):
        parser.error("--fail-rebuild requires an active guest and --force-resync")
    if len(set(options.fail_rebuild)) != len(options.fail_rebuild) or options.drop_during_rebuild in options.fail_rebuild:
        parser.error("rebuild faults require distinct guests")
    group_abort = options.fail_host_verification or len(options.fail_rebuild) >= 2
    conflict = options.mesh_case == "conflict"
    terminal = options.mesh_case == "terminal-drop"
    release_drop = options.mesh_case == "release-drop"
    if options.desync_slots or options.drop_during_rebuild is not None or options.fail_rebuild or options.fail_correction or options.fail_host_verification:
        if not explicit_roster or not recovery:
            parser.error("group recovery tests require --players and a forced fault")
    guests = set(range(2, options.players + 1))
    if options.live_terrain:
        options.desync_slots = sorted(guests) if terrain_slot == 1 else [terrain_slot]
    options.desync_slots = options.desync_slots or [2]
    if not set(options.desync_slots) <= guests or (options.drop_during_rebuild is not None and
            (options.drop_during_rebuild not in guests or options.drop_during_rebuild in drops)):
        parser.error("choose active guests")
    if options.fail_correction and not (options.live_terrain or options.force_desync or options.force_fog_desync or options.mesh_case == "reconnect"):
        parser.error("--fail-correction requires reconnect or an object, fog or live terrain fault")
    if options.drop_during_rebuild and not (options.force_resync or options.force_gold_desync or options.fail_correction):
        parser.error("--drop-during-rebuild requires a rebuild")
    if options.force_fog_desync:
        options.fog = True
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
            if drops:
                # A held D key on the departing keyboard, no releases or random editor actions.
                player_input.write_text("1 k 0 7 1\n" if slot in drops else "")
            else:
                write_random_input(player_input, seed, options.updates)
            if options.input_burst and name == ("joiner" if options.mesh_case == "switch" else "host"):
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
            if options.mesh_case == "reconnect" and slot == 2:
                # Hold P2's outbound traffic past the old ten-second disconnect limit.
                args += ["-net-spike", "120", "12000", "12"]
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
            if options.force_fog_desync and slot in options.desync_slots:
                args += ["-net-force-fog-desync", str(options.force_fog_desync)]
            if options.force_desync and slot in options.desync_slots:
                args += ["-net-force-desync", str(options.force_desync)]
            if options.force_gold_desync and slot in options.desync_slots:
                args += ["-net-force-gold-desync", str(options.force_gold_desync)]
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
                if options.mesh_case:
                    net_log["CCCP_NET_TEST_MESH"] = options.mesh_case
                if options.two_cpus:
                    net_log["CCCP_NET_TEST_TWO_CPUS"] = "1"
                if recovery or options.attack or release_drop or options.mesh_case == "reconnect":
                    net_log["CCCP_NET_TEST_PLAY"] = "1"
                if options.drop_during_rebuild == slot:
                    net_log["CCCP_NET_TEST_DROP_REBUILD"] = "1"
                if slot in options.fail_rebuild:
                    net_log["CCCP_NET_TEST_FAIL_REBUILD"] = "1"
                    if options.malformed_reply:
                        net_log["CCCP_NET_TEST_MALFORMED_REPLY"] = "1"
                if options.fail_correction and slot == options.desync_slots[0]:
                    net_log["CCCP_NET_TEST_FAIL_CORRECTION"] = "1"
                if options.fail_host_verification and slot == 1:
                    net_log["CCCP_NET_TEST_FAIL_HOST"] = "1"
            if drops:
                net_log["CCCP_NET_TEST_EDIT"] = str(sum(1 << (p - 1) for p in drops))
                if slot in drops:
                    net_log["CCCP_NET_TEST_DROP"] = str(drops[slot])
            # Pipe buffers can fill while the parent waits for another process.
            reports.append(cleanup.enter_context((trace_dir / f"{name}.stderr").open("w+", errors="replace")))
            env = dict(os.environ, CCCP_SETTINGSPATH=str(settings), CCCP_LOBBY_SERVER="-")
            env.pop("CCCP_NET_TEST_MESH", None)
            env.pop("CCCP_NET_TEST_TERRAIN", None)
            if options.terrain_burst:
                env["CCCP_NET_TEST_TERRAIN_BURST"] = "1"
            if slot == terrain_slot:
                env["CCCP_NET_TEST_TERRAIN"] = options.terrain_case.rsplit(":", 1)[0]
            if name == "host" and options.activity[1] == "Bunker Breach":
                env["CCCP_NET_TEST_PATH_COSTS"] = "1"
            process = subprocess.Popen(args, stderr=reports[-1], env={**env, **net_log})
            processes.append(process)
            cleanup.callback(stop_process, process)

        failed = False
        deadline = time.monotonic() + options.timeout
        timed_out = False
        stopped = set()
        markers = drops
        if terminal or release_drop:
            markers = {2: options.updates if terminal else 0}
        while None in [process.poll() for process in processes]:
            for slot in markers.keys() - stopped:
                name = names[slot - 1]
                marker = f"Lockstep progress: {markers[slot]}".encode()
                if logs[name].exists() and marker in logs[name].read_bytes()[log_starts[name]:].splitlines():
                    assert processes[slot - 1].poll() is None
                    stop_process(processes[slot - 1])
                    stopped.add(slot)
            slot = options.drop_during_rebuild
            if slot and slot not in stopped:
                name = names[slot - 1]
                if logs[name].exists() and b"Lockstep receiving rebuild" in logs[name].read_bytes()[log_starts[name]:]:
                    assert processes[slot - 1].poll() is None
                    stop_process(processes[slot - 1])
                    stopped.add(slot)
            timed_out = time.monotonic() >= deadline
            expect_success = not options.attack and not group_abort and not conflict and 1 not in stopped
            if timed_out or (expect_success and any(p.returncode for i, p in enumerate(processes, 1)
                                                     if i not in stopped and i not in options.fail_rebuild)):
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
            if name == "host" and options.activity[1] == "Bunker Breach" and process.returncode == 0:
                assert "initial and team door path costs verified" in report, report
            detail = ("Lockstep timing", "Lockstep wait", "Lockstep delay")
            report = "\n".join(line for line in report.splitlines() if ("Lockstep" in line or "break" in line or "seconds" in line) and not any(kind in line for kind in detail))
            print(f"{name}: exit code {process.returncode}\n{report}")
            if not group_abort and names.index(name) + 1 in options.fail_rebuild:
                assert process.returncode == 1 and "removed you" in report
                stopped.add(names.index(name) + 1)
            if names.index(name) + 1 not in stopped:
                failed |= process.returncode != (1 if 1 in stopped else 0)

        if group_abort or conflict:
            assert not timed_out and stopped == ({options.drop_during_rebuild} if options.drop_during_rebuild else set())
            # Compare the actual deterministic prefix before the forced fault.
            fault = 120 if conflict or options.live_terrain else options.force_resync or options.force_desync or options.force_gold_desync or options.force_fog_desync
            prefix = None
            for slot, (name, log) in enumerate(logs.items(), 1):
                game = log.read_bytes()[log_starts[name]:]
                complete = traces[slot - 1].read_text().rpartition("\n")[0]
                trace = [line for line in complete.splitlines() if int(line.split()[0]) < fault]
                if prefix is None:
                    prefix = trace
                assert b"Lockstep resumed:" not in game
                if slot in stopped:
                    # Killing the process can leave the end of the last pre-fault tick buffered.
                    assert trace and trace == prefix[:len(trace)], f"P{slot} diverged before leaving"
                    assert b"Lockstep receiving rebuild" in game
                    continue
                assert trace and trace == prefix, f"P{slot} diverged before fault"
                assert processes[slot - 1].returncode == 1, name
                if conflict:
                    assert b"Input digest mismatch" in game and b"Lockstep mismatch:" not in game, name
                    assert game.count(b"Lockstep chat: player 2: conflict") == (slot == 3)
                    if slot == 1:
                        assert b"Simulation hashes agree." in game
                else:
                    if slot in options.fail_rebuild:
                        assert game.count(b"Lockstep failed rebuild verification") == 2
                    assert b"Host verification failed" in game, name
                    failed = re.findall(rb"Lockstep repair: update (\d+) type (\w+) reason ([\w-]+) duration (\d+) ms outcome failed", game)
                    assert len(failed) == 1 and int(failed[0][0]) >= fault, (name, failed)
                    if slot == 1:
                        expected = b"guest-verification-failed" if len(options.fail_rebuild) >= 2 else b"host-verification-failed"
                        assert failed[0][2] == expected, failed
                        if options.force_resync:
                            assert failed[0][1] == b"rebuild", failed
            print("Chat conflict stopped play with equal simulation hashes." if conflict else
                  "Host verification failed. All remaining processes stopped without resuming.")
            return 0
        if options.attack:
            return attack_verdict(options.attack, processes, timed_out, logs, log_starts)

        # Players send these in when something goes wrong, so each machine has to have written its own, with this game last in it.
        host_samples = None
        group_logs = []
        launch_hashes = set()
        verified = []
        dispatched = []
        for name, log in logs.items():
            log_bytes = log.read_bytes() if log.exists() else b""
            # The game starts a log over once it is past 5 MB, and then all of it is this run's.
            last_game = log_bytes[log_starts[name] if len(log_bytes) >= log_starts[name] else 0:].decode(errors="replace")
            slot = names.index(name) + 1
            if options.terrain_burst:
                assert all(f"Dropped pair state {tick}." in last_game for tick in range(180, 183))
            if options.terrain_case:
                assert "the match's stats are off." in last_game, "Terrain test enabled uploads"
            if options.benchmark_baseline or os.getenv("CCCP_NET_TEST_BENCHMARK"):
                assert "DESYNC" not in last_game and f"ran {options.updates} updates," in last_game
                assert "copied " not in last_game and "Lockstep launch P" not in last_game
            if options.terrain_case or (not options.drop and not options.mesh_case and not options.benchmark_baseline):
                result = re.search(rf"Launch terrain P{slot}: ((?:[0-9a-f]{{16}} ){{3}})received (\d+) verified (\d+)", last_game)
                first = re.search(r"First input dispatch (\d+)", last_game)
                assert result and first and result.end() < first.start(), f"{name} missing verification before input"
                launch_hashes.add(result[1])
                verified.append(int(result[3]))
                dispatched.append(int(first[1]))
                changed = options.terrain_case and options.terrain_case.startswith("launch:")
                expected = int(bool(changed and slot != 1 and terrain_slot in (1, slot)))
                assert int(result[2]) == expected, f"P{slot} received {result[2]} tiles, expected {expected}"
            if explicit_roster and f"playing as player {names.index(name) + 1}." not in last_game:
                print(f"{name} did not play its assigned slot.")
                failed = True
            group_logs.append(last_game)
            if explicit_roster:
                assert not re.search(rf"Lockstep receive: \d+ \d+ P{names.index(name) + 1} ", last_game), "Received own input"
                received = re.findall(r"Lockstep receive: (\d+) (\d+) P(\d)", last_game)
                assert len(received) == len(set(received)), f"{name} logged duplicate deliveries"
                if names.index(name) + 1 in stopped or 1 in stopped:
                    continue
                if DELAY.findall(last_game) != DELAY.findall(group_logs[0]):
                    print(f"{name} applied a different sequence of delay changes.")
                    failed = True
                if options.delay and (DELAY.search(last_game) or any(int(delay) != min(30, max(1, options.delay))
                                                                    for _, delay, _ in TIMING.findall(last_game))):
                    print(f"{name} changed the fixed delay.")
                    failed = True
                compared = re.search(r"ran (\d+) updates, (\d+) state hashes matched", last_game)
                # A lone host has no one to compare with after the final guest disconnects.
                alone = not terminal and len(stopped) == options.players - 1
                differences = re.search(r"Lockstep differing updates: (\d+)", last_game)
                unmatched = int(differences[1]) if differences and recovery else 0
                # Paused ticks still exchange inputs and hashes, but do not consume a simulation update.
                expected_updates = options.updates
                if options.mesh_case == "lone-host":
                    start = int(re.search(r"paused by player 2 at update (\d+)", last_game)[1])
                    removed = int(re.search(r"Lockstep removed: P2 at (\d+)", last_game)[1])
                    end = int(re.search(r"Lockstep pause ended at (\d+)", last_game)[1])
                    assert start < drops[2] < removed and end == removed + 180
                    expected_updates += end - start
                if not compared or int(compared[1]) <= 0 or (not alone and int(compared[1]) != int(compared[2]) + unmatched):
                    print(f"{name} did not verify every state hash.")
                    failed = True
                elif alone and drops and not 0 < int(compared[2]) <= max(drops.values()):
                    print(f"{name} reported invalid comparisons after the last departure.")
                    failed = True
                elif int(compared[1]) != expected_updates and ("Lockstep: activity completed." not in last_game or
                                                              options.mesh_case == "lone-host"):
                    print(f"{name} stopped after {compared[1]} of {expected_updates} updates.")
                    failed = True
                games = split_games(last_game)
                samples = read_game(games[-1])[0] if games else {}
                if name == "host":
                    host_samples = samples
                ticks = range(60, int(compared[1]) + 1, 60) if compared else ()
                removals = {int(p): int(t) for p, t in re.findall(r"Lockstep removed: P(\d) at (\d+)", last_game)}
                expected = {(0, tick): {f"player {p}" for p in range(1, options.players + 1)
                                       if p not in removals or tick < removals[p]} for tick in ticks}
                if samples != host_samples or {key: set(value) for key, value in samples.items()} != expected:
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
            if options.force_gold_desync and not explicit_roster and name == "joiner":
                if "the gold differs from the host's" not in last_game or last_game.count("rebuilt this game from the host's") != 1:
                    print("The joiner wasn't rebuilt exactly once after its gold was made to differ.")
                    failed = True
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

        if verified:
            assert len(launch_hashes) == 1, "Launch terrain differs"
            assert max(verified) <= min(dispatched), "A player dispatched while another was verifying"
            print("Launch terrain verified before input on all players.")
        if options.terrain_case and options.terrain_case.startswith("launch:"):
            _, layer, _ = options.terrain_case.split(":")
            for guest, game in enumerate(group_logs[1:], 2):
                verdict = "\n".join(compare(group_logs[0], game, last=True, guest=guest))
                status = "DIFFERENT" if terrain_slot in (1, guest) else "same"
                assert f"terrain {layer} {status}" in verdict, verdict
                assert f"Lockstep launch P{guest} tiles " in game
        if explicit_roster and not failed and not stopped:
            paths = delivery_times(group_logs)
            expected = {(origin, destination) for origin in range(1, options.players + 1)
                        for destination in range(1, options.players + 1) if origin != destination}
            if options.updates > 30 and (set(paths) != expected or any(min(samples) < 0 for samples in paths.values())):
                print("Missing or negative input delivery timings.")
                failed = True
            upload = UPLOAD.search(group_logs[0])
            waits = {(int(local), int(peer)) for game in group_logs for local, _, peer in LINK.findall(game)}
            if not upload or int(upload[1]) <= 0 or waits != expected:
                print("Incomplete host upload or per-link waits.")
                failed = True
            if options.real_time or options.windowed:
                for line in delivery_lines(paths):
                    print(line)

        if using_default_seeds:
            assert options.input_seeds == list(range(1, options.players + 1))
        records = [trace.read_text().splitlines() if trace.exists() else [] for trace in traces]
        if options.live_terrain:
            injection = re.search(rf"Injected live:{options.live_terrain} after sample (\d+)", group_logs[terrain_slot - 1])
            assert injection and int(injection[1]) == 120, "Missing live terrain fault"
            injected_at = int(injection[1])
            terrain_logs = [log.split("Lockstep resumed:", 1)[-1] for log in group_logs] if options.force_desync else group_logs
            mismatch = re.search(r"DESYNC! The machines stopped matching by update (\d+)", terrain_logs[0])
            assert mismatch, "Missed live terrain difference"
            first_bad_sample = int(mismatch[1])
            assert 0 < first_bad_sample - injected_at <= 60, first_bad_sample
            if options.live_terrain == "background":
                assert first_bad_sample == 180, first_bad_sample
            print(f"Injected {options.live_terrain} after sample {injected_at}, first differing sample {first_bad_sample}.")
            for guest in options.desync_slots:
                repair = re.search(r"copied [1-9]\d* tiles of terrain and fog at update (\d+)", terrain_logs[guest - 1])
                assert repair and int(repair[1]) >= first_bad_sample, f"P{guest} did not verify a tile correction"
            for log, trace in zip(group_logs, records):
                assert f"ran {options.updates} updates," in log
                assert sum(line.endswith(" Lockstep correction") for line in trace) == 1 + bool(options.force_desync)
            if not explicit_roster:
                prefixes = [[line for line in trace if int(line.split()[0]) < injected_at] for trace in records]
                assert prefixes[0] and prefixes[0] == prefixes[1], "Diverged before terrain fault"
        if options.mesh_case == "switch":
            switch = re.search(r"Lockstep route: P3 (direct to host|host to direct) sequence (\d+) piece 1\.", group_logs[1])
            assert switch, "P2 did not change paths during the fragmented input"
            tick = int(switch[2])
            assert group_logs[2].count(f"Lockstep receive: 0 {tick} P2 ") == 1
            assert tick == options.input_burst + options.delay
        if options.mesh_case == "partial-drop":
            tick = drops[2] + 1 + options.delay
            for slot, log in enumerate(group_logs, 1):
                if slot == 2:
                    continue
                assert log.count("Lockstep chat: player 2: last record") == 1
                assert f"Lockstep removed: P2 at {tick + 1}." in log
                assert log.count(f"Lockstep receive: 0 {tick} P2 ") == 1
            assert f"Lockstep repair: 0 {tick} P2 via P3" in group_logs[0]
            assert f"Lockstep repair: 0 {tick} P2" not in group_logs[2]
            print(f"P3 carried P2's final chat at {tick} through removal.")
        if release_drop:
            assert stopped == {2} and "Lockstep mesh:" in group_logs[1] and "Lockstep dispatch:" not in group_logs[1]
            assert group_logs[0].count("Lockstep removed: P2 at 1. P2 timed out.") == 1
            assert f"ran {options.updates} updates, 0 state hashes matched" in group_logs[0]
            del records[1], names[1]
        elif terminal:
            assert stopped == {2}
            for slot, log in enumerate(group_logs, 1):
                if slot != 2:
                    assert f"ran {options.updates} updates," in log and "Lockstep removed:" not in log
            departing = traces[1].read_text().rpartition("\n")[0].splitlines()
            assert departing and departing == records[0][:len(departing)]
            del records[1], names[1]
        elif explicit_roster and recovery:
            if drops and options.force_resync and not (options.drop_during_rebuild or options.fail_rebuild):
                for slot in stopped:
                    records[slot - 1] = traces[slot - 1].read_text().rpartition("\n")[0].splitlines()
                check_drop(options, group_logs, records, stopped)
            records = check_recovery(options, group_logs, records, stopped)
            names = [name for p, name in enumerate(names, 1) if p not in stopped]
        elif drops:
            for slot in stopped:
                # A killed process may leave one partial checkpoint in its output buffer.
                records[slot - 1] = traces[slot - 1].read_text().rpartition("\n")[0].splitlines()
            check_drop(options, group_logs, records, stopped)
            if 1 in stopped:
                return int(failed)
            records = [trace for p, trace in enumerate(records, 1) if p not in stopped]
            names = [name for p, name in enumerate(names, 1) if p not in stopped]
        corrections = [sum("Lockstep correction" in line for line in trace) for trace in records]
        if options.mesh_case == "reconnect" and not recovery:
            assert not stopped and not any(corrections)
            for log in group_logs:
                assert "Lockstep removed:" not in log and log.count("Lockstep reconnect verified") == 1
                assert "Lockstep dump at update" not in log
                assert f"ran {options.updates} updates, {options.updates} state hashes matched" in log
        elif explicit_roster and not recovery and any(corrections):
            print("Unexpected group recovery.")
            failed = True
        if any(corrections) and not explicit_roster:
            print(f"Corrections per player {corrections}. Comparing from the last correction.")
            failed |= len(set(corrections)) != 1
            if not recovery:
                print("They stopped matching without being made to.")
                failed = True
            elif (options.force_desync or options.force_gold_desync) and max(corrections) > 1:
                print("The joiner had to be corrected again after the forced desync.")
                failed = True
            records = [trace[max(i for i, line in enumerate(trace) if "Lockstep correction" in line):] if count else trace
                       for trace, count in zip(records, corrections)]
        if not check_traces(records, options.players - len(stopped)):
            failed = True
            difference = next((i for i, lines in enumerate(zip(*records)) if len(set(lines)) > 1), min(map(len, records)))
            print(f"Traces incomplete or different at checkpoint {difference + 1}.")
            for name, trace in zip(names, records):
                print(f"  {name} ({len(trace)} checkpoints): {trace[difference] if difference < len(trace) else 'nothing'}")
        else:
            if len(records) == 1:
                print(f"The host completed all {len(records[0])} checkpoints.")
            else:
                print(f"The {len(records)} traces match, all {len(records[0])} checkpoints.")

    print("FAILED" if failed else "All players stayed in sync.")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
