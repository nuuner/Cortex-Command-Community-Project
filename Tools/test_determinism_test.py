import os
import sys
import tempfile
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import determinism_test as d

NAME = "Duel on Hills, seed 0"
OPTIONS = SimpleNamespace(exe="game", windowed=False, verify_windowed=False, runs=1, timeout=1, verify_only=True)


def verify(trace_text):
    """Runs a verify-only scenario over a recorded trace. Returns whether it passed, what the game was run with, and the settings afterwards."""
    calls = []
    with tempfile.TemporaryDirectory() as folder, patch.object(d, "run_game", lambda exe, scenario, checker, *rest: (calls.append(checker), (True, ""))[1]):
        trace = Path(folder) / "Duel_on_Hills,_seed_0.trace"
        settings = trace.with_name("Duel_on_Hills,_seed_0.Settings.ini")
        settings.write_text("recorded")
        if trace_text is not None:
            trace.write_text(trace_text)
        return d.test_scenario(NAME, [], OPTIONS, Path(folder)), calls, settings.read_text()


def test_verify_only_never_records():
    passed, calls, _ = verify("1 0 label\n")
    assert passed and [call[0] for call in calls] == ["-determinism-verify"], calls


def test_verify_only_keeps_recorded_settings():
    assert verify("1 0 label\n")[2] == "recorded"


def test_verify_only_fails_without_trace():
    for text in (None, ""):
        passed, calls, _ = verify(text)
        assert not passed and not calls, (text, calls)


for name, test in list(globals().items()):
    if name.startswith("test_"):
        test()
        print(name, "passed")
