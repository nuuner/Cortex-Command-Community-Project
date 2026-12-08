"""Download, decrypt and summarize the multiplayer match telemetry from B2.

Reads B2_KEY_ID, B2_APP_KEY and STATS_FILE_KEY from the environment or from --env FILE (KEY=value lines).
`--dir PATH` reads already decrypted .log files instead of downloading.
"""
import argparse
import os
import statistics
import subprocess
import sys
from collections import Counter, defaultdict
from datetime import datetime, timedelta, timezone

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
    try:
        d.update({k: int(d[k]) for k in NUMERIC})
    except ValueError:
        return None
    d["ip"] = f[1]
    return d


def summarize(lines):
    last, skipped = {}, 0
    for ln in lines:
        if not ln.strip():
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
    for m in matches.values():  # both players see the same desyncs, so take the larger count per match
        s = scenes[m[0]["scene"]]
        s[0] += max(r["desyncs"] for r in m)
        s[1] += max(r["repairs"] for r in m)
    for name, (d, rp) in sorted(scenes.items()):
        out.append("%s: desyncs %d repairs %d" % (name, d, rp))
    links = Counter(m[0]["link"] for m in matches.values())
    out.append("relay %d direct %d" % (links["relay"], links["direct"]))
    nets = Counter(".".join(m[0]["ip"].split(".")[:3]) + ".0/24" for m in matches.values())
    out.append("By IP /24:")
    out += ["  %s: %d" % kv for kv in nets.most_common(10)]
    return "\n".join(out)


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
    a = ap.parse_args()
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
    print(summarize(lines))
    for n in failed:
        print("could not decrypt %s, skipped" % n)


if __name__ == "__main__":
    main()
