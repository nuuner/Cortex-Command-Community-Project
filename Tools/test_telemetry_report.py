import inspect
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import telemetry_report as t

KEYS = ("v match seq final ver os player link activity scene played_s updates ping_typ ping_worst "
        "delay_now delay_max waits wait_ms frame_typ_ms frame_worst_ms desyncs repairs repair_bytes "
        "lost sent end").split()


def line(ip, **kw):
    d = dict(v=1, match="a", seq=1, final=1, ver=18, os="mac", player=1, link="direct", activity="Duel",
             scene="Highlands Bunkers", played_s=100, updates=10, ping_typ=20, ping_worst=50, delay_now=2,
             delay_max=3, waits=0, wait_ms=1000, frame_typ_ms=11, frame_worst_ms=90, desyncs=0, repairs=0,
             repair_bytes=0, lost=0, sent=5, end="left")
    d.update(kw)
    return "1796720120\t%s\t" % ip + "\t".join("%s=%s" % (k, d[k]) for k in KEYS)


lines = [
    line("10.0.0.1", match="a", seq=1, final=0, end="running", ping_typ=999),
    line("10.0.0.1", match="a", seq=2, ping_typ=20, wait_ms=1000, desyncs=1, repairs=2, link="relay"),
    line("10.0.0.1", match="a", player=2, ping_typ=40, wait_ms=3000, delay_now=4),
    line("10.0.0.2", match="b", final=0, end="running", ping_typ=60, wait_ms=2000),
    line("10.0.9.9", match="c", ping_typ=30, scene="Other", wait_ms=0),
    "garbage line",
    "1\t1.2.3.4\tmatch=x",
]
out = t.summarize(lines)
print(out)
assert "Matches: 3" in out and "2 skipped" in out
assert "ended without a final report: 1" in out
assert "ping_typ median 35 worst 60" in out  # kept: 20, 40, 60, 30
assert "delay_now median 2" in out  # 2, 4, 2, 2
assert "waited 1.5%" in out
assert "Highlands Bunkers: desyncs 1 repairs 2" in out
assert "relay 1 direct 2" in out
assert "10.0." not in out and "/24" not in out and t.parse(lines[0])["ip"] is None
first, second = "src1_" + "a" * 32, "src1_" + "b" * 32
mixed = t.summarize([line(first), line(first, player=2), line(second, player=3), line(first, match="b"),
                     line("203.0.113.1", match="c"), line("src1_192.0.2.1", match="d")])
assert "legacy addresses excluded): 2" in mixed and "203.0.113" not in mixed and "192.0.2" not in mixed
assert f"{first} in 2 match" in mixed and f"{second} in 1 match" in mixed
assert t.summarize([]) == "No matches."
loss = t.summarize([line("10.0.0.1", end="left"), line("10.0.0.2", player=2, link="relay", end="lost", wait_ms=12000)])
assert "Connection lost in a" in loss and "P1 direct left" in loss and "P2 relay lost after 100s, 10 updates, waited 12000 ms" in loss

# a late lower-seq line does not replace the final report
late = t.summarize([line("10.0.0.1", seq=2, final=1), line("10.0.0.1", seq=1, final=0, end="running")])
assert "ended without a final report: 0" in late, late

# a file that fails to decrypt is named and skipped
def dec(data):
    if data == b"bad":
        raise ValueError("bad decrypt")
    return data.decode()

lines2, failed = t.gather(["2026/12/07/10", "2026/12/07/11", "2026/12/07/12"],
                          {"2026/12/07/10": b"x\n", "2026/12/07/11": b"bad"}.get, dec)
assert lines2 == ["x"] and failed == ["2026/12/07/11"], (lines2, failed)
print("ok")

# a failed download warns on stderr and goes on; 404 is silent
import tempfile
d = tempfile.mkdtemp()
fake = os.path.join(d, "fakecurl")
open(fake, "w").write("""#!/bin/sh
for a; do u=$a; done
case $u in
  */10.log.enc) printf 'data200';;
  */11.log.enc) printf '404';;
  */12.log.enc) printf 'oops500';;
  *) exit 7;;
esac
""")
os.chmod(fake, 0o755)
os.environ.update(B2_KEY_ID="k", B2_APP_KEY="a", STATS_CURL=fake)
import contextlib
import io
err = io.StringIO()
with contextlib.redirect_stderr(err):
    got = [t.make_fetch()(n) for n in ("10", "11", "12", "13")]
