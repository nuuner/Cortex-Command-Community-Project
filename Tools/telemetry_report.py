"""Download, decrypt and summarize the multiplayer match telemetry from B2.

Reads B2_KEY_ID, B2_APP_KEY and STATS_FILE_KEY from the environment or from --env FILE (KEY=value lines).
`--dir PATH` reads already decrypted .log files instead of downloading.
For each guest, link records the route to P1. P1 records relay if any active
guest uses it. The summary counts a match as relayed if any seat reports relay.
"""
import argparse
import base64
import os
import re
import statistics
import subprocess
import sys
import zlib
from collections import Counter, defaultdict
from datetime import datetime, timedelta, timezone

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from compare_lockstep_logs import compare, terrain_outcomes

ENDPOINT = "https://s3.eu-central-003.backblazeb2.com"
BUCKET = "cccp-mp-telemetry"
NUMERIC = ("played_s ping_typ ping_worst delay_now wait_ms desyncs repairs").split()


def parse(line):
    f = line.rstrip("\n").split("\t")
    if len(f) < 3:
        return None
    d = dict(p.split("=", 1) for p in f[2:] if "=" in p)
    if not all(k in d for k in NUMERIC + ["match", "player", "link", "scene", "end"]):
        return None
    if d["player"] not in ("1", "2", "3", "4"):
        return None
    try:
        d.update({k: int(d[k]) for k in NUMERIC})
    except ValueError:
        return None
    # Keep the existing field for callers, but never return an address from older archives.
    d["ip"] = f[1] if re.fullmatch(r"src1_[0-9a-f]{32}", f[1]) else None
    return d


def summarize(lines):
    last, skipped = {}, 0
    for ln in lines:
        if not ln.strip() or is_desync(ln):
            continue
        r = parse(ln)
        if r is None:
            skipped += 1
            continue
        try:
            r["seq"] = int(r.get("seq", 0))
        except ValueError:
            r["seq"] = 0
        k = (r["match"], r["player"])
        if k not in last or r["seq"] >= last[k]["seq"]:  # highest seq wins, a later line breaks ties
            last[k] = r
    if not last:
        return "No matches."
    reps = list(last.values())
    matches = defaultdict(list)
    for r in reps:
        matches[r["match"]].append(r)
    out = ["Matches: %d (%d reports, %d skipped lines)" % (len(matches), len(reps), skipped)]
    out.append("ended without a final report: %d" % sum(any(r["end"] == "running" for r in m) for m in matches.values()))
    out.append("ping_typ median %d worst %d" % (statistics.median(r["ping_typ"] for r in reps), max(r["ping_typ"] for r in reps)))
    out.append("delay_now median %d" % statistics.median(r["delay_now"] for r in reps))
    played = sum(r["played_s"] for r in reps)
    out.append("waited %.1f%% of play time" % (100 * sum(r["wait_ms"] for r in reps) / (played * 1000) if played else 0))
    scenes = defaultdict(lambda: [0, 0])
    for m in matches.values():  # players may see the same desyncs, so take the larger count per match
        s = scenes[m[0]["scene"]]
        s[0] += max(r["desyncs"] for r in m)
        s[1] += max(r["repairs"] for r in m)
    for name, (d, rp) in sorted(scenes.items()):
        out.append("%s: desyncs %d repairs %d" % (name, d, rp))
    # P1 reports relay if any active link is relayed. A guest reports its
    # own link. Count each match once even when P1's record is missing.
    links = Counter("relay" if any(r["link"] == "relay" for r in m) else "direct" for m in matches.values())
    out.append("relay %d direct %d" % (links["relay"], links["direct"]))
    for match, seats in sorted(matches.items()):
        if any(r["end"] == "lost" for r in seats):
            out.append(f"Connection lost in {match}")
            for r in sorted(seats, key=lambda seat: seat["player"]):
                out.append(f"  P{r['player']} {r['link']} {r['end']} after {r['played_s']}s, "
                           f"{r.get('updates', '?')} updates, waited {r['wait_ms']} ms, "
                           f"worst ping {r['ping_worst']} ms, worst frame {r.get('frame_worst_ms', '?')} ms")
    sources = Counter()
    for seats in matches.values():
        sources.update({r["ip"] for r in seats if r["ip"]})
    out.append(f"Distinct source IDs (reset on server restart, legacy addresses excluded): {len(sources)}")
    for source, count in sources.most_common(10):
        out.append(f"  {source} in {count} match(es)")
    return "\n".join(out)


def is_desync(line):
    return line.split("\t")[2:3] == ["desync"]


