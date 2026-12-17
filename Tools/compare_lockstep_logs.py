#!/usr/bin/env python3
"""Compares a host's and a joiner's lockstep log (LogMultiplayerHost.txt and LogMultiplayerJoiner.txt) to tell what made
their games stop matching. For each game in the pair it prints whether the two machines' input samples matched, then
for each desync which parts of the state hash differed, and which actors differed in which values at the correction.
Logs from before alpha 12 have only the objects and the random number, and no actors.

Usage: compare_lockstep_logs.py HOST_LOG JOINER_LOG [P3_LOG [P4_LOG]] [--last]
       compare_lockstep_logs.py --self-check"""
import argparse
import re
import sys

TIME_PREFIX = re.compile(r"^\d\d:\d\d:\d\d ")
DESYNC = re.compile(r"Lockstep: DESYNC! The machines stopped matching by update (\d+)\. This one has [0-9a-f]+ \((.*)\), the other one has [0-9a-f]+\.")
PART_NAMES = ["objects", "random number", "master Lua random number", "Lua random numbers", "gold", "activity state"]
CHECKPOINT = re.compile(r"Lockstep checkpoint at update (\d+): (.*) ([0-9a-f]{16})")
ACTOR_LINE = re.compile(r"(\d+) (\S+ '.*') pos (.*)")
ACTOR_FIELDS = {"pos", "vel", "rot", "angvel", "flipped", "team", "status", "health", "aim", "ai"}


def split_games(text):
    """Splits a log into the lines of each game, without the time at their start."""
    games = []
    for line in text.splitlines():
        line = TIME_PREFIX.sub("", line, count=1)
        if line.startswith("=== Lockstep:"):
            games.append([])
        elif games:
            games[-1].append(line)
    return games


def read_parts(text):
    """Reads the parts of a DESYNC line's state hash, by name."""
    parts = {}
    for piece in text.split(", "):
        name = next((name for name in sorted(PART_NAMES, key=len, reverse=True) if piece.startswith(name + " ")), None)
        if name:
            parts[name] = piece[len(name) + 1:]
    return parts


def read_actor(line):
    """Reads an actor's dump line into its unique ID, its class and preset, and its fields' values by name."""
    match = ACTOR_LINE.fullmatch(line)
    if not match:
        return None
    fields, name = {}, None
    for word in ("pos " + match.group(3)).split(" "):
        if word in ACTOR_FIELDS:
            name = word
            fields[name] = []
        elif name:
            fields[name].append(word)
    return int(match.group(1)), match.group(2), {name: " ".join(values) for name, values in fields.items()}


def read_game(lines):
    """Reads a game's input samples, keyed by epoch and update, and its desyncs, each with the actor dump that came after it."""
    samples, update, epoch = {}, None, 0
    desyncs, loose_dumps = [], []
    in_text = False
    dump = None
    for line in lines:
        if in_text:
            in_text = line != "Lockstep end of text."
            continue
        if line.startswith("Lockstep text of "):
            in_text = True
        elif match := re.match(r"Lockstep timing: update (\d+)", line):
            # A rebuilt game counts its updates over from 0.
            epoch += update is not None and int(match.group(1)) < update
            update = int(match.group(1))
        elif (match := re.match(r"Lockstep input: (player \d+) on device \d+, (.*)", line)) and update is not None:
            samples.setdefault((epoch, update), {})[match.group(1)] = re.sub(r"(, drawn aim ahead.*|\.)$", "", match.group(2))
        elif match := DESYNC.match(line):
            desyncs.append({"update": int(match.group(1)), "parts": read_parts(match.group(2)), "checkpoints": [], "movement": None, "settles": [], "expected": {}, "truncated": set(), "dump": None})
        elif desyncs and (match := re.fullmatch(r"Lockstep movement at update (\d+):(.*)", line)):
            if int(match[1]) + 1 == desyncs[-1]["update"]:
                entries = match[2].split()
                if entries and entries[-1] == "truncated":
                    entries.pop()
                    desyncs[-1]["truncated"].add("movement")
                desyncs[-1]["movement"] = entries
        elif desyncs and (match := re.fullmatch(r"Lockstep (draws|particles) at update (\d+): (\d{1,3})( truncated)?", line)):
            if int(match[2]) + 1 == desyncs[-1]["update"]:
                field = match[1]
                desyncs[-1][field] = []
                desyncs[-1]["expected"][field] = int(match[3])
                if match[4]:
                    desyncs[-1]["truncated"].add(field)
        elif desyncs and (match := re.fullmatch(r"Lockstep (draw|particle): (.+)", line)):
            field = match[1] + "s"
            if field in desyncs[-1]:
                desyncs[-1][field].append(match[2])
        elif desyncs and line == "Lockstep settle history truncated":
            desyncs[-1]["truncated"].add("settles")
        elif desyncs and line.startswith("Lockstep settle at update "):
            desyncs[-1]["settles"].append(line.removeprefix("Lockstep settle "))
        elif (match := CHECKPOINT.fullmatch(line)) and desyncs:
            desyncs[-1]["checkpoints"].append(((int(match.group(1)), match.group(2)), match.group(3)))
        elif match := re.match(r"Lockstep dump at update (\d+):", line):
            dump = {"update": int(match.group(1)), "actors": {}}
            if desyncs and desyncs[-1]["dump"] is None:
                desyncs[-1]["dump"] = dump
            else:
                loose_dumps.append(dump)
        elif line.startswith("Lockstep actor: ") and dump is not None and (actor := read_actor(line[len("Lockstep actor: "):])):
            dump["actors"][actor[0]] = actor[1:]
    return samples, desyncs, loose_dumps