assert got == [b"data", None, None, None], got
assert "12.log.enc not downloaded (HTTP 500)" in err.getvalue() and "13.log.enc not downloaded (curl exit 7)" in err.getvalue() and "11" not in err.getvalue(), err.getvalue()
os.environ["STATS_CURL"] = os.path.join(d, "nonexistent")
try:
    t.make_fetch()("10")
    raise AssertionError("expected exit")
except SystemExit as e:
    assert "curl not found" in str(e)
print("ok")

# desync evidence
import base64
import zlib


def evidence(player):
    host = player == 1
    agreed = ["game version\t7.0.0", "multiplayer version\t20", "mod Base.rte\tversion 1", "mod Foo.rte\tversion 2", "global script Bar.lua\ton", "mod loading order\tBase.rte Foo.rte"]
    if host:
        agreed.insert(1, "global script Foo.lua\ton")
    inp = "Lockstep input: player %d on device 1, got 4 key, 0 mouse move and 0 mouse button events, aim 0.00 0.00."
    labels = ["Activity updated - RNG", "MOs travelled - RNG", "MOs travelled - Actors"]
    values = [1, 2, 3] if host else [1, 5, 6]
    lines = ["=== Lockstep: game 7.0.0, built Dec  4 2026 15:58:28, on Windows 64-bit. The times are UTC.",
             "The game as set up in the lobby:", "MultiplayerActivity", "Duel", "Highlands Bunkers", "3 2000 0 0 1 0 1 -1 50 50", "",
             "What both machines agreed on:"] + agreed + [
             "Lockstep timing: update 60, delay 3 (allowance 0), worst ping 0 ms, longest gap between updates 21 ms, waited 0 ms in all and 0 ms at most.",
             inp % 1, inp % 2,
             "Lockstep: DESYNC! The machines stopped matching by update 300. This one has %s (objects %s, random number 0000000a), the other one has %s."
             % (("1" * 16, "a" * 16, "2" * 16) if host else ("2" * 16, "b" * 16, "1" * 16))]
    lines += ["Lockstep checkpoint at update 299: %s %016x" % kv for kv in zip(labels, values)]
    lines += ["Lockstep dump at update 331: 1 actors.",
              "Lockstep actor: 12 AHuman 'Soldier Light' pos 1 2 [3f800000 40000000] vel 0 0 [00000000 00000000] rot 0 [00000000] angvel 0 [00000000] flipped false team 0 status 0 health %d [42c60000] aim 0.5 [3f000000] ai 1" % (99 if host else 100)]
    if not host:
        # The joiner writes out the objects that differ, and older builds wrote a loose MOPixel as binary.
        lines += ["Lockstep text of 77:", "MOSParticle", "\tCopyOf = Foo.rte/Heal Effect", "Lockstep end of text.",
                  "Lockstep text of 78:", "!\x01\x02ab", "Lockstep end of text.",
                  "Lockstep: recreated 2 objects from the host's, removed 1 and copied 0 tiles of terrain and fog at update 300: recreated MOSParticle Heal Effect."]
    return "\n".join(lines) + "\n"


def pieces(text, player, match="a", n=1, drop=()):
    raw = text.encode()
    third = len(raw) // 3 + 1
    out = []
    for i in range(3):
        if i + 1 in drop:
            continue
        data = base64.b64encode(zlib.compress(raw[i * third:(i + 1) * third])).decode()
        out.append("1796720120\t10.0.0.1\tdesync\tv=1\tmatch=%s\tplayer=%d\tn=%03d\tpart=%03d\tparts=003\tdata=%s" % (match, player, n, i + 1, data))
    return out


def update_evidence(player):
    detail = ["Lockstep draws at update 299: 1",
              f"Lockstep draw: UpdateScripts 42 AHuman 'Dummy' draws {2 if player == 1 else 3}",
              "Lockstep particles at update 299: 1",
              f"Lockstep particle: 1546 MOPixel live pos 451.98865,{919.9359 if player == 1 else 919.93536}"]
    return pieces(evidence(player).replace("Lockstep dump", "\n".join(detail) + "\nLockstep dump"), player)