def rebuild_desyncs(lines):
    """Yields one entry per (match, n) in the order first seen, each player's evidence text joined from its pieces.
    Only the base64 text of every piece is held at first, and one desync is decoded at a time."""
    got = {}  # (match, n) -> player -> parts and unique copies per part in arrival order
    for ln in lines:
        if not is_desync(ln):
            continue
        try:
            d = dict(p.split("=", 1) for p in ln.split("\t")[3:])
            key, player, part, parts, data = (d["match"], int(d["n"])), int(d["player"]), int(d["part"]), int(d["parts"]), d["data"]
        except (KeyError, ValueError):
            continue
        if not (1 <= player <= 4 and 1 <= key[1] <= 8 and 1 <= part <= parts <= 256):
            continue
        if not re.fullmatch(r"[a-zA-Z0-9_-]{1,64}", key[0]):
            continue
        piece = got.setdefault(key, {}).setdefault(player, {"parts": 0, "data": {}})
        piece["parts"] = max(piece["parts"], parts)
        piece["data"].setdefault(part, {})[data] = None
    for (m, n), ps in got.items():
        players = {}
        for p, v in sorted(ps.items()):
            texts, size = {}, 0
            for i in sorted(v["data"]):
                for cand in v["data"][i]:  # the first copy that decodes and fits the cap wins; junk duplicates are skipped
                    try:  # a piece that does not decode, or would take the player's text past 4 MB, counts as missing
                        o = zlib.decompressobj()
                        raw = o.decompress(base64.b64decode(cand, validate=True), max((4 << 20) - size, 1))
                        if not o.unconsumed_tail and o.eof and size + len(raw) <= 4 << 20:
                            texts[i], size = raw.decode("utf-8", "replace"), size + len(raw)
                            break
                    except Exception:
                        pass
            players[p] = {"text": "".join(texts[i] for i in sorted(texts)), "parts": v["parts"],
                          "missing": [i for i in range(1, v["parts"] + 1) if i not in texts]}
        yield {"match": m, "n": n, "players": players}


def agreement(text):
    """The key -> value lines after 'What both machines agreed on:'."""
    out, on = {}, False
    for ln in text.splitlines():
        if ln == "What both machines agreed on:":
            on = True
        elif on and "\t" in ln:
            k, v = ln.split("\t", 1)
            out[k] = v
        elif on:
            break
    return out


def object_notes(text):
    """What the evidence says about the objects that differed: each one whose text the joiner wrote out, as its class and preset, and the repair's list of recreated ones."""
    notes, rows = [], text.splitlines()
    for i, ln in enumerate(rows):
        if ln.startswith("Lockstep text of ") and i + 2 < len(rows):
            # Alpha 21 and before wrote a loose MOPixel's copy as binary.
            what = "%s %s" % (rows[i + 1].strip(), rows[i + 2].strip().removeprefix("CopyOf = ")) if not rows[i + 1].startswith("!") else "loose MOPixel (binary copy)"
            notes.append("object %s %s" % (ln[17:].rstrip(":"), what))
        elif ln.startswith("Lockstep repair: "):
            notes.append(ln.removeprefix("Lockstep "))
        elif "had these objects differently" in ln or "objects from the host's, removed" in ln:
            notes.append(ln.removeprefix("Lockstep: ")[:300])
    return notes


def comparison_log(text):
    # compare finds each game by its header, which only piece 1 carries.
    if not any(line.startswith("=== Lockstep:") for line in text.splitlines()):
        return "=== Lockstep: (the first piece is missing)\n" + text
    return text