def compare_checkpoints(host, joiner):
    """Tells which checkpoint of the update before a desync differed first, from the ones each machine logged at it."""
    if not host and not joiner:
        return []
    if not host or not joiner:
        return [f"Checkpoints: only the {'host' if host else 'joiner'} logged them."]
    # A label can come more than once in an update, as each player's buy menu makes one, so the checkpoints are told apart by how many of that label came before too.
    def numbered(checkpoints):
        seen = {}
        for (update, label), value in checkpoints:
            seen[update, label] = seen.get((update, label), 0) + 1
            yield (update, label, seen[update, label]), value
    host = list(numbered(host))
    joiner_hashes = dict(numbered(joiner))
    common = [(key, value) for key, value in host if key in joiner_hashes]
    if not common:
        return ["Checkpoints: the two logged different updates."]
    differing = [key for key, value in common if joiner_hashes[key] != value]
    if not differing:
        update = common[0][0][0]
        return [f"Every checkpoint of update {update} matched. Terrain slices may reflect earlier changes."]
    # A label is a step and the part of the state checked at it, as "MOs travelled - Actors".
    step_and_part = lambda label: (label.partition(" - ")[0], label.partition(" - ")[2] or label)
    update, step = differing[0][0], step_and_part(differing[0][1])[0]
    parts = [step_and_part(label)[1] for other_update, label, _ in differing if other_update == update and step_and_part(label)[0] == step]
    return [f"First difference at update {update}, step '{step}': {', '.join(parts)}."]


def compare_actors(host_dump, joiner_dump):
    if not host_dump and not joiner_dump:
        return ["Actors: not logged."]
    if not host_dump or not joiner_dump:
        return [f"Actors at update {(host_dump or joiner_dump)['update']}: only the {'host' if host_dump else 'joiner'} logged them."]
    if host_dump["update"] != joiner_dump["update"]:
        # The actors move every update, so dumps of different updates would differ in all that do.
        return [f"Actors: the two logged different updates, {host_dump['update']} on the host and {joiner_dump['update']} on the joiner."]
    host, joiner = host_dump["actors"], joiner_dump["actors"]
    lines = []
    for unique_id in sorted(set(host) | set(joiner)):
        if unique_id not in joiner:
            lines.append(f"  {unique_id} {host[unique_id][0]}: only on the host")
        elif unique_id not in host:
            lines.append(f"  {unique_id} {joiner[unique_id][0]}: only on the joiner")
        elif host[unique_id][1] != joiner[unique_id][1]:
            host_fields, joiner_fields = host[unique_id][1], joiner[unique_id][1]
            names = [name for name in {**host_fields, **joiner_fields} if host_fields.get(name) != joiner_fields.get(name)]
            lines.append(f"  {unique_id} {host[unique_id][0]}: " + "; ".join(f"{name} {host_fields.get(name, 'none')} / {joiner_fields.get(name, 'none')}" for name in names))
    header = f"Actors at update {host_dump['update']}: " + (f"{len(lines)} differ." if lines else f"all {len(host)} match.")
    return [header] + lines