report = t.report_desyncs(update_evidence(1) + update_evidence(2))
assert "Object update RNG differs at entry 1, host UpdateScripts 42 AHuman 'Dummy' draws 2, joiner UpdateScripts 42 AHuman 'Dummy' draws 3" in report
assert "Particle state differs at entry 1, host 1546 MOPixel live pos 451.98865,919.9359, joiner 1546 MOPixel live pos 451.98865,919.93536" in report

h, j = evidence(1), evidence(2)
both = pieces(h, 1) + pieces(j, 2)
assert t.is_desync(both[0]) and not t.is_desync(lines[0])
r = list(t.rebuild_desyncs(both + both[::-1]))
assert len(r) == 1 and r[0]["match"] == "a" and r[0]["n"] == 1, r
assert r[0]["players"][1] == {"text": h, "parts": 3, "missing": []} and r[0]["players"][2] == {"text": j, "parts": 3, "missing": []}

import tempfile
od = tempfile.mkdtemp()
rep = t.report_desyncs(both + both[::-1], od)
print(rep)
for s in ("Duel", "Highlands Bunkers", "DESYNC by update", "objects DIFFERENT", "First difference at update", "step 'MOs travelled'",
          "differs: global script Foo.lua: on / -", "mods: Base.rte, Foo.rte", "global scripts: Foo.lua, Bar.lua",
          "build: game 7.0.0, built Dec  4 2026 15:58:28, on Windows 64-bit.; multiplayer version 20",
          "player 2: object 77 MOSParticle Foo.rte/Heal Effect", "player 2: object 78 loose MOPixel (binary copy)",
          "player 2: recreated 2 objects from the host's, removed 1 and copied 0 tiles"):
    assert s in rep, s
assert open(os.path.join(od, "a-1-player1.txt")).read() == h and open(os.path.join(od, "a-1-player2.txt")).read() == j

gap = t.report_desyncs(pieces(h, 1) + pieces(j, 2, drop=(2,)))
assert "player 2: missing pieces 2" in gap and "DESYNC by update" in gap, gap
assert next(t.rebuild_desyncs(pieces(h, 1) + pieces(j, 2, drop=(2,))))["players"][2]["missing"] == [2]
bad = pieces(j, 2)
bad[1] = bad[1].rsplit("data=", 1)[0] + "data=!!!!"
assert next(t.rebuild_desyncs(bad))["players"][2]["missing"] == [2]
# a junk duplicate after a good piece does not displace it
dup = pieces(h, 1) + pieces(j, 2)
dup += [dup[1].rsplit("data=", 1)[0] + "data=!!!!"]
assert next(t.rebuild_desyncs(dup))["players"][1] == {"text": h, "parts": 3, "missing": []}
# a piece that inflates past 4 MB counts as missing, and the others still rebuild
bomb = pieces(h, 1) + pieces(j, 2)
bomb[4] = bomb[4].rsplit("data=", 1)[0] + "data=" + base64.b64encode(zlib.compress(b"a" * (5 << 20))).decode()
br = next(t.rebuild_desyncs(bomb))["players"]
assert br[1] == {"text": h, "parts": 3, "missing": []} and br[2]["missing"] == [2] and br[2]["text"], br[2]["missing"]
# without piece 1 there is no "=== Lockstep:" line, and there is a verdict still
nofirst = t.report_desyncs(pieces(h, 1) + pieces(j, 2, drop=(1,)))
assert "player 2: missing pieces 1" in nofirst and "DESYNC by update" in nofirst, nofirst
solo = t.report_desyncs(pieces(h, 1))
assert "DESYNC! The machines stopped matching by update 300" in solo and "player 2's evidence is missing" in solo, solo
# with only the joiner's evidence, the objects it wrote out still show
solo2 = t.report_desyncs(pieces(j, 2))
assert "player 2: object 77 MOSParticle Foo.rte/Heal Effect" in solo2 and "player 1's evidence is missing" in solo2, solo2

nohead = pieces(h.replace("What both machines agreed on:", "x"), 1) + pieces(j, 2)
nr = t.report_desyncs(nohead)
assert "mods: Base.rte, Foo.rte" in nr and "global scripts: Bar.lua" in nr, nr