def report_desyncs(lines, out_dir=None):
    if out_dir:
        os.makedirs(out_dir, exist_ok=True)
    out = []
    for e in rebuild_desyncs(lines):
        ps = e["players"]
        launch = any("Lockstep: terrain launch " in v["text"] or "Lockstep launch P" in v["text"] for v in ps.values())
        kind = "launch" if launch else "desync"
        out.append("=== match %s %s %d" % (e["match"], kind, e["n"]))
        for p, v in ps.items():
            if v["missing"]:
                out.append("player %d: missing pieces %s" % (p, " ".join(map(str, v["missing"]))))
            if out_dir:
                open(os.path.join(out_dir, "%s-%d-player%d.txt" % (e["match"], e["n"], p)), "w", encoding="utf-8").write(v["text"])
        # Current captures name the active slots, including on sparse rematches.
        # Older logs have only the reports themselves and at least two seats.
        masks = [int(m[1]) for v in ps.values() if (m := re.search(r"(?m)^Lockstep participants: ([0-9]{1,2})$", v["text"]))]
        expected = {p for p in range(1, 5) if any(mask & (1 << (p - 1)) for mask in masks)}
        if not expected:
            expected = set(range(1, max(2, max(ps)) + 1))
        available = sorted(p for p, v in ps.items() if v["text"])
        for p in sorted(expected - set(available)):
            out.append("player %d's evidence is missing" % p)
        has_terrain = launch or any("terrain live epoch " in v["text"] for v in ps.values())
        if has_terrain and (expected - set(available) or any(v["missing"] for v in ps.values())):
            out.append("incomplete terrain evidence")
        if len(available) == 1:
            out.extend(terrain_outcomes(ps[available[0]]["text"].splitlines()))
        if not available:
            continue
        base = available[0]
        first = ps[base]["text"].splitlines()
        setup = first[first.index("The game as set up in the lobby:") + 1:][:3] if "The game as set up in the lobby:" in first else []
        if len(setup) == 3:
            out.append("Game: %s on %s" % (setup[1], setup[2]))
        agreed = {p: agreement(v["text"]) for p, v in ps.items()}
        used = next((a for a in agreed.values() if a), {})  # first available agreement
        out.append("global scripts: " + ", ".join(k[14:] for k in used if k.startswith("global script ")))
        out.append("mods: " + ", ".join(k[4:] for k in used if k.startswith("mod ") and k != "mod loading order"))
        # Which alpha and systems played tells a logic bug from math that differs between systems.
        builds = {v["text"].partition("\n")[0].removeprefix("=== Lockstep: ").partition(" The times")[0] for v in ps.values() if v["text"].startswith("=== Lockstep:")}
        out.append("build: %s; multiplayer version %s" % (" / ".join(sorted(builds)) or "unknown", used.get("multiplayer version", "unknown")))
        if len(available) == 1:
            out += [ln for ln in ps[base]["text"].splitlines() if "DESYNC!" in ln]
        for other in available[1:]:
            out.append(f"P{base} vs P{other}")
            a, b = agreed[base], agreed[other]
            out += ["differs: %s: %s / %s" % (k, a.get(k, "-"), b.get(k, "-")) for k in sorted(a.keys() | b.keys()) if a.get(k) != b.get(k)]
            verdict = compare(comparison_log(ps[base]["text"]), comparison_log(ps[other]["text"]),
                              guest=other if base == 1 else None)
            if base != 1:
                # The two-log comparison uses host and joiner as column labels.
                labels = {"host": f"P{base}", "joiner": f"P{other}", "Host": f"P{base}", "Guest": f"P{other}"}
                verdict = [re.sub(r"\b(?:the )?(host|joiner|Host|Guest)\b", lambda m: labels[m[1]], row) for row in verdict]
            out += verdict
        out += ["  player %d: %s" % (p, note) for p in available for note in object_notes(ps[p]["text"])]
    return "\n".join(out) if out else "No desync evidence."


def gather(names, fetch, decrypt):
    """fetch(name) -> bytes or None (no file); decrypt(bytes) -> str, raises on failure."""
    lines, failed = [], []
    for n in names:
        data = fetch(n)
        if data is None:
            continue
        try:
            lines += decrypt(data).splitlines()
        except Exception:
            failed.append(n)
    return lines, failed


def read_env(path):
    for ln in open(path):
        k, sep, v = ln.strip().partition("=")
        if sep and not k.startswith("#"):
            os.environ.setdefault(k, v)


def make_fetch():
    curl = os.environ.get("STATS_CURL", "curl")
    user = "%s:%s" % (os.environ["B2_KEY_ID"], os.environ["B2_APP_KEY"])

    def fetch(name):
        try:
            p = subprocess.run([curl, "--silent", "--max-time", "60", "--aws-sigv4", "aws:amz:eu-central-003:s3", "--user", user,
                                "--write-out", "%{http_code}", "--output", "-", "%s/%s/%s.log.enc" % (ENDPOINT, BUCKET, name)],
                               capture_output=True)
        except FileNotFoundError:
            sys.exit("curl not found: %s" % curl)
        code = p.stdout[-3:]
        if code == b"404":
            return None
        if code != b"200":
            print("warning: %s.log.enc not downloaded (%s), skipped" % (name, "HTTP " + code.decode() if p.returncode == 0 else "curl exit %d" % p.returncode), file=sys.stderr)
            return None
        return p.stdout[:-3]

    return fetch


def decrypt(data):
    p = subprocess.run(["openssl", "enc", "-d", "-aes-256-cbc", "-pbkdf2", "-pass", "env:STATS_FILE_KEY"],
                       input=data, capture_output=True, check=True)  # key stays in the environment
    return p.stdout.decode("utf-8", "replace")


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--days", type=int, default=7)
    ap.add_argument("--dir")
    ap.add_argument("--env")
    ap.add_argument("--desyncs", action="store_true")
    ap.add_argument("--out")
    a = ap.parse_args()
    if a.out and not a.desyncs:
        ap.error("--out needs --desyncs")
    if a.dir:
        lines = []
        for n in sorted(os.listdir(a.dir)):
            if n.endswith(".log"):
                lines += open(os.path.join(a.dir, n), encoding="utf-8", errors="replace").read().splitlines()
        failed = []
    else:
        if a.env:
            read_env(a.env)
        for k in ("B2_KEY_ID", "B2_APP_KEY", "STATS_FILE_KEY"):
            if not os.environ.get(k):
                sys.exit("%s is not set" % k)
        now = datetime.now(timezone.utc)
        names = [(now - timedelta(hours=h)).strftime("%Y/%m/%d/%H") for h in range(a.days * 24, -1, -1)]
        lines, failed = gather(names, make_fetch(), decrypt)
    print(report_desyncs(lines, a.out) if a.desyncs else summarize(lines))
    for n in failed:
        print("could not decrypt %s, skipped" % n)


if __name__ == "__main__":
    main()
