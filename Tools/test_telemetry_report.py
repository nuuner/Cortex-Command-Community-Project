import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import telemetry_report as t

KEYS = ("v match seq final ver os player link activity scene played_s updates ping_typ ping_worst "
        "delay_now delay_max waits wait_ms frame_typ_ms frame_worst_ms desyncs repairs repair_bytes "
        "lost sent end").split()


def line(ip, **kw):
    d = dict(v=1, match="a", seq=1, final=1, ver=16, os="mac", player=1, link="direct", activity="Duel",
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
assert "10.0.0.0/24: 2" in out and "10.0.9.0/24: 1" in out
assert t.summarize([]) == "No matches."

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