multi = list(t.rebuild_desyncs(pieces(h, 1, n=1) + pieces(h, 1, n=2) + pieces(j, 2, n=1) + pieces(h, 1, match="b", n=1) + pieces(j, 2, n=2)))
assert [(e["match"], e["n"]) for e in multi] == [("a", 1), ("a", 2), ("b", 1)], multi
assert inspect.isgenerator(t.rebuild_desyncs(both))
big = base64.b64encode(zlib.compress(b"a" * 900000)).decode()
caps = ["1796720120\t10.0.0.1\tdesync\tv=1\tmatch=c\tplayer=1\tn=001\tpart=%03d\tparts=008\tdata=%s" % (i, big) for i in range(1, 9)]
(ce,) = list(t.rebuild_desyncs(caps))
assert ce["players"][1]["missing"] == [5, 6, 7, 8] and len(ce["players"][1]["text"]) == 3600000, ce["players"][1]["missing"]
assert t.summarize(lines + both) == t.summarize(lines)
print("ok")

# Compare all available seats, even if the host never reported. Retries
# must neither duplicate comparisons nor merge different events or slots.
four = sum((pieces(evidence(p), p) for p in range(1, 5)), [])
report = t.report_desyncs(four + four, od)
assert all(f"P1 vs P{p}" in report for p in (2, 3, 4))
assert all(report.count(f"P1 vs P{p}") == 1 for p in (2, 3, 4))
assert open(os.path.join(od, "a-1-player4.txt")).read() == evidence(4)
partial = t.report_desyncs(pieces(j, 2) + pieces(evidence(4), 4), od)
assert "P2 vs P4" in partial
assert "player 1's evidence is missing" in partial and "player 3's evidence is missing" in partial
assert "P2 vs P4" in t.report_desyncs(pieces(j, 2) + pieces(evidence(4), 4) + [
    part.rsplit("data=", 1)[0] + "data=!!!!" for part in pieces(h, 1)])
group = [line("10.0.0.1", player=p, link="relay" if p in (1, 3) else "direct") for p in (4, 3, 2, 1)]
assert "Matches: 1 (4 reports" in t.summarize(group + group)
assert "relay 1 direct 0" in t.summarize(group)
# The captured mask identifies missing trailing seats without inventing
# participants on a sparse rematch. Ignore invalid wire slots and counts.
sparse = t.report_desyncs(pieces("Lockstep participants: 13\n" + h, 1) + pieces(evidence(3), 3))
assert "player 4's evidence is missing" in sparse and "player 2's evidence is missing" not in sparse
assert not list(t.rebuild_desyncs(pieces(h, 0) + pieces(h, 5) + pieces(h, 1, n=9)))
repair = "repair: update 187 type tiles reason hash-mismatch duration 300 ms"
assert repair in t.report_desyncs(pieces(h + "\nLockstep " + repair + "\n", 1, n=8) + pieces(j, 2, n=8))
assert not list(t.rebuild_desyncs([both[0].replace("parts=003", "parts=999")]))

# P1 found P3 divergent. Comparing the same log with P2 must not assign
# P3's discrepancy to an unaffected player.
tagged = h.replace("Lockstep: DESYNC!", "Lockstep mismatch: P3 epoch 0 update 300 local 1 peer 2.\nLockstep: DESYNC!")
matching = h.partition("Lockstep: DESYNC!")[0]
group_report = t.report_desyncs(pieces(tagged, 1) + pieces(matching, 2) + pieces(j, 3))
assert "DESYNC by update" not in group_report.partition("P1 vs P3")[0]
assert "objects DIFFERENT" in group_report.partition("P1 vs P3")[2]
# The pair formatter's host/joiner descriptions must not attribute a
# guest's mismatch to the absent host.
guests = t.report_desyncs(pieces(j, 2) + pieces(matching, 4))
assert "only P2 logged it" in guests and "only the host logged it" not in guests
note = "Lockstep: DESYNC with P1 by update 77. Local hash 1234, remote 4567.\n"
guests = t.report_desyncs(pieces(matching + note, 2) + pieces(matching + note, 4))
assert "P2 reported DESYNC" in guests and "P4 reported DESYNC" in guests, guests
print("four-player telemetry ok")