TERRAIN = re.compile(r"terrain (launch|live) epoch (\d+) update (\d+) slice (-?\d+) "
                     r"((?:\d+x\d+/[0-9a-f]{16} ){3})scene (.+)$")


def terrain_outcomes(lines):
    for line in lines:
        if re.fullmatch(r"Lockstep (?:launch|live) P[1-4] (?:tiles \d+ )?(?:verified|sent(?: to P[2-4])?|received|rebuilt|failed|cancelled)", line):
            yield line


def terrain_samples(lines):
    samples = {}
    for line in lines:
        if line.startswith("Lockstep: terrain launch "):
            text = line
        elif desync := DESYNC.match(line):
            text = desync[2]
        else:
            continue
        if sample := TERRAIN.search(text):
            phase, epoch, tick, section, layers, scene = sample.groups()
            samples[phase, epoch, tick, section, scene] = layers.split()
    return samples


def compare_terrain(left, right):
    a, b = terrain_samples(left), terrain_samples(right)
    for key in sorted(a.keys() | b.keys()):
        phase, epoch, tick, section, scene = key
        label = f"  {phase} epoch {epoch} update {tick} slice {section}"
        if not re.search(r"[/\\\t]", scene):
            label += f" scene {scene}"
        if key not in a or key not in b:
            yield label + ": incomplete terrain evidence."
            continue
        states = [f"terrain {name} {'same' if x == y else 'DIFFERENT'}"
                  for name, x, y in zip(("material", "foreground", "background"), a[key], b[key])]
        yield label + ": " + ", ".join(states) + "."


def compare_game(number, count, host_lines, joiner_lines):
    (host_samples, host_desyncs, host_loose), (joiner_samples, joiner_desyncs, _) = read_game(host_lines), read_game(joiner_lines)
    common = sorted(set(host_samples) & set(joiner_samples))
    differing = [key for key in common if host_samples[key] != joiner_samples[key]]
    if not common:
        report = [f"Game {number} of {count}: no input samples in both logs."]
    elif not differing:
        report = [f"Game {number} of {count}: input matched at all {len(common)} samples."]
    else:
        describe = lambda sample: "; ".join(f"{player}: {summary}" for player, summary in sorted(sample.items()))
        first = differing[0]
        report = [f"Game {number} of {count}: input differed at {len(differing)} of {len(common)} samples, first at update {first[1]}: host {describe(host_samples[first])}, joiner {describe(joiner_samples[first])}."]

    report.extend(compare_terrain(host_lines, joiner_lines))
    report.extend(terrain_outcomes(host_lines))
    report.extend(terrain_outcomes(joiner_lines))
    for index in range(max(len(host_desyncs), len(joiner_desyncs))):
        if index >= len(host_desyncs) or index >= len(joiner_desyncs):
            only, desync = ("host", host_desyncs[index]) if index < len(host_desyncs) else ("joiner", joiner_desyncs[index])
            report.append(f"  DESYNC by update {desync['update']}: only the {only} logged it.")
            continue
        host, joiner = host_desyncs[index], joiner_desyncs[index]
        states = []
        for name in PART_NAMES:
            host_part, joiner_part = host["parts"].get(name), joiner["parts"].get(name)
            states.append(f"{name} {'not logged' if host_part is None or joiner_part is None else 'same' if host_part == joiner_part else 'DIFFERENT'}")
        update = host["update"] if host["update"] == joiner["update"] else f"{host['update']} on the host and {joiner['update']} on the joiner"
        report.append(f"  DESYNC by update {update}: {', '.join(states)}.")
        report += ["  " + line for line in compare_checkpoints(host["checkpoints"], joiner["checkpoints"])]
        if host["update"] == joiner["update"]:
            for field, label in (("movement", "Movement RNG (object=draws)"), ("draws", "Object update RNG"),
                                 ("particles", "Particle state"), ("settles", "Foreground settlement")):
                left, right = host.get(field), joiner.get(field)
                if left is None or right is None:
                    if (left is None) != (right is None):
                        report.append(f"  {label} history missing on the {'host' if left is None else 'joiner'}.")
                    continue
                if any(field in side["expected"] and len(side[field]) != side["expected"][field] for side in (host, joiner)):
                    report.append(f"  {label} history incomplete. Skipping comparison.")
                    continue
                incomplete = [name for name, side in (("host", host), ("joiner", joiner)) if field in side["truncated"]]
                if incomplete:
                    report.append(f"  {label} history truncated on {' and '.join(incomplete)}. Only recorded entries can be compared.")
                if field == "settles" and (host["movement"] is None or joiner["movement"] is None):
                    continue
                count = min(len(left), len(right)) if incomplete else max(len(left), len(right))
                for i in range(count):
                    a = left[i] if i < len(left) else "none"
                    b = right[i] if i < len(right) else "none"
                    if a != b:
                        report.append(f"  {label} differs at entry {i + 1}, host {a}, joiner {b}.")
                        break
        report += ["  " + line for line in compare_actors(host["dump"], joiner["dump"])]
    mismatches = set()
    for machine, lines in (("Host", host_lines), ("Guest", joiner_lines)):
        for line in lines:
            if mismatch := re.search(r"DESYNC with P[1-4] by update \d+\. Local hash [0-9a-f]+, remote [0-9a-f]+\.", line):
                mismatches.add(f"  {machine} reported {mismatch[0]}")
    report.extend(sorted(mismatches))
    if not mismatches and not host_desyncs and not joiner_desyncs:
        report.append("  No desyncs, " + (f"but actor dumps at updates {', '.join(str(dump['update']) for dump in host_loose)}." if host_loose else "no actor dumps."))
    return report