# Compare pre-repair samples only at the same epoch, phase, tick and slice.
def terrain(player, change=-1, phase="live", tick=300, outcome="verified"):
    layers = " ".join(f"65x67/{i + (i == change):016x}" for i in range(3))
    sample = f"terrain {phase} epoch 0 update {tick} slice {0 if phase == 'live' else -1} {layers} scene Hills"
    if phase == "launch":
        return f"=== Lockstep: test\nLockstep: {sample}\nLockstep launch P{player} tiles 1 {outcome}\n"
    return evidence(player).replace("random number 0000000a", "random number 0000000a, " + sample)


for i, layer in enumerate(("material", "foreground", "background")):
    verdict = t.report_desyncs(pieces(terrain(1), 1) + pieces(terrain(2, i), 2))
    assert f"terrain {layer} DIFFERENT" in verdict and verdict.count("terrain foreground same") == (i != 1)
assert "terrain background" in verdict and "slice 0" in verdict
for lost in (pieces(terrain(2, 1), 2, drop=(2,)), pieces(terrain(2, 1, tick=360), 2), []):
    partial = t.report_desyncs(pieces(terrain(1), 1) + lost)
    assert "incomplete" in partial and "terrain foreground DIFFERENT" not in partial
cancelled = t.report_desyncs(sum((pieces(terrain(p, p, "launch", 0, "cancelled"), p) for p in (1, 2)), []))
private = terrain(1, 0, "launch", 0, "cancelled").replace("scene Hills", "scene Userdata/secret")
redacted = t.report_desyncs(pieces(private, 1) + pieces(private.replace("P1", "P2"), 2))
assert "Userdata/" not in redacted
assert "launch" in cancelled and "Userdata/" not in cancelled
assert "cancelled" in cancelled and "tiles 1" in cancelled and "desync 1" not in cancelled
unchanged = t.report_desyncs(pieces(terrain(1), 1) + pieces(terrain(2), 2))
assert all(f"terrain {layer} same" in unchanged for layer in ("material", "foreground", "background"))
for other in ("epoch 1", "slice 1", "scene Quarry"):
    sample = terrain(2, 2).replace({"epoch": "epoch 0", "slice": "slice 0", "scene": "scene Hills"}[other.split()[0]], other)
    unmatched = t.report_desyncs(pieces(terrain(1), 1) + pieces(sample, 2))
    assert "incomplete" in unmatched and "terrain background DIFFERENT" not in unmatched
# Frozen legacy fixture. Neither expected output nor input includes terrain.
assert t.report_desyncs(both) == """=== match a desync 1
Game: Duel on Highlands Bunkers
global scripts: Foo.lua, Bar.lua
mods: Base.rte, Foo.rte
build: game 7.0.0, built Dec  4 2026 15:58:28, on Windows 64-bit.; multiplayer version 20
P1 vs P2
differs: global script Foo.lua: on / -
Game 1 of 1: input matched at all 1 samples.
  DESYNC by update 300: objects DIFFERENT, random number same, master Lua random number not logged, Lua random numbers not logged, gold not logged, activity state not logged.
  First difference at update 299, step 'MOs travelled': RNG, Actors.
  Actors at update 331: 1 differ.
    12 AHuman 'Soldier Light': health 99 [42c60000] / 100 [42c60000]
  player 2: object 77 MOSParticle Foo.rte/Heal Effect
  player 2: object 78 loose MOPixel (binary copy)
  player 2: recreated 2 objects from the host's, removed 1 and copied 0 tiles of terrain and fog at update 300: recreated MOSParticle Heal Effect."""
from terrain_benchmark import passes
assert passes(100, 104.9) and not passes(100, 105)
print("terrain telemetry and threshold ok")

# P2 matched the host and reconstructed locally. Only P3 received tiles,
# and the final recovery can still require a rebuild after that transfer.
mesh = (pieces(terrain(1) + "Lockstep live P1 tiles 1 sent to P3\nLockstep live P1 rebuilt\n", 1)
        + pieces(terrain(2) + "Lockstep live P2 rebuilt\n", 2)
        + pieces(terrain(3, 2) + "Lockstep live P3 tiles 1 received\nLockstep live P3 rebuilt\n", 3))
report = t.report_desyncs(mesh)
matching, divergent = report.split("P1 vs P3")
assert "sent to P3" not in matching and "P2 rebuilt" in matching
assert "P1 tiles 1 sent to P3" in divergent and "P3 tiles 1 received" in divergent
assert "P1 rebuilt" in divergent and "P3 rebuilt" in divergent
print("mesh terrain reporting ok")