def host_diagnostics(lines, guest):
    """Keep the host's checkpoint and actor dumps scoped to the guest that disagreed."""
    include = True
    for line in lines:
        if tag := re.match(r"Lockstep mismatch: P([2-4]) ", line):
            include = int(tag[1]) == guest
        elif not line.startswith(("Lockstep: DESYNC!", "Lockstep checkpoint ", "Lockstep movement ", "Lockstep draws ", "Lockstep draw: ", "Lockstep particles ", "Lockstep particle: ", "Lockstep settle ", "Lockstep dump ", "Lockstep actor:")):
            include = True
        if transfer := re.fullmatch(r"Lockstep live P1 tiles \d+ sent to P([2-4])", line):
            if int(transfer[1]) != guest:
                continue
        if note := re.search(r"DESYNC with P([2-4]) by update ", line):
            if int(note[1]) != guest:
                continue
        if include:
            yield line


def compare(host_text, joiner_text, last=False, guest=None):
    """Compares the games of a host's and a joiner's log, paired from the last one back, and returns the report's lines."""
    host_games, joiner_games = split_games(host_text), split_games(joiner_text)
    count = min(len(host_games), len(joiner_games))
    report = []
    if len(host_games) != len(joiner_games):
        report.append(f"The host's log has {len(host_games)} games and the joiner's {len(joiner_games)}, so they are paired from the last one back.")
    if count == 0:
        return report + ["No game in both logs."]
    pairs = list(zip(host_games[-count:], joiner_games[-count:]))
    for index in range(count - 1 if last else 0, count):
        host, joiner = pairs[index]
        if guest:
            host = list(host_diagnostics(host, guest))
        report += compare_game(index + 1, count, host, joiner)
    return report


def self_check():
    game_start = "10:00:00 === Lockstep: game 7.0.0, built Dec  4 2026 15:58:28, on Windows 64-bit. The times are UTC."
    timing = "10:00:01 Lockstep timing: update {}, delay 3 (allowance 0), worst ping 0 ms, longest gap between updates 21 ms, waited 0 ms in all and 0 ms at most."
    own_input = "10:00:01 Lockstep input: player {} on device 1, got 4 key, 0 mouse move and 0 mouse button events, aim 0.00 0.00, drawn aim ahead by up to 3 degrees."
    other_input = "10:00:01 Lockstep input: player {} on device 1, got 4 key, 0 mouse move and 0 mouse button events, aim 0.00 0.00."
    desync = ("10:00:03 Lockstep: DESYNC! The machines stopped matching by update 300. This one has {} (objects {}, random number 0000000a, master Lua random number 0000000b, "
              "Lua random numbers 00000001 00000002, gold {} 0 [00000000] 0 [00000000] 0 [00000000], activity state 2), the other one has {}.")
    actor = "10:00:04 Lockstep actor: {} {} pos 1 2 [3f800000 40000000] vel 0 0 [00000000 00000000] rot 0 [00000000] angvel 0 [00000000] flipped false team 0 status 0 health {} aim 0.5 [3f000000] ai 1"
    old_desync = "11:00:03 Lockstep: DESYNC! The machines stopped matching by update 4650. This one has {} (objects {}, random number aed548b4), the other one has {}."

    def checkpoints(update, values):
        # Each player's buy menu makes a checkpoint of the same label, so a label can come more than once in an update.
        labels = ["Buy menu order", "Buy menu order", "Activity updated - RNG", "Activity updated - Actors", "MOs travelled - RNG", "MOs travelled - Actors", "MOs travelled - Particles"]
        return [f"10:00:03 Lockstep checkpoint at update {update}: {label} {value:016x}" for label, value in zip(labels, values)]

    def log(player, objects, gold, hashes, actors, steps=(), dump_update=331):
        lines = [game_start]
        for update in (60, 120):
            lines += [timing.format(update), (own_input if player == 1 else other_input).format(1), (other_input if player == 1 else own_input).format(2)]
        lines += [desync.format(hashes[0], objects, gold, hashes[1]), *steps, f"10:00:04 Lockstep dump at update {dump_update}: {len(actors)} actors."]
        lines += [actor.format(*fields) for fields in actors]
        lines += ["10:00:04 Lockstep text of 12:", "10:00:04 AHuman", "10:00:04 \tPresetName = Soldier Light", "10:00:04 Lockstep end of text."]
        lines += [game_start.replace("10:", "11:"), timing.format(60), other_input.format(1), other_input.format(2)]
        lines += [old_desync.format(hashes[0], objects, hashes[1])]
        return "\n".join(lines) + "\n"

    host_args = (1, "aaaaaaaaaaaaaaaa", "1000 [447a0000]", ("1111111111111111", "2222222222222222"), [(12, "AHuman 'Soldier Light'", "99 [42c60000]"), (40, "ACrab 'Turret'", "50 [42480000]")])
    joiner_args = (2, "bbbbbbbbbbbbbbbb", "900 [44610000]", ("2222222222222222", "1111111111111111"), [(12, "AHuman 'Soldier Light'", "100 [42c80000]")])
    movement = ["10:00:03 Lockstep movement at update 299: 11=4 42=3", "10:00:03 Lockstep settle at update 298: object 42 (0,3) 1->17"]
    differences = "\n".join(compare(log(*host_args, movement), log(*joiner_args, [movement[0].replace("42=3", "42=1")])))
    assert "host 42=3, joiner 42=1" in differences and "object 42 (0,3)" in differences
    detail = ["Lockstep draws at update 299: 1", "Lockstep draw: Update 42 MOPixel 'Bullet' draws 2",
              "Lockstep particles at update 299: 1", "Lockstep particle: 42 MOPixel live color 5"]
    missing = "\n".join(compare(log(*host_args, detail), log(*joiner_args, detail[:-1])))
    assert "Particle state history incomplete" in missing and "Particle state differs" not in missing
    capped_detail = [detail[0] + " truncated", *detail[1:]]
    report = "\n".join(compare(log(*host_args, detail), log(*joiner_args, capped_detail)))
    assert "Object update RNG history truncated on joiner" in report and "differs at entry" not in report
    assert not list(host_diagnostics(["Lockstep mismatch: P3 epoch 0", *detail], 2))
    full = "Lockstep movement at update 299:" + "".join(f" {i}=1" for i in range(512))
    capped = [full + " truncated", *([movement[1]] * 256), "Lockstep settle history truncated"]
    for other, sides in (([full, *([movement[1]] * 256)], "host"), (capped, "host and joiner")):
        report = "\n".join(compare(log(*host_args, capped), log(*joiner_args, other)))
        assert report.count(f"history truncated on {sides}.") == 2 and "differs at entry" not in report, report
    changed = [full.replace("511=1", "511=2") + " truncated"]
    assert "host 511=1, joiner 511=2" in "\n".join(compare(log(*host_args, capped), log(*joiner_args, changed)))
    host_steps = checkpoints(299, (8, 9, 1, 2, 3, 4, 6))
    host, joiner = log(*host_args, host_steps), log(*joiner_args, checkpoints(299, (8, 9, 1, 2, 3, 5, 7)))
    report = "\n".join(compare(host, joiner))
    expected = [
        "Game 1 of 2: input matched at all 2 samples.",
        "DESYNC by update 300: objects DIFFERENT, random number same, master Lua random number same, Lua random numbers same, gold DIFFERENT, activity state same.",
        "First difference at update 299, step 'MOs travelled': Actors, Particles.",
        "Actors at update 331: 2 differ.",
        "12 AHuman 'Soldier Light': health 99 [42c60000] / 100 [42c80000]",
        "40 ACrab 'Turret': only on the host",
        "Game 2 of 2: input matched at all 1 samples.",
        "DESYNC by update 4650: objects DIFFERENT, random number same, master Lua random number not logged, Lua random numbers not logged, gold not logged, activity state not logged.",
        "Actors: not logged.",
    ]
    for line in expected:
        assert line in report, f"missing {line!r} from:\n{report}"
    last_game = "\n".join(compare(host, joiner, last=True))
    assert last_game.startswith("Game 2 of 2"), "--last should compare only the last game"
    assert "First difference" not in last_game and "Checkpoints" not in last_game, f"a log without checkpoints should report none:\n{last_game}"
    other_joiners = [
        (checkpoints(299, (8, 9, 1, 2, 3, 4, 6)), "Every checkpoint of update 299 matched. Terrain slices may reflect earlier changes."),
        (["10:00:03 Lockstep: the checkpoints of update 299 are no longer kept."], "Checkpoints: only the host logged them."),
        (checkpoints(300, (8, 9, 1, 2, 3, 4, 6)), "Checkpoints: the two logged different updates."),
    ]
    for joiner_steps, line in other_joiners:
        other_report = "\n".join(compare(host, log(*joiner_args, joiner_steps)))
        assert line in other_report, f"missing {line!r} from:\n{other_report}"
    # Each machine dumps its actors at the update it found the desync at, which differ when a hash got lost.
    late_joiner = "\n".join(compare(host, log(*joiner_args, dump_update=332)))
    assert "Actors: the two logged different updates, 331 on the host and 332 on the joiner." in late_joiner and "Actors at update" not in late_joiner, late_joiner
    no_desync = game_start + "\n" + timing.format(60) + "\n" + other_input.format(1) + "\n"
    assert "No desyncs, no actor dumps." in compare(no_desync, no_desync)[1], compare(no_desync, no_desync)
    group = no_desync + "10:00:02 Lockstep: DESYNC with P3 by update 77. Local hash 1234, remote 4567.\n"
    assert "Host reported DESYNC with P3 by update 77" in compare(group, no_desync)[1]
    tagged = no_desync + "10:00:02 Lockstep mismatch: P3 epoch 0 update 300 local 1 peer 2.\n"
    tagged += desync.format("1", "3", "7", "2") + "\n" + group.splitlines()[-1]
    assert "No desyncs" in compare(tagged, no_desync, guest=2)[1]
    assert "only the host logged it" in compare(tagged, no_desync, guest=3)[1]
    print("Self-check passed.")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("host", nargs="?", help="the host's log")
    parser.add_argument("guests", nargs="*", help="one to three guest logs in slot order")
    parser.add_argument("--last", action="store_true", help="compare only the last game of each log")
    parser.add_argument("--self-check", action="store_true", help="check this script on made up log lines")
    options = parser.parse_args()
    if options.self_check:
        self_check()
        return 0
    if not options.host or not 1 <= len(options.guests) <= 3:
        parser.error("give the host log and one to three guest logs")
    with open(options.host, encoding="utf-8", errors="replace") as log:
        host = log.read()
    for slot, path in enumerate(options.guests, 2):
        with open(path, encoding="utf-8", errors="replace") as log:
            text = log.read()
        # A supplied guest may be P3 or P4 after departures.
        if actual := re.search(r", playing as player ([2-4])\.", text):
            slot = int(actual[1])
        if len(options.guests) > 1:
            print(f"P1 and P{slot} ({path})")
        print("\n".join(compare(host, text, options.last, slot)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
