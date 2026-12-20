#!/usr/bin/env python3
"""Exercise four lobby-launched Duels in the same two processes on a local display. The host restarts the third, which starts the fourth by itself.

Run from the worktree with python3 Tools/duel_lan_test.py --exe build/CortexCommand.
Pass --output PATH to keep isolated settings, console logs and screenshots.
Pass --online list|code|relay|mixed to play through a local lobby server instead of the LAN.
Pass --server-delay-ms 50 with --online to have the lobby server 50 ms further away each way, through a proxy.
Pass --host-menu to test the private hosting shortcut and return to local setup.
Pass --chat to check lobby chat, then chat in the running and paused match.
With --group --force-desync 300, P3 diverges. Add --stats to check local reports, or omit it to check the reporting opt-out.
Pass --group to launch four people through the LAN menu, including a cancelled launch and retry. Add --chat to exercise session controls and rematches.
Pass --change-setup to have the host go back to the planet with the joiner in its lobby, and pick another Duel site there before the first match.
Pass --disband button|main|solo|mode to have the host go back to the planet with the joiner in its lobby, and end the game there: with Disband Lobby, by going to the main menu, or by checking that a single-player activity is blocked before disbanding.
Pass --force-resync 600 to have the host rebuild both games in the first match, through the relay with --online relay.
Pass --fog --force-desync 300 to give both teams fog, and have the joiner change a box of its own alone, for the two to find and correct in the first match.
Pass --stats to have both games report match stats to a local lobby server, and check the lines it stores. --stats ADDRESS sends them to ADDRESS instead, such as - or a name that doesn't resolve, and only checks that the matches play.
With --stats and --force-desync, both games' evidence of the desync is checked against their full logs. Set CCCP_NET_EVIDENCE_PAD=5000 or 400000 to make it longer.
With --stats and --force-resync, both games' evidence of the rebuild is checked to be stored whole.
Without --stats both games get -net-no-stats, so that no test run reports to the public lobby server.
Set CCCP_NET_TEST_LOAD_DELAY_S=15 to have both games take 15 s longer to load the first match.
"""

import argparse
import contextlib
import heapq
import itertools
import os
import re
import selectors
import signal
import socket
import subprocess
import tempfile
import threading
import time
from pathlib import Path

from compare_lockstep_logs import compare
from lockstep_test import MACOS_ARGS
from telemetry_report import is_desync, rebuild_desyncs, report_desyncs

SIM_VERSION = 31  # NetLobby::c_SimVersion
MATCHES = 4  # Ended by the host, won, restarted by the host, and lost when the host freezes the joiner.

HOST = """wait 5500
shot main
click 480 158
wait 2500
click 110 49
click 100 263
click 604 160
wait 500
shot scene
click 848 190
wait 500
@pick
click 310 237
shot hosting
touch HOST
waitfile JOINED
waitlan ready 2
click 680 76
lanstate previous_scene
button 3 1
wait 120
button 3 0
wait 200
lanstate restored_scene
button 3 1
wait 120
button 3 0
wait 700
shot changed
touch CHANGED
waitfile READY
waitlan ready 2
click 687 467
waitlan tick 120
shot game
waitlan paused 0
key 41
waitlan paused 1
touch PAUSED
waitfile RESUME
waitlan paused 1
rel 0 -90
click 480 216
waitlan paused 0
shot play
touch PLAY
waitfile PAUSED2
waitlan paused 1
key 41
waitlan paused 0
key 41
waitlan paused 1
openendprompt
shot confirm
openendprompt
key 41
waitlan paused 1
shot canceled
openendprompt
key 40
waitlan hosting 1
waitlan occupied 3
shot returned
touch Data/Base.rte/win-next
touch RETURNED
waitfile READY2
waitlan ready 2
click 687 467
waitlan tick 120
shot rematch
touch REMATCH
waitfile WIN
waitlan returnprompt 1
keydown 44
waitlan hosting 1
keyup 44
waitlan occupied 3
shot won
touch Data/Base.rte/win-done
touch WON
waitfile READY3
waitlan ready 2
click 687 467
waitlan tick 120
key 41
waitlan paused 1
key 66
wait 400
lanstate restartprompt
key 40
wait 800
shot ending
waitlan active 0
waitlan tick 120
lanstate restarted
touch INTERRUPT
waitfile OFFLINE
wait 4800
shot interrupted
touch RESTORE
waitlan paused 0
wait 600
shot reconnected
touch LAST
waitfile FROZEN
wait 2200
key 41
shot leaveprompt
key 41
shot waiting
wait 2400
shot reconnecting
key 59
shot continue_prompt
key 41
waitlan participants 1
waitlan returnprompt 1
shot alone
keydown 44
waitlan hosting 1
keyup 44
shot disconnected
touch FINISHED
quit"""

JOINER = """wait 6000
waitfile HOST
click 480 178
wait 2300
shot games
@join
waitlan occupied 3
shot joined
key 41
waitlan joined 0
wait 1800
shot back
@rejoin
waitlan occupied 3
click 480 76
waitlan device 0
lanstate keyboard
click 480 76
waitlan device 1
lanstate restored
click 365 237
wait 900
click 687 467
shot sameteam
click 365 262
wait 900
click 687 467
wait 800
lanstate ready_before_change
touch JOINED
waitfile CHANGED
waitlan ready 0
shot changed
click 687 467
wait 500
touch READY
waitfile PAUSED
waitlan paused 1
shot paused
key 41
testguestrequests
key 66
lanstate restricted
key 67
shot guest_leave
key 41
touch RESUME
waitfile PLAY
waitlan paused 0
key 41
waitlan paused 1
shot paused2
touch PAUSED2
waitfile RETURNED
waitlan occupied 3
waitlan ready 0
shot returned
touch Data/Base.rte/win-next
click 687 467
wait 500
touch READY2
waitfile REMATCH
wait 400
shot rematch
touch WIN
waitfile WON
waitlan occupied 3
waitlan ready 0
shot won
touch Data/Base.rte/win-done
click 687 467
wait 500
touch READY3
waitfile LAST
waitfile FINISHED
waitlan active 0
shot disconnected
quit"""

# Exercise the ordinary activity entry points with fresh players and globals. The
# second game loses a soldier through the regular Duel winner check.
PROBE = """
local startDuel = Duel.StartActivity
function Duel:StartActivity(isNewGame)
    -- A game rebuilt from the host's starts again, not as a new game.
    if not isNewGame then
        return startDuel(self, isNewGame)
    end
    assert(not _G.previousDuel and not package.loaded.previousDuel)
    startDuel(self, isNewGame)
    local first, second = self:GetPlayerBrain(0), self:GetPlayerBrain(1)
    assert(first and second and first.Team ~= second.Team and first.Health > 0 and second.Health > 0)
    assert(UInputMan:GetControlScheme(1).Preset == InputScheme.NoPreset)
    print("Fresh Duel with opposing soldiers and custom controls")
    _G.previousDuel = first.UniqueID
    package.loaded.previousDuel = true
    -- A multiplayer game locks Lua's files down to reading, so the flags for the second game aren't removed but outdone.
    local function exists(path)
        local file = LuaMan:FileOpen(path, "r")
        if file < 0 then
            return false
        end
        LuaMan:FileClose(file)
        return true
    end
    if exists("Base.rte/win-next") and not exists("Base.rte/win-done") then
        second.ToDelete = true
    end
end

-- A glow at each brain's AboveHUDPos twice a second. Each machine draws a different player's HUD, so a position that went by its own drawing would desync the matches.
local updateDuel = Duel.UpdateActivity
function Duel:UpdateActivity()
    updateDuel(self)
    self.hudProbeUpdates = (self.hudProbeUpdates or 0) + 1
    if self.hudProbeUpdates % 30 == 0 then
        for player = Activity.PLAYER_1, Activity.PLAYER_2 do
            local brain = self:GetPlayerBrain(player)
            if MovableMan:IsActor(brain) then
                local glow = CreateMOPixel("Teleporter Glow Short", "Base.rte")
                glow.Pos = brain.AboveHUDPos
                MovableMan:AddParticle(glow)
            end
        end
    end
end
"""

# Fog of War for both teams, made at the start the way activities with it make it. Duel makes none of its own.
FOG_PROBE = """
local startWithoutFog = Duel.StartActivity
function Duel:StartActivity(isNewGame)
    startWithoutFog(self, isNewGame)
    if isNewGame then
        for team = Activity.TEAM_1, Activity.TEAM_2 do
            SceneMan:MakeAllUnseen(Vector(4, 4), team)
        end
    end
end
"""

# The host types a line with what the game has to clean out of it, while holding a key: a tab, a letter that isn't ASCII, and more than 80 characters.
CHAT_TEXT = "a\tb\u010d " + "x" * 100
CHAT_EXPECTED = "ab " + "x" * 77
# Then it opens the box, types W (a real key-down and key-up) and more text, and cancels with Escape: none of it may reach the soldier, and Escape must not pause.
# modkey takes a scancode and SDL modifier mask. Toggle back while the draft is open.
HOST_CHAT = ("key 53\nshot console_notice\nmodkey 40 256\nlanstate fullscreen\n"
             f"keydown 7\nkey 40\ntype {CHAT_TEXT}\nmodkey 40 256\nlanstate draft_windowed\nkey 40\nkeyup 7\n"
             "wait 1500\nkey 40\nkey 26\ntype zz\nkey 41\nwait 1000\nlanstate chat_escape\n")
# The joiner opens the box and types part of a line to see the box, wipes it with Backspace, sends a line with letters of all three languages and takes a picture of it,
# types a word and takes one letter back, then pages through the single-line history without losing the draft.
# Once the lines have timed out, opening and dismissing an empty chat should bring the newest one back briefly.
CYRILLIC = "Привіт, ґаво! Ўсё ok"
JOINER_CHAT = ("modkey 53 512\nshot paused_notice\n"
               f"key 40\ntype pau\nshot chat_box\nkey 42\nkey 42\nkey 42\ntype {CYRILLIC}\nkey 40\nwait 800\nshot chat_cyrillic\n"
               "key 40\ntype жу\ntype к\nkey 42\nlanstate chat_backspace\nkey 75\nshot chat_older\nkey 78\nlanstate chat_latest\n"
               "key 41\nwait 12000\nlanstate chat_after_12s\nkey 40\nkey 41\nlanstate chat_linger\n")


# How each mode hosts and joins through the screens: the host's Multiplayer list, and the joiner's name box, Join Game, or code box and Join by code.
PICK = {None: "click 370 139\nclick 370 170", "list": "click 370 139\nclick 370 185", "code": "click 370 139\nclick 370 200"}
NAME = "type Test {}\nkey 40"
JOIN = "click 658 356"
JOIN_CODE = "click 285 386\ntypefile ../CODE.flag\nclick 390 386"
LAN_CHECK_FIELDS = ("hosting", "joined", "peer", "scene", "team1", "team2", "ready", "controls",
                    "active", "overlay", "ending", "fire", "online", "relayed", "code", "server", "chat", "picking", "hosting_text", "error",
                    "slot", "occupied", "names", "teams", "cpus", "revision", "ready_mask", "route", "phase",
                    "listed", "match", "tick", "view", "activity", "agreement", "max_wire_bytes", "fullscreen", "console", "notice")

# The host goes back to the planet with the joiner in its lobby, stays there for longer than the lobby's timeout, picks another Duel site,
# and puts itself on its team again. The joiner looks while the host is picking and once it has picked, and puts itself on its team again.
HOST_PICK = ("key 41\nwait 700\nshot picking\ntouch PICKING\nwait 20000\nclick 607 228\nwait 500\nclick 848 190\nwait 700\n"
             "click 310 237\nwait 500\nshot repicked\ntouch REPICKED\n")
# The joiner's click on its team while the host picks is dropped: the joiner places itself again once the host has picked.
JOINER_PICK = "waitfile PICKING\nwait 800\nlanstate host_picking\nclick 365 237\nwaitfile REPICKED\nwait 800\nlanstate after_pick\nclick 365 262\nwait 900\n"

# The host goes back to the planet with the joiner in its lobby, and ends the game from there; the joiner looks once the host has.
# Disband Lobby; Escape to the main menu; or try Keepie Uppie (one player) before explicitly disbanding.
DISBAND = {"mode": "click 320 53\nclick 320 70", "button": "click 64 508", "main": "key 41", "solo": "click 110 49\nclick 100 248\nshot blocked\nclick 64 508"}
HOST_DISBAND = "{}\nwait 400\nshot confirm_exit\n{}\nwait 700\nshot disbanded\ntouch DISBANDED\nquit"
JOINER_DISBAND = "waitfile DISBANDED\nwait 1500\nlanstate host_gone\nquit"


def scripts(online, server_delay_ms=0, chat=False, change_setup=False, disband=None):
    """The host's and the joiner's script for a mode. Online, both type a name with a space in it, which is cleaned out."""
    host, joiner = plain_scripts(online, server_delay_ms)
    if change_setup:
        # Then the host changes the scene with the Scene button, as without this.
        host = host.replace("waitfile JOINED\nwaitlan ready 2\n", "waitfile JOINED\nwaitlan ready 2\n" + HOST_PICK + "waitlan assigned 3\n", 1)
        joiner = joiner.replace("touch JOINED\n", "touch JOINED\n" + JOINER_PICK, 1)
        assert HOST_PICK in host and JOINER_PICK in joiner
    if chat:
        # Set 12 lines and full volume in Online. Clicking each knob again must leave its value alone.
        host = host.replace("shot main", """shot main
click 480 219
wait 1600
click 244 270
click 661 213
click 661 213
click 713 253
click 713 253
shot online_settings
click 480 406
wait 1600""", 1)
        host = host.replace("touch LAST", "key 40\ntype Unsent\ntouch LAST", 1)
        host = host.replace("shot continue_prompt\nkey 41", "shot continue_prompt\nkey 40", 1)
        # Exercise the lobby control channel separately from in-match chat. A message
        # from either side must not change the setup revision or clear Ready.
        host = host.replace("waitlan ready 2", """waitlan ready 2
waitlan lobbychat 1
click 290 443
type Привет, друзья!я
keydown 42
wait 35
keyup 42
wait 200
click 548 443
waitlan lobbychat 3
waitlan ready 2
shot lobbychat
waitfile DRAFT""", 1)
        joiner = joiner.replace("touch JOINED", """click 290 443
type Hello, ёж!
key 40
touch JOINED
waitlan lobbychat 2
wait 400
testchatburst
waitlan lobbychat 3
shot lobbychat
type Draft
key 53
modkey 40 256
shot lobby_fullscreen
modkey 40 256
lanstate lobby_windowed
touch DRAFT""", 1)
        # Send the guest's unsent draft after the host switches scenes.
        # A long word wraps onto two rows after the sender, leaving one row for its neighbor.
        joiner = joiner.replace("shot changed", f"""shot changed
click 548 443
waitlan lobbychat 4
shot draft
waitfile DRAFTSEEN
wait 400
type {"W" * 80}
key 40
waitlan lobbychat 5
wait 400
type Sixth
key 40
waitlan lobbychat 6
key 75
shot lobby_older
key 78
shot lobby_latest
move 290 400
wheel 0.25
wheel 0.25
wheel 0.25
lanstate wheel_partial
wheel 0.25
lanstate wheel_full
wheel -1
lanstate wheel_back""", 1)
        host = host.replace("touch CHANGED", "touch CHANGED\nwaitlan lobbychat 4\nshot draft\ntouch DRAFTSEEN", 1)
        # The host chats in the running game, the joiner while the host has the game paused; the existing pause and resume follow.
        host = host.replace("shot game\nwaitlan paused 0", "shot game\n" + HOST_CHAT + "waitlan paused 0", 1)
        joiner = joiner.replace("shot paused\nkey 41", "shot paused\n" + JOINER_CHAT + "key 41", 1)
        assert HOST_CHAT in host and JOINER_CHAT in joiner
        host = host.replace("shot confirm\n", "shot confirm\nmodkey 40 256\nlanstate confirm_fullscreen\nmodkey 40 256\n", 1)
    if disband:
        action = DISBAND[disband]
        start = "" if disband == "mode" else "key 41\nwait 700\nshot planet\n"
        confirm = DISBAND["button"] if disband == "solo" else action
        host = host[:host.index("waitfile JOINED\n")] + "waitfile JOINED\n" + start + HOST_DISBAND.format(action, confirm)
        joiner = joiner[:joiner.index("touch JOINED\n")] + "touch JOINED\n" + JOINER_DISBAND
    return host, joiner


def plain_scripts(online, server_delay_ms):
    if not online:
        return HOST.replace("@pick", PICK[None]), JOINER.replace("@join", JOIN).replace("@rejoin", JOIN)
    host = HOST.replace("@pick", PICK["code" if online == "code" else "list"] + "\n" + NAME.format("host") + f"\nwait {1300 + 2 * server_delay_ms}")
    join_name = "click 313 177\n" + NAME.format("join") + "\nwait 300"
    trip = f"\nwait {2 * server_delay_ms}"  # What the server takes to answer, on top of the waits the screens need.
    if online == "code":
        # The joiner types the host's code in lower case and with a space, as read from the host's screen.
        return host, JOINER.replace("@join", join_name + "\nwaitfile CODE\n" + JOIN_CODE + trip).replace("@rejoin", "click 390 386" + trip)
    # The list comes from the server every 3 s, so the game that the joiner just left can show as full for that long.
    join = "waitopengame\n" + JOIN
    return host, JOINER.replace("@join", join_name + "\n" + join + trip).replace("@rejoin", join + trip)


def lan_checks(run):
    checks = {}
    # Match chat holds font slot bytes. Lobby chat keeps the original UTF-8.
    for line in (run / "process.log").read_text(encoding="latin-1").split("\n"):
        if line.startswith("LAN check\t"):
            _, label, *fields = line.split("\t")
            checks[label] = dict(zip(LAN_CHECK_FIELDS, fields, strict=True))
            if checks[label]["active"] == "0":
                checks[label]["chat"] = checks[label]["chat"].encode("latin-1").decode("utf-8")
    return checks


def stage(root, run, script, fog=False):
    # Only the probe's Lua file is private. Assets are shared read-only.
    original = root / "Data"
    dest = run / "Data"
    for part in ("Base.rte", "Activities", "Duel.lua"):
        dest.mkdir()
        for path in original.iterdir():
            if path.name != part:
                (dest / path.name).symlink_to(path, target_is_directory=path.is_dir())
        original, dest = original / part, dest / part
    dest.write_text(original.read_text() + PROBE + (FOG_PROBE if fog else ""))

    (run / "Userdata").mkdir()
    settings = run / "Userdata/Settings.ini"
    settings.write_text("""SettingsMan
    ResolutionX = 960
    ResolutionY = 540
    ResolutionMultiplier = 1
    Fullscreen = 0
    SkipIntro = 1
    MuteMaster = 1
    DisableCrashDialogs = 1
    ForceImmediatePathingRequestCompletion = 1
    Player1Scheme = InputScheme
        Device = 1
        Preset = 0
        Fire = InputMapping
            KeyMap = 17
""".replace("    ", "\t"))
    script = re.sub(r"(?m)^(touch|waitfile) ([A-Z0-9]+)$", r"\1 ../\2.flag", script)
    script = re.sub(r"(?m)^shot (\w+)$", r"lanstate \1\nshot \1", script)
    (run / "steps").write_text(script, encoding="utf-8")


def check_roles(output, expected):
    """Checks the fields of each role's labels, as expected[role][label] has them, and returns each role's checks."""
    found = {}
    for role, labels in expected.items():
        checks = found[role] = lan_checks(output / role)
        for label, fields in labels.items():
            for field, value in fields.items():
                assert checks[label][field] == value, (role, label, field, checks[label], value)
    return found


def check_change_setup(output, online=None):
    """While the host was picking on the planet both stayed in the lobby, the joiner saw it picking, and both got the newly picked scene."""
    hosting_text = f"Hosting {'an Online' if online else 'a LAN'} game with Testjoin{' (relayed)' if online == 'relay' else ''}."
    if online == "code":
        hosting_text = "Code: " + lan_checks(output / "host")["hosting"]["code"] + "   " + hosting_text
    expected = {"host": {"picking": dict(hosting="1", peer="1", picking="1", hosting_text=hosting_text), "repicked": dict(hosting="1", peer="1", picking="0", team2="-1")},
                "join": {"host_picking": dict(joined="1", peer="1", picking="1", ready="0"), "after_pick": dict(joined="1", peer="1", picking="0", team2="-1")}}
    for role, checks in check_roles(output, expected).items():
        before, picked = ("picking", "repicked") if role == "host" else ("joined", "after_pick")
        scenes = [checks[label]["scene"] for label in (before, picked, "changed")]
        assert scenes[0] != scenes[1] and scenes[1] != scenes[2], (role, "scenes before, as picked and after the Scene button", scenes)


def verify(run, role, long_agreement=False, online=None, force_resync=None, chat=False, force_desync=None, fog=False, change_setup=False):
    log = (run / "process.log").read_text(errors="replace")
    checks = lan_checks(run)
    # Loading sends nothing by itself, and home routers can forget a connection that goes quiet. CCCP_NET_TEST_LOAD_DELAY_S makes the first load long.
    silences = [int(ms) for ms in re.findall(r"sent nothing for (\d+) ms at most", log)]
    assert len(silences) == MATCHES and max(silences) < 2000, (role, "longest silences while starting, ms", silences)

    def check(label, **expected):
        for field, value in expected.items():
            assert checks[label][field] == value, (role, label, field, checks[label], value)

    console = (run / "LogConsole.txt").read_text(encoding="utf-8", errors="replace")
    assert "is too long to send" not in console, (role, console[-3500:])
    if long_agreement:
        # Unpadded lobby messages may be split too, so it is the longest one that has to be the long agreement.
        sizes = [int(n) for n in re.findall(r"Lobby: a message of (\d+) bytes went out in \d+ pieces\.", console)]
        assert sizes and max(sizes) > 3000, (role, sizes, console[-3500:])
    assert console.count("PRINT: Fresh Duel with opposing soldiers and custom controls") == MATCHES, console[-3500:]
    hashes = re.findall(r"ran (\d+) updates, (\d+) state hashes matched", log)
    assert len(hashes) == MATCHES and all(int(count) > 0 for _, count in hashes), hashes
    corrections = re.findall(r"set to the host's (\d+) times, and the machines were rebuilt from the host's game (\d+) times\.", log)
    if force_desync:
        # The joiner's forced difference is found, and the one correction that follows mends it for the rest of the match.
        assert log.count("Lockstep: DESYNC!") == 1, (role, "desyncs found", re.findall(r"Lockstep: DESYNC!.*", log))
        if fog and role == "join":
            # With fog, the difference is in the fog alone, which only copying tiles of it mends.
            copied = re.findall(r"removed \d+ and copied (\d+) tiles of terrain and fog", log)
            assert copied and int(copied[0]) > 0, (role, "tiles copied", copied)
    # A forced rebuild or desync happens in the first match only.
    first = ("1" if force_desync else "0", "1" if force_resync else "0")
    assert "DESYNCED" not in log and corrections == [first] + [("0", "0")] * (MATCHES - 1), corrections
    assert log.count("starting a game from the menus") == MATCHES
    # What players send in when something goes wrong: every game of the session, with how it was set up and how it ended.
    sent_log = (run / ("LogMultiplayerHost.txt" if role == "host" else "LogMultiplayerJoiner.txt")).read_text(encoding="utf-8", errors="replace")
    connection = "Lockstep: playing through the server's relay." if online == "relay" else "Lockstep: playing directly."
    for line in ("The game as set up in the lobby:", "What both machines agreed on:", "Lockstep: the game ended at update", "Lockstep: ran ", connection):
        assert sent_log.count(line) == MATCHES, (role, line, sent_log[-3500:])
    # Nobody's address goes into what players send in, only the lobby server's that the stats go to.
    address = re.search(r".*\b\d{1,3}(\.\d{1,3}){3}\b.*", re.sub(r".*Lockstep: the stats server is \S+, found in .*", "", sent_log + console))
    assert not address, (role, address[0])
    if chat:
        transcript = "P2 Testjoin: Hello, ёж! | P1 Testhost: Привет, друзья! | P2 Testjoin: Burst"
        check("lobbychat", chat=transcript, ready_mask="2")
        check("draft", chat=transcript + " | P2 Testjoin: Draft")
        if role == "join":
            check("lobby_fullscreen", chat=transcript, fullscreen="1", console="0", notice="1")
            check("lobby_windowed", chat=transcript, fullscreen="0")
            check("lobby_older", ready_mask="0")
            # The transcript is unchanged. Check the visible range after each input.
            previous = "LAN check\tdraft\t"
            for label, page in (("lobby_older", "4-5"), ("lobby_latest", "5-6"), ("wheel_partial", None),
                                ("wheel_full", "4-5"), ("wheel_back", "5-6")):
                marker = f"LAN check\t{label}\t"
                section = log[log.index(previous):log.index(marker)]
                assert re.findall(r"Lobby chat showing (\d+-\d+)", section) == ([page] if page else []), (label, section)
                previous = marker
            check("paused", console="0", notice="0", fullscreen="0")
            check("paused_notice", console="0", notice="1", overlay=checks["paused"]["overlay"])
            check("chat_after_12s", notice="0")
            assert "Lobby burst: 1 0" in log
            assert checks["lobbychat"]["revision"] == checks["ready_before_change"]["revision"]
        # Both machines apply both lines, the cleaned one that the host typed and the one that went out in the paused game.
        assert f"Lockstep chat: opened, released {1 if role == 'host' else 0} keys." in sent_log, sent_log[-3500:]
        assert f"Lockstep chat: player 1: {CHAT_EXPECTED}\n" in sent_log, sent_log[-3500:]
        assert f"Lockstep chat: player 2: {CYRILLIC}\n" in sent_log, sent_log[-3500:]
        assert sent_log.count("Lockstep chat: player") == 2, sent_log[-3500:]
        # The "zz" was not sent (the count above), and the box is closed with the game still running. Sent input lines are not logged, so that W's key-down stayed out of the stream is not checked.
        if role == "host":
            settings = (run / "Userdata/Settings.ini").read_text(errors="replace").splitlines()
            assert "\tChatHeight = 12" in settings and "\tChatVolume = 100" in settings
            check("console_notice", console="0", notice="1", chat="")
            check("fullscreen", fullscreen="1", chat="")
            check("draft_windowed", fullscreen="0", chat="Say: " + CHAT_EXPECTED + "_")
            check("chat_escape", notice="0")
            check("confirm_fullscreen", fullscreen="1", overlay=checks["confirm"]["overlay"])
            assert "Say:" not in checks["chat_escape"]["chat"] and checks["chat_escape"]["overlay"] == "", checks["chat_escape"]
    if chat and role == "join":
        # The host's name is Testhost; its line shows with the name, the box shows what is typed, and a line is gone after 10 s and after a new match.
        assert f"Testhost: {CHAT_EXPECTED}" in checks["paused"]["chat"], checks["paused"]
        assert checks["chat_box"]["chat"].endswith("Say: pau_"), checks["chat_box"]
        assert checks["chat_older"]["chat"].startswith(f"Testhost: {CHAT_EXPECTED} | "), checks["chat_older"]
        check("chat_latest", chat=checks["chat_backspace"]["chat"])
        check("chat_after_12s", chat="")
        assert checks["chat_cyrillic"]["chat"].startswith("You: "), checks["chat_cyrillic"]
        check("chat_linger", chat=checks["chat_cyrillic"]["chat"])
        assert "You: " not in checks["rematch"]["chat"], checks["rematch"]
        # Each letter is one font slot, so the word with one letter taken back has two characters between the prompt and the cursor.
        assert re.search(r"Say: [^_]{2}_$", checks["chat_backspace"]["chat"]), checks["chat_backspace"]
    check("returned", peer="1", active="0", ending="You ended the game." if role == "host" else "Testhost ended the game.")
    assert "won the last game" in checks["won"]["ending"], checks["won"]
    if role == "host":
        check("hosting", hosting="1")
        check("changed", hosting="1", peer="1")
        # Left goes back one scene. Two right clicks revisit the original scene and advance one more.
        check("previous_scene", ready_mask="0")
        check("restored_scene", scene=checks["repicked" if change_setup else "hosting"]["scene"])
        assert len({checks[label]["scene"] for label in ("previous_scene", "restored_scene", "changed")}) == 3
        if not change_setup:
            check("changed", scene="Missions.rte/Highlands Bunkers")
        check("game", active="1")
        check("play", active="1", overlay="")
        assert "End this match for everyone?" in checks["confirm"]["overlay"]
        assert "PAUSED" in checks["canceled"]["overlay"]
        assert "Leave this match?" in checks["leaveprompt"]["overlay"]
        assert "Restart this match for everyone?" in checks["restartprompt"]["overlay"]
        # The ending is said over the stopped game before the lobby.
        check("ending", active="1", overlay="You restarted the game.")
        # The joiner came back, was put on its team and got ready, and the game started, all without a click.
        check("restarted", active="1", hosting="0")
        assert "P2 Testjoin reconnecting" in checks["interrupted"]["overlay"]
        check("reconnected", active="1", overlay="", match=checks["interrupted"]["match"])
        assert int(checks["reconnected"]["tick"]) > int(checks["interrupted"]["tick"])
        assert log.count("Lockstep reconnect verified") == 1
        assert "Testjoin" in checks["waiting"]["overlay"]
        assert "P2 Testjoin reconnecting" in checks["reconnecting"]["overlay"]
        assert "[F2] Continue without P2" in checks["reconnecting"]["overlay"]
        assert "Continue without P2?" in checks["continue_prompt"]["overlay"]
        if chat:
            assert "Say: Unsent_" in checks["continue_prompt"]["chat"]
        check("alone", active="1")
        reason = "was removed by the host" if chat else "timed out"
        assert "Lockstep removed: P2" in log and f"Testjoin {reason}." in log, log[-2500:]
        check("disconnected", hosting="1", peer="0", ending="Team 1 won the last game.")
    else:
        check("joined", joined="1", peer="1")
        check("back", joined="0", active="0")
        check("keyboard", controls="Keyboard", fire="17")
        check("restored", controls="Mouse + Keys", fire="17")
        check("sameteam", joined="1", ready="0", team1="0", team2="-1")
        check("ready_before_change", ready="1")
        check("changed", joined="1", peer="1", ready="0", team1="0", team2="1")
        assert change_setup or checks["joined"]["scene"] != checks["changed"]["scene"]
        assert "PAUSED" in checks["paused"]["overlay"] and "PAUSED" in checks["paused2"]["overlay"]
        assert log.count("sent restricted guest requests") == 1, log[-2500:]
        assert checks["restricted"]["overlay"] == checks["paused"]["overlay"]
        assert "Leave this match?" in checks["guest_leave"]["overlay"]
        check("returned", ready="0", ready_mask="0", team2="1")
        check("won", ready="0", ready_mask="0", team2="1")
        check("rematch", active="1", fire="17")
        check("disconnected", active="0", peer="0", joined="0")
        assert checks["disconnected"]["ending"] in ("Lost the connection to Testhost.", "Testhost left the game.", "The host removed you from the game.")
    # In the lobby before and after each match: online and relayed as the mode says, and the server answering.
    lobby = ("changed", "returned", "won") if role == "host" else ("joined", "changed", "returned")
    for label in lobby:
        check(label, online="1" if online else "0", relayed="1" if online == "relay" else "0", server="")
    if role == "host":
        # The rematches reopen the lobby under the code it had.
        code = checks["changed"]["code"]
        assert len(code) == (6 if online else 0), checks["changed"]
        # The code that the host showed first is the one it keeps.
        check("hosting", code=code)
        check("returned", code=code)
        check("won", code=code)
    print(f"{role} passed {MATCHES} matches with {hashes} (updates, matched hashes)")


def stored_lines(stats_dir):
    lines = [line for path in sorted(stats_dir.glob("*.log")) for line in path.read_text().splitlines()]
    assert all(re.match(r"^\d+\tsrc1_[0-9a-f]{32}\t", line) for line in lines), "Unexpected telemetry source field"
    return lines


def check_stats(stats_dir):
    """Both players' last reports of each of the matches got stored, under one match id per match, with how the match ended and that it was played."""
    reports = []
    for line in stored_lines(stats_dir):
        if not is_desync(line):
            _, _, *pairs = line.split("\t")
            reports.append(dict(pair.split("=", 1) for pair in pairs))
    finals = [report for report in reports if report["final"] == "1"]
    matches = list(dict.fromkeys(report["match"] for report in finals))
    assert len(matches) == MATCHES, ("final reports", finals)
    # The host ends the first match for both, the second is won, the third restarted, and in the fourth the host wins when the frozen joiner times out.
    ends = (("left", "left"), ("finished", "finished"), ("left", "left"), ("finished", "lost left"))
    for match, match_ends in zip(matches, ends):
        lines = [report for report in finals if report["match"] == match]
        assert sorted(report["player"] for report in lines) == ["1", "2"], ("final reports of a match", lines)
        for report in lines:
            assert report["end"] in match_ends[int(report["player"]) - 1].split(), ("end", match_ends, report)
            assert int(report["updates"]) > 0 and int(report["played_s"]) > 0, report
    assert all(report["end"] == "running" for report in reports if report["final"] == "0"), reports
    print(f"stats: {len(reports)} reports stored, the last of both players for each of {len(matches)} matches")
    return matches


def check_evidence(output):
    """Both players' evidence of the first match's desync got stored, without names or chat, and tells what their full logs tell of that match.
    CCCP_NET_EVIDENCE_PAD adds a line of that many letters to the evidence. 400000 of them take more than the 256 pieces sent, so the last piece says the rest was left out."""
    lines = [line for line in stored_lines(output / "stats") if is_desync(line)]
    desyncs = list(rebuild_desyncs(lines))
    assert [(desync["n"], sorted(desync["players"])) for desync in desyncs] == [(1, [1, 2])], ("desyncs stored", [(d["match"], d["n"], sorted(d["players"])) for d in desyncs])
    players = desyncs[0]["players"]
    texts = [players[player]["text"] for player in (1, 2)]
    pad = int(os.environ.get("CCCP_NET_EVIDENCE_PAD", "0"))
    if pad >= 400000:
        assert all("\tparts=256\t" in line for line in lines), ("piece counts", {re.search(r"\tparts=\d+", line)[0] for line in lines})
        for player in players.values():
            assert 256 in player["missing"] or player["text"].endswith("\nLockstep: the rest of this desync's log was left out.\n"), player["text"][-200:]
    else:
        assert not any(player["missing"] for player in players.values()), ("missing pieces", [player["missing"] for player in players.values()])
        if pad:
            assert all(re.search(rf"(?m)^[a-z]{{{pad}}}$", text) for text in texts), "the pad line didn't come back whole"
    for text in texts:
        assert "Testhost" not in text and "Testjoin" not in text, "a player's name was sent"
        assert not any(line.startswith("Lockstep chat:") for line in text.splitlines()), "chat was sent"
    whole = compare(*((output / role / name).read_text(encoding="utf-8", errors="replace") for role, name in (("host", "LogMultiplayerHost.txt"), ("join", "LogMultiplayerJoiner.txt"))))
    starts = [index for index, line in enumerate(whole) if line.startswith("Game ")]
    assert len(starts) == MATCHES and whole[0].startswith(f"Game 1 of {MATCHES}"), whole
    evidence = compare(*texts)
    assert evidence[0].startswith("Game 1 of 1") and evidence[1:] == whole[1:starts[1]], ("evidence", evidence, "full logs", whole[:starts[1]])
    print(f"evidence: {len(lines)} pieces stored, " + ", ".join(f"player {p} {len(v['text'])} bytes in {v['parts']} parts" for p, v in players.items()) + "; " + evidence[1].strip())


def start_lobby_server(output, stats_dir=None, bind="127.0.0.1:0"):
    """Builds and starts the lobby server on a free local port, storing match stats in stats_dir if given; returns the process and its address."""
    server_dir = Path("Tools/lobby_server")
    subprocess.run(["cargo", "build", "--release"], cwd=server_dir, check=True)
    # Its output goes to a file, which never fills up the way an unread pipe would.
    log_path = output / "lobby_server.log"
    env = dict(os.environ, STATS_DIR=str(stats_dir)) if stats_dir else None
    with log_path.open("w") as log:
        server = subprocess.Popen([server_dir / "target/release/lobby_server", "--bind", bind], stdout=log, stderr=subprocess.STDOUT, env=env)
    deadline = time.monotonic() + 10
    while time.monotonic() < deadline and server.poll() is None:
        first = log_path.read_text().partition("\n")
        if first[1]:
            match = re.fullmatch(r"listening on (127\.0\.0\.1:\d+)", first[0])
            if not match:
                break
            return server, match[1]
        time.sleep(0.05)
    server.kill()
    raise RuntimeError("The lobby server didn't start: " + log_path.read_text())


def start_delay_proxy(server_address, delay, stop, drop_once=None, race=None, reports=None, mesh=None):
    """Puts the lobby server `delay` seconds further away each way, until `stop` is set; returns the thread and the address to use instead.
    Each client gets an upstream socket of its own on its own IP, so the server tells clients apart, introduces and relays them as it would without the proxy.
    By default, drop direct traffic on upstream sockets. In the relay race test, forward the first guest's direct hellos but delay the answer until both peers ask for relay."""
    host, port = server_address.rsplit(":", 1)
    server = (host, int(port))
    front = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    front.bind(("127.0.0.1", 0))
    selector = selectors.DefaultSelector()
    selector.register(front, selectors.EVENT_READ)
    upstreams = {}

    def run():
        held_reply = None
        delayed_request = None
        frozen = None
        # A pending offer discarded by the server before its direct hello.
        if race is not None:
            pending = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            pending.bind(("127.0.0.1", 0))
            selector.register(pending, selectors.EVENT_READ)
            stale = b"f" * 16
            offered = False
            rejected = None
        due, order = [], itertools.count()  # A heap of (when, order, socket, datagram, to).
        while not stop.is_set():
            for key, _ in selector.select(min(0.1, max(0.0, due[0][0] - time.monotonic())) if due else 0.1):
                with contextlib.suppress(OSError):
                    data, sender = key.fileobj.recvfrom(65536)
                    if race is not None and key.fileobj is pending:
                        if data == b"L reply\n987\nexpired" and "retried stale" in race:
                            race.add("expired")
                        elif data.startswith(b"L reply\n"):
                            race.add("accepted stale")
                        continue
                    if key.fileobj is front:
                        if race is not None and "armed" in race:
                            # P1 flushes prepare on each guest link before
                            # sending the corresponding frozen host revision.
                            if frozen is None and data.startswith(b"CCO3 data\n") and b"prepare " in data:
                                frozen = 0
                            elif frozen == 0 and data.startswith(b"CCO3 host\n"):
                                fields = data.split(b"\n")
                                if fields[7] == b"1":
                                    frozen = int(fields[11])
                                    # A rejection for a confirmed seat must do nothing.
                                    front.sendto(b"CCO3 expired\n" + fields[1] + b"\n" + fields[12].split(b",")[0] + b"\n" + fields[11], sender)
                        if mesh is not None and mesh.get("replayed") and data.startswith(b"CCO3 data\n"):
                            link = data[56:] if data[44:48] == b"CCF1" else data[44:]
                            if link[:4] in (b"CCP1", b"CCL2") and int.from_bytes(link[17:25], "big") == mesh["first"]:
                                mesh["stale"] = True
                            if data[10:26] in mesh["retired"]:
                                mesh["stale"] = True
                        # Delay the forwarding leg through P3's host relay. A real guest
                        # relay can beat it, but only one fits the shared-IP quota.
                        if mesh is not None and data.startswith(b"CCO3 data\n") and data[44:48] == b"CCF1":
                            heapq.heappush(due, (time.monotonic() + 0.025, next(order), upstreams[sender], data, server))
                            continue
                        if mesh is not None and data.startswith(b"CCO3 pairs\n"):
                            fields = data.rstrip().split(b"\n")
                            mesh.setdefault(int(fields[3], 16), []).append(tuple(fields[4:]))
                        if reports is not None and data.partition(b"\n")[0].endswith((b" stats", b" desync")):
                            reports.add(data.partition(b"\n")[0])
                        if sender not in upstreams:
                            upstreams[sender] = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
                            upstreams[sender].bind((sender[0], 0))
                            selector.register(upstreams[sender], selectors.EVENT_READ, sender)
                        if race is not None and data.startswith(b"CCO3 relay\n") and held_reply:
                            if sender == held_reply[0] and delayed_request in (None, data):
                                # The host now agrees to fallback. Give its earlier
                                # reply time to arrive before either relayed notice.
                                if "released" not in race:
                                    delayed_request = data
                                    source, payload, guest = held_reply
                                    upstreams[source].sendto(payload, guest)
                                    race.add("released")
                                heapq.heappush(due, (time.monotonic() + 0.4, next(order), upstreams[sender], data, server))
                                continue
                            if sender == held_reply[2]:
                                race.add("requested")
                        heapq.heappush(due, (time.monotonic() + delay, next(order), upstreams[sender], data, server))
                    elif sender == server:
                        if race is not None and data.startswith(b"CCO3 hosted\n"):
                            _, code, secret, rev = data.split(b"\n")
                            if not offered:
                                offered = True
                                addr = b"127.0.0.1:%d" % pending.getsockname()[1]
                                peer = b"\n".join((b"CCO3 peer", b"host", code, stale, b"e" * 16, addr, addr, b"x"))
                                heapq.heappush(due, (time.monotonic() + 0.1, next(order), front, peer, key.data))
                                heapq.heappush(due, (time.monotonic() + 0.2, next(order), pending, f"L hello\n{SIM_VERSION}\n987\n".encode() + stale, key.data))
                            if frozen and int(rev) == frozen:
                                race.add("dropped frozen")
                                continue
                            if frozen and int(rev) > frozen and "dropped frozen" in race:
                                race.add("retried frozen")
                        if race is not None and data.startswith(b"CCO3 expired\n"):
                            prefix, rev = data.rsplit(b"\n", 1)
                            if rejected is None:
                                rejected = int(rev)
                                # Deliver the right token and secret for the wrong revision.
                                data = prefix + b"\n%d" % (rejected - 1)
                            elif int(rev) > rejected:
                                race.add("retried stale")
                        if mesh is not None and data.startswith(b"CCO3 pair\n"):
                            fields = data.split(b"\n")
                            match = int(fields[1], 16)
                            if match == mesh.setdefault("first", match):
                                mesh.setdefault("retired", set()).add(fields[5])
                            # Inject an old offer after the retry has a new scope.
                            old = mesh.setdefault("old", {})
                            if key.data in old and old[key.data][0] != match:
                                front.sendto(old[key.data][1], key.data)
                                mesh["replayed"] = True
                            old.setdefault(key.data, (match, data))
                        if drop_once and data.startswith(tuple(drop_once)):
                            drop_once.remove(next(prefix for prefix in drop_once if data.startswith(prefix)))
                            continue
                        if race is not None and data.startswith(b"CCO3 peer\njoiner\n"):
                            # Both candidate addresses must pass through the proxy.
                            fields = data.split(b"\n")
                            fields[6] = fields[5]
                            data = b"\n".join(fields)
                        heapq.heappush(due, (time.monotonic() + delay, next(order), front, data, key.data))
                    elif race is not None and sender in upstreams:
                        if data.startswith(b"L hello\n"):
                            if "released" in race:
                                race.add("late probe")
                            upstreams[sender].sendto(data, key.data)
                        elif data.startswith(b"L reply\n"):
                            held_reply = (sender, data, key.data)
                        elif data.startswith(b"CCL2") and "released" in race and sender == held_reply[2] and key.data == held_reply[0]:
                            race.add("accepted late reply")
            while due and due[0][0] <= time.monotonic():
                _, _, sock, data, to = heapq.heappop(due)
                with contextlib.suppress(OSError):
                    sock.sendto(data, to)
        if race is not None:
            pending.close()
        for sock in (front, *upstreams.values()):
            sock.close()

    thread = threading.Thread(target=run, daemon=True)
    thread.start()
    return thread, "127.0.0.1:%d" % front.getsockname()[1]


def check_full(address, code):
    """A full game rejects another join without disturbing any of its current sessions."""
    host, port = address.split(":")
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
        sock.bind(("127.0.0.1", 0))
        sock.settimeout(3)
        for version, reason in ((SIM_VERSION - 1, "mismatch"), (SIM_VERSION, "full")):
            request = f"CCO3 join\n{code}\n127.0.0.1:{sock.getsockname()[1]}\n{version}"
            sock.sendto(request.encode().ljust(300), (host, int(port)))
            assert sock.recv(1201) == f"CCO3 {reason}\n{code}".encode()


def loading_leave_scripts():
    # Keep P1 in its loader, where its networking thread sends only acknowledgements
    # and heartbeats. P2 confirms Leave before the first simulation update.
    host = HOST.split("shot hosting", 1)[0].replace("@pick", PICK[None]) + """touch HOST
waitlan ready 2
click 687 467
waitfile END"""
    guest = f"""wait 5500
waitfile HOST
click 480 178
waitopengame
{JOIN}
waitlan occupied 3
click 365 262
waitlan assigned 3
click 687 467
waitlan tick 1
shot waiting
key 41
shot prompt
key 40
touch LEAVING
waitlan active 0
wait 2400
shot disconnected
quit"""
    return host, guest


def check_host_menu(exe, output):
    """Host a private game through Multiplayer, then return to local setup."""
    run = output / "host"
    run.mkdir()
    stage(Path.cwd(), run, """wait 5700
click 480 178
wait 2300
shot empty
click 652 177
wait 2400
click 100 72
shot visibility
click 100 118
click 604 160
wait 500
shot picked
click 848 190
wait 500
shot suggested
key 40
wait 1800
shot hosted
click 320 53
click 320 70
wait 600
shot local
quit""")
    server, address = start_lobby_server(output)
    try:
        env = dict(os.environ, CCCP_UI_SCRIPT=str(run / "steps"), CCCP_LOBBY_SERVER=address,
                   CCCP_SETTINGSPATH=str(run / "Userdata/Settings.ini"))
        env.pop("CCCP_NET_NAME", None)
        with (run / "process.log").open("w") as log:
            subprocess.run([exe, *MACOS_ARGS, "-net-no-stats"], cwd=run, env=env, stdout=log,
                           stderr=subprocess.STDOUT, check=True, timeout=60)
        hosted = check_roles(output, {"host": {"hosted": dict(hosting="1", online="1", activity="Base.rte/Skirmish Defense"),
                                               "local": dict(hosting="0", online="0", code="")}})["host"]["hosted"]
        assert len(hosted["code"]) == 6 and hosted["hosting_text"].startswith("Code: " + hosted["code"]), hosted
        name = hosted["names"].split(",")[0]
        assert re.fullmatch(r"[A-Z][a-z]+[A-Z][a-zA-Z]+", name), hosted
        assert name not in (run / "Userdata/Settings.ini").read_text()
        print("Host Game, suggested name, private visibility and return to local setup passed")
    finally:
        server.terminate()
        server.wait(timeout=10)


def test(exe, output, long_agreement=False, online=None, force_resync=None, server_delay_ms=0, chat=False, force_desync=None, fog=False, stats=None, change_setup=False, disband=None, leave_during_load=False):
    root = Path.cwd()
    processes = []
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as discovery:
        discovery.bind(("127.0.0.1", 0))
        port = str(discovery.getsockname()[1])
    server = proxy = None
    stop = threading.Event()
    stats_address = stats
    try:
        if online or stats == "local":
            server, server_address = start_lobby_server(output, output / "stats" if stats == "local" else None)
            if stats == "local":
                stats_address = server_address
            if server_delay_ms:
                proxy, server_address = start_delay_proxy(server_address, server_delay_ms / 1000, stop)
        steps = loading_leave_scripts() if leave_during_load else scripts(online, server_delay_ms, chat, change_setup, disband)
        for role, script in zip(("host", "join"), steps):
            run = output / role
            run.mkdir()
            stage(root, run, script, fog)
            if chat:
                # The host must change volume to reach 100%. The guest keeps independent settings.
                with (run / "Userdata/Settings.ini").open("a") as settings:
                    settings.write("\tChatVolume = 30\n" if role == "host" else "\tChatHeight = 1\n\tChatVolume = 0\n")
            # "-" keeps the LAN games off the public lobby server. With --stats it is the server that they report to.
            env = dict(os.environ, CCCP_UI_SCRIPT=str(run / "steps"), CCCP_NET_NAME="Test" + role, CCCP_LOBBY_SERVER=stats_address or "-",
                       SDL_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT="0xFFFF/0xFFFF",
                       CCCP_LAN_TEST_PORT=port, CCCP_SETTINGSPATH=str(run / "Userdata/Settings.ini"))
            env.setdefault("LP_NUM_THREADS", "1")
            if online:
                # The game is found through the server alone, not the broadcast shortcut, and the players go by the names they type.
                del env["CCCP_LAN_TEST_PORT"], env["CCCP_NET_NAME"]
                env["CCCP_LOBBY_SERVER"] = server_address
                if online == "relay":
                    env["CCCP_NET_FORCE_RELAY"] = "1"
            if leave_during_load:
                env["CCCP_NET_TEST_LOAD_DELAY_S"] = "27" if role == "host" else "0"
            if long_agreement:
                env["CCCP_NET_AGREEMENT_PAD"] = "3000"
            resync = ["-net-force-resync", str(force_resync)] if force_resync and role == "host" else []
            desync = ["-net-force-fog-desync" if fog else "-net-force-desync", str(force_desync)] if force_desync and role == "join" else []
            no_stats = [] if stats else ["-net-no-stats"]
            with (run / "process.log").open("w") as log:
                processes.append(subprocess.Popen([exe, *MACOS_ARGS, *no_stats, *resync, *desync], cwd=run, env=env, stdout=log, stderr=subprocess.STDOUT))
        deadline = time.monotonic() + 240

        def wait_for(flag):
            while not (output / (flag + ".flag")).exists():
                if time.monotonic() >= deadline or any(proc.poll() is not None for proc in processes):
                    raise RuntimeError(f"Game stopped or timed out before {flag}")
                time.sleep(0.05)

        if leave_during_load:
            wait_for("LEAVING")
            # The guest should exit before the host's delayed loader can decide.
            assert processes[1].wait(timeout=18) == 0 and processes[0].poll() is None
            checks = check_roles(output, {"join": {"disconnected": dict(active="0", joined="0", peer="0", phase="lobby",
                                                                         ending="The host didn't respond. Disconnected.")}})["join"]
            assert "Waiting for Testhost to load" in checks["waiting"]["overlay"]
            assert "Leave this match?" in checks["prompt"]["overlay"]
            log = (output / "join/process.log").read_text(errors="replace")
            assert "ran 0 updates" in log and "launch cancelled" not in log and "first update released" not in log, log[-2500:]
            print("Guest left a heartbeat-only host without claiming a group cancellation")
            return
        if online:
            # The joiner gets the code the way a player would, from the host's screen.
            wait_for("HOST")
            code = lan_checks(output / "host")["hosting"]["code"]
            assert len(code) == 6, code
            (output / "CODE.flag").write_text(f"{code[:3].lower()} {code[3:].lower()}\n")
        if online == "relay":
            wait_for("JOINED")
            check_full(server_address, code)
        if change_setup:
            # By READY both have looked at the lobby while the host was picking, after it picked, and after the Scene button. Checked at once, as a lobby lost to picking derails the rest.
            wait_for("READY")
            check_change_setup(output, online)
        if disband:
            # The host ended the game on the planet screen, and the joiner heard of it.
            for proc in processes:
                if proc.wait(timeout=max(1, deadline - time.monotonic())):
                    raise RuntimeError("Game exited with an error")
            expected = {"confirm_exit": dict(hosting="1", peer="1"), "disbanded": dict(hosting="0", hosting_text="")}
            if disband != "mode":
                expected["planet"] = dict(hosting="1", peer="1", hosting_text="Hosting a LAN game with Testjoin.")
            check_roles(output, {"host": expected, "join": {"host_gone": dict(joined="0", error="Testhost closed the game.")}})
            console = (output / "host/LogConsole.txt").read_text(encoding="utf-8", errors="replace")
            summaries = [line for line in console.splitlines() if line.startswith("Lobby: LAN host totals")]
            assert len(summaries) == 1 and re.fullmatch(
                r"Lobby: LAN host totals \(probes=0, join requests=[1-9]\d*, replies sent=[1-9]\d*, send failures=0\)\.", summaries[0]
            ), summaries
            if disband == "solo":
                blocked = lan_checks(output / "host")["blocked"]
                assert blocked["hosting"] == "1" and "cannot fit" in blocked["error"], blocked
            print(f"the host disbanded its lobby ({disband}) and the joiner heard of it")
            return
        # Restore the same process once, then test the host's decision on a second outage.
        wait_for("INTERRUPT")
        processes[1].send_signal(signal.SIGSTOP)
        (output / "OFFLINE.flag").touch()
        wait_for("RESTORE")
        processes[1].send_signal(signal.SIGCONT)
        for flag, action in (("LAST", signal.SIGSTOP), ("FINISHED", signal.SIGCONT)):
            wait_for(flag)
            processes[1].send_signal(action)
            if action == signal.SIGSTOP:
                (output / "FROZEN.flag").touch()
        for proc in processes:
            if proc.wait(timeout=max(1, deadline - time.monotonic())):
                raise RuntimeError("Game exited with an error")
        for role in ("host", "join"):
            verify(output / role, role, long_agreement, online, force_resync, chat, force_desync, fog, change_setup)
        if force_resync:
            resumed = [re.findall(r"Lockstep resumed: epoch 1 update (\d+) hash ([0-9a-f]{16})",
                                  (output / role / "process.log").read_text(errors="replace")) for role in ("host", "join")]
            assert len(resumed[0]) == 1 and resumed[0] == resumed[1], resumed
            print("Both players rebuilt at update", resumed[0][0][0], "hash", resumed[0][0][1])
        if stats == "local":
            matches = check_stats(output / "stats")
            if force_desync:
                check_evidence(output)
            elif force_resync:
                # A rebuild without a desync has no verdict to compare, only both players' evidence of it, whole.
                desyncs = list(rebuild_desyncs([line for line in stored_lines(output / "stats") if is_desync(line)]))
                stored = [(d["match"], d["n"], sorted(d["players"])) for d in desyncs]
                assert stored == [(matches[0], 1, [1, 2])], ("rebuild evidence stored", stored, "first match", matches[0])
                assert all(p["text"] and not p["missing"] for p in desyncs[0]["players"].values()), ("missing pieces", [p["missing"] for p in desyncs[0]["players"].values()])
                print("rebuild evidence: " + ", ".join(f"player {p} {len(v['text'])} bytes in {v['parts']} parts" for p, v in desyncs[0]["players"].items()))
            else:
                assert not any(is_desync(line) for line in stored_lines(output / "stats")), "evidence of a desync from matches without one"
        if online:
            # Rematches come back under the code that the first registration got.
            registrations = (output / "lobby_server.log").read_text().count("new game from")
            assert registrations == 1, ("the host registered this many games", registrations)
        if online == "relay":
            print("Full Duel rejected another guest and a mismatched client")
            # What the relay forwarded each way, for each pair it ended: the first match's has the rebuild in it.
            print(*re.findall(r"relay ended .*", (output / "lobby_server.log").read_text()), sep="\n")
    finally:
        stop.set()
        for proc in processes + ([server] if server else []):
            if proc.poll() is None:
                proc.kill()
            proc.wait()
        if proxy:
            proxy.join()


GROUP_NAMES = ("Test1", "Test2", "Test3", "W" * 32)


def controls_script(slot):
    # P1 and P3 race to pause. Every player must see the same owner.
    steps = "waitfile RACE\n"
    if slot in (1, 3):
        steps += "key 41\n"
    steps += f"""waitlan paused 1
shot race
key 40
type Hello from P{slot}
key 40
waitlan chat 4
shot messages
"""
    if slot == 2:
        steps += """key 41
testguestrequests
key 66
key 60
lanstate restricted
key 67
shot guest_leave
key 41
"""
    steps += f"touch PAUSED{slot}\n"
    if slot == 1:
        steps += "waitfile PAUSED2\nwaitfile PAUSED3\nwaitfile PAUSED4\nkey 41\n"
    steps += f"waitlan paused 0\ntouch RESUMED{slot}\n"
    if slot == 2:
        steps += "waitfile RESUMED1\nwaitfile RESUMED3\nwaitfile RESUMED4\nkey 41\n"
    steps += f"waitlan paused 1\nshot owner\ntouch OWNER{slot}\n"
    if slot == 2:
        # Leave while owning the pause. Rejoin only after P3 and P4 finish a rematch.
        steps += f"""waitfile OWNER1
waitfile OWNER3
waitfile OWNER4
key 67
key 40
waitlan active 0
shot left
waitfile REJOIN
waitopengame
{JOIN}
waitlan occupied 15
shot manual
touch MANUAL
waitlan joined 0
shot lobby_kicked
waitopengame
{JOIN}
waitlan occupied 15
shot back
click 365 237
"""
    else:
        steps += "waitlan paused 0\nshot continued\n"
        if slot == 1:
            steps += "key 41\nwaitlan paused 1\nkey 66\nkey 40\n"
        steps += f"""waitlan active 0
waitlan tick 120
shot sparse
touch SPARSE{slot}
"""
        if slot == 1:
            steps += "waitfile SPARSE3\nwaitfile SPARSE4\nkey 41\nwaitlan paused 1\nopenendprompt\nkey 40\n"
        steps += f"""waitlan active 0
waitlan occupied 13
shot completed
touch COMPLETE{slot}
"""
        if slot == 1:
            steps += """waitfile COMPLETE3
waitfile COMPLETE4
touch REJOIN
waitfile MANUAL
click 365 188
shot lobby_confirm
click 365 357
waitlan occupied 13
shot removed
"""
    steps += "waitlan assigned 15\n"
    if slot == 1:
        steps += "waitlan ready 14\nclick 687 467\n"
    else:
        steps += "click 687 467\n"
    steps += "waitlan tick 120\nshot full\n"
    if slot == 1:
        steps += "key 41\nwaitlan paused 1\nkey 59\nshot kick_confirm\nkey 40\n"
    if slot == 2:
        return steps + "waitlan active 0\nshot kicked\ntouch KICKED\nwaitfile DONE\nquit"
    steps += "waitlan participants 13\nshot after_kick\n"
    if slot == 1:
        steps += "waitfile KICKED\nkey 66\nkey 40\n"
    steps += "waitlan active 0\n"
    if slot == 3:
        # Quit immediately on return, before confirming the restart.
        return steps + "touch MISSING\nquit"
    steps += """waitlan occupied 9
waitlan ready 0
shot manual_ready
"""
    if slot == 1:
        return steps + """waitlan ready 8
click 687 467
waitlan tick 120
waitfile HOSTLOSS
quit"""
    return steps + """click 687 467
waitlan tick 120
shot last
touch HOSTLOSS
waitlan active 0
shot host_gone
touch DONE
quit"""


def check_controls(output):
    checks = [lan_checks(output / f"P{slot}") for slot in range(1, 5)]
    host, p2, _, p4 = checks
    race = {state["race"]["overlay"].split("[")[0].strip() for state in checks}
    assert len(race) == 1 and next(iter(race)).startswith(("PAUSED BY P1", "PAUSED BY P3")), race
    for slot, state in enumerate(checks, 1):
        log = (output / f"P{slot}/process.log").read_text(errors="replace")
        assert log.count("Lockstep chat: player") == 4, log[-2500:]
        assert "PAUSED BY P2" in state["owner"]["overlay"], state["owner"]
        for sender in range(1, 5):
            name = "You" if sender == slot else GROUP_NAMES[sender - 1]
            assert state["messages"]["chat"].count(f"{name}: Hello from P{sender}") == 1, state["messages"]
        assert state["full"]["slot"] == str(slot) and state["full"]["teams"] == "0011", state["full"]
        if slot == 2:
            continue
        sparse = state["sparse"]
        assert sparse["slot"] == str(slot) and sparse["match"] == host["sparse"]["match"] != host["playing"]["match"], sparse
        assert sparse["fire"] == str(16 + slot) and sparse["view"] == str(slot - 1), sparse
        for label in ("sparse", "completed"):
            returned = state[label]
            assert returned["occupied"] == "13" and returned["teams"] == "0-11" and returned["cpus"] == "12", returned
            assert returned["scene"] == host["playing"]["scene"] and returned["names"] == host["playing"]["names"].replace("Test2", ""), returned
        assert state["completed"]["ready_mask"] == "0" and state["completed"]["ready"] == "0", state["completed"]
    assert (output / "P2/process.log").read_text(errors="replace").count("sent restricted guest requests") == 1
    assert p2["restricted"]["overlay"] == p2["race"]["overlay"] and "Resume" not in p2["race"]["overlay"]
    assert "Leave this match?" in p2["guest_leave"]["overlay"]
    assert "You left" in p2["left"]["ending"] and p2["left"]["joined"] == "0", p2["left"]
    assert "removed" in p2["lobby_kicked"]["error"] and p2["back"]["slot"] == "2", p2
    assert "Kick P2" in host["kick_confirm"]["overlay"] and "Test2" in host["kick_confirm"]["overlay"]
    assert "removed" in p2["kicked"]["ending"] and p2["kicked"]["joined"] == "0", p2["kicked"]
    for state in (host, p4):
        assert state["manual_ready"]["ready_mask"] == "0" and state["manual_ready"]["teams"] == "0--1"
        assert "Restart cancelled" in state["manual_ready"]["error"], state["manual_ready"]
    assert p4["last"]["slot"] == "4" and p4["host_gone"]["joined"] == "0" and "host" in p4["host_gone"]["ending"].lower(), p4
    print("Group chat, pause ownership, leave, sparse restart, host End, manual rejoin, lobby and match kicks, incomplete restart and host loss passed")


def group_script(slot, count, controls, online, reporting, force_desync):
    # Only one browser at once. All processes share the discovery port.
    occupied = (1 << count) - 1
    ready = occupied - 1
    guests = range(2, count + 1)
    pick = PICK["code" if online == "code" else "list"] + "\nwait 1300" if online else PICK[None]
    browse = "wait 800" if online == "code" else "waitopengame"
    join = JOIN_CODE if online == "code" else JOIN
    if slot == 1:
        restart = "waitfile RESTARTED\nwait 4500\nshot renewed\ntouch FRESH" if online == "list" else ""
        steps = HOST[:HOST.index("shot hosting")].replace("100 263", "100 83").replace("@pick", pick) + f"""
shot hosting
touch JOIN2
{restart}
waitlan occupied {occupied}
key 41
waitlan picking 1
click 110 49
click 100 263
shot incompatible
click 604 160
click 848 190
click 310 237
click 530 287
click 530 312
waitlan picking 0
touch PLACEMENT
"""
    else:
        steps = f"""wait 5500
waitfile JOIN{slot}
click 480 178
{browse}
shot games
{join}
waitlan occupied {(1 << slot) - 1}
shot joined
touch JOIN{slot + 1}
waitfile PLACEMENT
waitlan picking 0
click {310 + 55 * (slot - 1)} {237 if slot == 2 else 262}
"""
    steps += f"waitlan assigned {occupied}\n"
    if slot > 1:
        steps += "click 687 467\n"
    steps += f"""waitlan ready {ready}
shot roster
touch SEEN{slot}
"""
    if slot == 1:
        steps += "".join(f"waitfile SEEN{guest}\n" for guest in guests) + "click 680 76\n"
    steps += f"""waitlan ready 0
shot changed
touch CHANGED{slot}
"""
    if slot == 1:
        steps += "".join(f"waitfile CHANGED{guest}\n" for guest in guests) + "touch AGAIN\n"
    else:
        steps += "waitfile AGAIN\nclick 687 467\n"
    steps += f"waitlan ready {ready}\n"
    if slot == 1:
        steps += "click 687 467\n"
    # The first load misses P1's deadline. Nobody may simulate or lose their slot.
    steps += f"""waitlan cancelled 1
shot returned
waitlan occupied {occupied}
waitlan assigned {occupied}
shot cancelled
touch CANCEL{slot}
waitfile RETRY
"""
    if slot > 1:
        steps += "click 687 467\n"
    else:
        steps += f"waitlan ready {ready}\nclick 687 467\n"
    steps += f"""
waitlan tick 120
shot playing
touch PLAYING{slot}
"""
    if reporting:
        steps += f"waitlan tick {(force_desync or 120) + 60}\ntouch RECOVERED{slot}\n"
        if slot == 1:
            steps += "waitfile END\nkey 41\nwaitlan paused 1\nopenendprompt\nkey 40\n"
        return steps + f"waitlan active 0\nwaitlan occupied {occupied}\ntouch FINAL{slot}\nwaitfile DONE\nquit"
    if controls:
        controls_steps = controls_script(slot)
        if online == "code":
            controls_steps = controls_steps.replace("waitopengame\n" + JOIN, "click 390 386")
        return steps + controls_steps
    if online == "mixed" and slot != 3:
        # The service disappears mid-match. Leave the host's waiting-screen
        # confirmation open until P3 times out. One Escape must then pause.
        if slot == 1:
            steps += "waitfile OUTAGE\nwaitlan waiting 1\nkey 41\nshot wait_leave\n"
        steps += "waitlan participants 11\nwaitlan tick 160\nshot survived\n"
        if slot == 1:
            steps += "key 41\nwaitlan paused 1\nshot after_timeout\nopenendprompt\nkey 40\n"
        steps += f"waitlan active 0\nwaitlan occupied 11\nshot completed\ntouch COMPLETE{slot}\n"
        if slot == 1:
            steps += "waitfile REJOIN\nclick 365 188\nclick 365 357\nwaitlan occupied 9\n"
        if slot == 2:
            steps += f"waitlan joined 0\nshot lobby_kicked\nwaitopengame\n{JOIN}\nwaitlan occupied 11\nshot back\ntouch MANUAL\n"
    return steps + "waitfile DONE\nquit"


def check_listing(address, code, count=None):
    """Observe the public list on a separate socket, including full and unlisted transitions."""
    host, port = address.split(":")
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
        # A stopped relay may have a full UDP receive queue when it resumes.
        sock.settimeout(0.5)
        lines = []
        for _ in range(20):
            sock.sendto(f"CCO3 list\n{SIM_VERSION}\n0".encode().ljust(1200), (host, int(port)))
            try:
                lines = sock.recv(1201).decode().split("\n")
            except TimeoutError:
                continue
            assert lines[:3] == ["CCO3 games", "0", "0"], lines
            if count is None and len(lines) == 3:
                return
            if count and len(lines) == 10 and lines[3] == code and lines[7:] == [str(int(count == 4)), str(count), "4"]:
                return
            time.sleep(0.25)
        raise AssertionError((lines, code, count))


def check_mixed(launched, returned, original_code):
    routes = {int(p["slot"]): p["route"] for p in launched[1:]}
    assert routes == {2: "direct", 3: "relay", 4: "direct"}, routes
    assert all(p["code"] == original_code for p in returned), returned
    assert len({p["match"] for p in launched}) == 1
    assert all(0 < int(p["max_wire_bytes"]) <= 1200 for p in launched)


def check_relay_loss(output, server, address, code):
    def wait_for(*flags):
        deadline = time.monotonic() + 40
        while not all((output / f"{flag}.flag").exists() for flag in flags):
            assert time.monotonic() < deadline, f"Timed out waiting for {flags} after P3 lost the relay"
            time.sleep(0.1)

    server.send_signal(signal.SIGSTOP)
    (output / "OUTAGE.flag").touch()
    wait_for("COMPLETE1", "COMPLETE2", "COMPLETE4")
    host = lan_checks(output / "P1")
    assert "Keep waiting" in host["wait_leave"]["overlay"], host["wait_leave"]
    assert host["survived"]["overlay"] == "" and host["after_timeout"]["overlay"].startswith("PAUSED BY P1")
    server.send_signal(signal.SIGCONT)
    check_listing(address, code, 3)
    (output / "REJOIN.flag").touch()
    wait_for("MANUAL")
    p2 = lan_checks(output / "P2")
    assert "removed" in p2["lobby_kicked"]["error"] and p2["back"]["slot"] == "2", p2
    for slot in (1, 2, 4):
        survivor = lan_checks(output / f"P{slot}")
        assert survivor["completed"]["code"] == code and survivor["completed"]["occupied"] == "11"
    print("Relay loss, pause after waiting with Leave open, direct survivors, return under one code, lobby kick and manual rejoin passed")


def check_group_stats(output, launched, stats, force_desync):
    slots = set(range(1, len(launched) + 1))
    match = f"{int(launched[0]['match']):016x}"
    sent = {}
    for slot in slots:
        log = (output / f"P{slot}/process.log").read_text(errors="replace")
        assert f"match {match} first update released" in log
        sent[slot] = re.findall(r"0 of (\d+) datagrams were thrown away", log)[-1]
        if force_desync:
            assert log.count("Lockstep resumed:") == 1, log[-2000:]
    lines = stored_lines(output / "stats")
    if not stats:
        assert not lines, lines[:1]
        print("Group reporting disabled, no stats or evidence collected")
        return
    deadline = time.monotonic() + 10
    while True:
        finals = []
        for line in lines:
            if not is_desync(line):
                record = dict(pair.split("=", 1) for pair in line.split("\t")[2:])
                assert record["match"] == match, ("unplayed launch reported", record)
                if record["final"] == "1":
                    finals.append(record)
        if len(finals) >= len(slots) or time.monotonic() >= deadline:
            break
        time.sleep(0.1)
        lines = stored_lines(output / "stats")
    assert len(finals) == len(slots) and {int(r["player"]) for r in finals} == slots, finals
    for record in finals:
        slot = int(record["player"])
        state = launched[slot - 1]
        assert record["ver"] == str(SIM_VERSION) and int(record["updates"]) >= int(state["tick"]), record
        assert int(record["delay_max"]) >= int(record["delay_now"]), record
        assert record["link"] == ("relay" if state["route"] == "relay" else "direct"), record
        assert record["sent"] == sent[slot] and record["lost"] == "0", record
        assert int(record["repairs"]) == int(bool(force_desync)), record
    if force_desync:
        # The evidence sender is paced and runs even after returning to the lobby.
        deadline = time.monotonic() + 60
        while True:
            lines = stored_lines(output / "stats")
            events = list(rebuild_desyncs(lines))
            if events and set(events[0]["players"]) == slots and all(not v["missing"] for v in events[0]["players"].values()):
                break
            assert time.monotonic() < deadline, [(e["match"], sorted(e["players"])) for e in events]
            time.sleep(0.25)
        assert [(e["match"], e["n"]) for e in events] == [(match, 1)]
        for evidence in events[0]["players"].values():
            text = evidence["text"]
            assert "Lockstep resumed:" in text and "Lockstep chat:" not in text, text[-500:]
            assert not any(name in text for name in GROUP_NAMES)
        report = report_desyncs(lines)
        assert all(f"P1 vs P{slot}" in report for slot in slots - {1}), report
        assert report.count("DESYNC by update") == 1 and "random number DIFFERENT" in report.partition("P1 vs P3")[2], report
    print(f"Match {match}, {len(slots)} final records with routes and traffic, evidence checked")


def check_group(exe, output, count=4, chat=False, online=None, stats=None, force_desync=None):
    reporting = bool(stats or force_desync)
    stats_dir = output / "stats" if reporting else None
    controls = chat and count == 4
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as discovery:
        discovery.bind(("127.0.0.1", 0))
        port = str(discovery.getsockname()[1])
    processes = []
    slots = range(1, count + 1)
    names = ",".join(GROUP_NAMES[:count]) + "," * (4 - count)
    teams = "0011"[:count].ljust(4, "-")
    server = proxy = None
    stop = threading.Event()
    drop_once = set()
    race = set()
    reports = set()
    mesh = {}
    try:
        if online or reporting:
            server, address = start_lobby_server(output, stats_dir)
        if online == "relay":
            # Force independent loss of P1's first peer notice and a relay notice.
            drop_once.update((b"CCO3 peer\nhost\n", b"CCO3 relayed\n"))
            proxy, address = start_delay_proxy(address, 0, stop, drop_once, race, reports)
        elif online == "mixed":
            drop_once.add(b"CCO3 pair\n")
            proxy, address = start_delay_proxy(address, 0, stop, drop_once, reports=reports, mesh=mesh)
        elif reporting and not stats and online != "list":
            # Observe requests before parsing so even a rejected packet fails the opt-out test.
            proxy, address = start_delay_proxy(address, 0, stop, reports=reports)
        for slot in slots:
            # Give the host the display while it navigates into the scenario.
            if slot == 2:
                deadline = time.monotonic() + 50
                while not (output / "JOIN2.flag").exists():
                    if time.monotonic() > deadline or processes[0].poll() is not None:
                        raise RuntimeError(f"Host did not open the lobby in {output}")
                    time.sleep(0.05)
                if online:
                    code = lan_checks(output / "P1")["hosting"]["code"]
                    assert len(code) == 6, "Missing CCO3 invitation before mixed routes can be established"
                    if online == "relay":
                        while "expired" not in race:
                            assert time.monotonic() < deadline and "accepted stale" not in race, race
                            time.sleep(0.05)
                    check_listing(address, code, None if online == "code" else 1)
                    if online == "list":
                        # A restarted service has lost the host's secret. Verify
                        # one replacement listing survives multiple refreshes.
                        server.terminate()
                        server.wait(timeout=10)
                        server, address = start_lobby_server(output, stats_dir, bind=address)
                        (output / "RESTARTED.flag").touch()
                        while not (output / "FRESH.flag").exists():
                            if time.monotonic() > deadline or processes[0].poll() is not None:
                                raise RuntimeError("Host stopped after server restart")
                            time.sleep(0.05)
                        new_code = lan_checks(output / "P1")["renewed"]["code"]
                        assert len(new_code) == 6 and new_code != code, "Host kept the lost registration"
                        code = new_code
                        check_listing(address, code, 1)
                    (output / "CODE.flag").write_text(code + "\n")
            run = output / f"P{slot}"
            run.mkdir()
            stage(Path.cwd(), run, group_script(slot, count, controls, online, reporting, force_desync))
            settings = run / "Userdata/Settings.ini"
            settings.write_text(settings.read_text().replace("KeyMap = 17", f"KeyMap = {16 + slot}"))
            env = dict(os.environ, CCCP_UI_SCRIPT=str(run / "steps"), CCCP_NET_NAME=GROUP_NAMES[slot - 1],
                       CCCP_LAN_TEST_PORT=port, CCCP_LOBBY_SERVER=address if server else "-", CCCP_SETTINGSPATH=str(settings),
                       SDL_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT="0xFFFF/0xFFFF")
            env.setdefault("LP_NUM_THREADS", "1")
            if online:
                settings.write_text(settings.read_text().replace("SettingsMan\n", f"SettingsMan\n\tPlayerNetworkName = {GROUP_NAMES[slot - 1]}\n"))
                env["CCCP_NET_FORCE_RELAY"] = "1" if (online == "relay" and slot > 2) or (online == "mixed" and slot == 3) else "0"
            if slot == 1:
                env["CCCP_NET_TEST_START_TIMEOUT_S"] = "4"
            if slot == 2:
                # A loaded guest's deadline expires before P1's while P3/P4 is loading.
                # It must await P1's decision, keeping its link and the same roster.
                env["CCCP_NET_TEST_START_TIMEOUT_S"] = "1"
            if slot == count:
                # Retry after P2's former deadline, but before P1's. P1 must release
                # tick one for the entire group and P2 must still be there.
                env["CCCP_NET_TEST_LOAD_DELAY_S"] = "7,2"
            flags = [] if stats else ["-net-no-stats"]
            if force_desync and slot == 3:
                flags += ["-net-force-desync", str(force_desync)]
            with (run / "process.log").open("w") as log:
                processes.append(subprocess.Popen([exe, *MACOS_ARGS, *flags], cwd=run, env=env, stdout=log, stderr=subprocess.STDOUT))

        def barrier(flag):
            deadline = time.monotonic() + 100
            while not all((output / f"{flag}{slot}.flag").exists() for slot in slots):
                assert not race.intersection({"accepted late reply", "late probe"}), race
                if time.monotonic() >= deadline or any(proc.poll() is not None for proc in processes):
                    raise RuntimeError(f"Game stopped or timed out before {flag} in {output}")
                time.sleep(0.05)
            return [lan_checks(output / f"P{slot}") for slot in slots]

        if online in ("list", "code"):
            barrier("SEEN")
            assert "relayed " not in (output / "lobby_server.log").read_text(), "healthy lobby consumed relay quota"
        group = barrier("CANCEL")
        host = group[0]
        assert group[-1]["games"]["listed"] == ("" if online == "code" else f"{count - 1}/4"), group[-1]["games"]
        if online:
            check_listing(address, code, None if online == "code" else count)
            if count == 4:
                check_full(address, code)
        assert host["incompatible"]["activity"] == host["hosting"]["activity"] == "Base.rte/Skirmish Defense"
        assert "cannot fit" in host["incompatible"]["error"], host["incompatible"]
        for slot, checks in enumerate(group, 1):
            roster = checks["roster"]
            for field in ("occupied", "names", "teams", "cpus", "revision", "ready_mask", "scene", "activity"):
                assert roster[field] == host["roster"][field], (field, checks)
            assert roster["names"] == names and roster["slot"] == str(slot), roster
            assert roster["teams"] == teams and roster["cpus"] == "12" and roster["agreement"] == "", roster
            assert checks["changed"]["ready_mask"] == "0" and checks["changed"]["scene"] != roster["scene"], checks
            cancelled = checks["cancelled"]
            assert cancelled["names"] == roster["names"] and cancelled["cpus"] == roster["cpus"], cancelled
            assert "Timed out" in cancelled["ending"] and cancelled["match"] == host["cancelled"]["match"], cancelled
            assert cancelled["phase"] == "cancelled" and cancelled["ready_mask"] == "0" and cancelled["tick"] == "0", cancelled
            assert cancelled["slot"] == str(slot) and cancelled["teams"] == teams, cancelled
        if online == "relay":
            assert race == {"requested", "released", "retried stale", "expired"}, race
            assert not drop_once, drop_once
            # The frozen roster still needs an acknowledgement when its public
            # listing was already full. P1 must retry with a fresh revision.
            race.add("armed")
        (output / "RETRY.flag").touch()
        launched = [checks["playing"] for checks in barrier("PLAYING")]
        assert len({p["match"] for p in launched}) == 1 and len(launched) == count
        for slot, state in enumerate(launched, 1):
            assert state["match"] not in ("0", host["cancelled"]["match"]) and int(state["tick"]) >= 120, state
            if online != "mixed":
                assert state["route"] == ("relay" if online == "relay" else "direct" if online else "LAN"), state
            assert state["slot"] == str(slot) and state["view"] == str(slot - 1), state
            assert state["names"] == host["roster"]["names"] and state["teams"] == teams and state["cpus"] == "12", state
            assert state["fire"] == str(16 + slot), state
        if online:
            assert not drop_once, drop_once
            if online == "relay":
                assert {"dropped frozen", "retried frozen"}.issubset(race), race
            check_listing(address, code)
            assert all(0 < int(p["max_wire_bytes"]) <= 1200 for p in launched)
            returned = [checks["cancelled"] for checks in group]
            assert all(p["code"] == code for p in returned), returned
            if online == "code":
                assert f"Code: {code}" in returned[0]["hosting_text"], returned[0]
            if online == "mixed":
                check_mixed(launched, returned, code)
                initial = mesh.get(int(host["cancelled"]["match"]), [])
                retry = mesh.get(int(launched[0]["match"]), [])
                assert initial and retry and mesh.get("replayed"), "missing online guest pair introductions"
                assert len(set(retry[0])) == 6 and retry[0][:3] == initial[0][:3], "invalid seat sessions"
                assert not set(initial[0][3:]).intersection(retry[0][3:]), "reused pair ID"
                assert 0 in mesh, "missing pair teardown on cancellation"
                assert not mesh.get("stale"), "traffic from cancelled launch after replayed offer"
                assert "relay refused" in (output / "lobby_server.log").read_text(), "expected shared-IP relay refusal"
                if not controls and not reporting:
                    check_relay_loss(output, server, address, code)
        if reporting:
            barrier("RECOVERED")
            (output / "END.flag").touch()
            barrier("FINAL")
            check_group_stats(output, launched, stats, force_desync)
        if controls:
            (output / "RACE.flag").touch()
            deadline = time.monotonic() + 180
            while not (output / "DONE.flag").exists():
                if time.monotonic() > deadline or any(proc.poll() not in (0, None) for proc in processes):
                    raise RuntimeError(f"Game stopped or timed out exercising match controls in {output}")
                time.sleep(0.1)
            check_controls(output)
        else:
            (output / "DONE.flag").touch()
        for proc in processes:
            assert proc.wait(timeout=20) == 0
        if not stats:
            assert not reports, reports
        routes = {}
        for slot in slots:
            log = (output / f"P{slot}/process.log").read_text(errors="replace")
            played = log.partition("first update released.")[2]
            assert f"Lockstep mesh: {count - 1} confirmed peers." in log, log[-2000:]
            for peer, direct, host_leg, relay in re.findall(r"Mesh inputs to P(\d): direct (\d+), host (\d+), relay (\d+)", played):
                routes.setdefault((slot, int(peer)), tuple(map(int, (direct, host_leg, relay))))
            largest = int(re.findall(r"largest datagram sent (\d+) bytes", played)[0])
            sent = int(re.findall(r"0 of (\d+) datagrams were thrown away", played)[0])
            assert 0 < int(launched[slot - 1]["max_wire_bytes"]) <= largest <= 1200 and sent > 0, log[-2000:]
            assert "DESYNCED" not in log and log.count("Lockstep: DESYNC!") == int(bool(force_desync) and slot in (1, 3)), log[-2000:]
            assert log.count("launch cancelled before the first update") == 1 and log.count("first update released") == ({1: 4, 2: 2, 3: 3, 4: 4}[slot] if controls else 1), log[-2500:]
        assert all(sum(routes.get((a, b), ())) > 0 for a in slots for b in slots if a != b), routes
        if online in (None, "list", "code"):
            assert all(routes[a, b][0] > 0 for a in slots for b in slots if a != b), routes
        if online == "mixed":
            assert routes[2, 4][0] and routes[4, 2][0], routes
            assert {max(range(3), key=routes[3, peer].__getitem__) for peer in (2, 4)} == {1, 2}, routes
        if online:
            server_log = (output / "lobby_server.log").read_text()
            assert server_log.count("new game from") == 1
            if online == "list" and not reporting and not controls:
                # The host quit from the live match. Check release on the
                # same socket even though no links returned to the lobby.
                # The service flushes its event log once a second.
                deadline = time.monotonic() + 3
                while "disbanded game from" not in server_log and time.monotonic() < deadline:
                    time.sleep(0.1)
                    server_log = (output / "lobby_server.log").read_text()
                assert server_log.count("disbanded game from") == 1, server_log
        listing = "private code" if online == "code" else f"{online or 'LAN'} {count - 1}/4 listing"
        print(f"{listing}, {count} slots, two CPUs, rejected switch, readiness reset, load timeout and retry passed")
        print("Match", launched[0]["match"], "updates", [p["tick"] for p in launched])
    finally:
        stop.set()
        if proxy:
            proxy.join()
        for proc in processes + ([server] if server else []):
            if proc.poll() is None:
                proc.kill()
            proc.wait()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--exe", type=Path, default=Path("build/CortexCommand"))
    parser.add_argument("--output", type=Path)
    parser.add_argument("--host-menu", action="store_true", help="test the Multiplayer host shortcut and return to local setup")
    parser.add_argument("--group", nargs="?", const=4, type=int, choices=(3, 4), help="three or four players, load timeout and retry")
    parser.add_argument("--long-agreement", action="store_true", help="pad the agreement text so lobby messages need splitting")
    parser.add_argument("--online", choices=("list", "code", "relay", "mixed"),
                        help="play through a local lobby server: join from its list, by code, or force the relay for all clients or only P3 (mixed)")
    parser.add_argument("--chat", action="store_true", help="verify chat in the lobby and in the running and paused match")
    parser.add_argument("--force-resync", type=int, metavar="UPDATE",
                        help="have the host rebuild both games from its own at this sim update of the first match, as it does when the joiner can't be corrected with less")
    parser.add_argument("--force-desync", type=int, metavar="UPDATE",
                        help="have the joiner throw its game off at this sim update of the first match, for the two to find out and correct; with --fog only its fog")
    parser.add_argument("--fog", action="store_true", help="give both teams Fog of War in every match")
    parser.add_argument("--change-setup", action="store_true", help="have the host go back to the planet from its lobby with the joiner in it, and pick another Duel site")
    parser.add_argument("--disband", choices=tuple(DISBAND), help="have the host go back to the planet from its lobby with the joiner in it, and end the game there")
    parser.add_argument("--server-delay-ms", type=int, default=0, metavar="MS",
                        help="with --online, delay what goes to and comes from the lobby server by this much each way")
    parser.add_argument("--stats", nargs="?", const="local", metavar="ADDRESS",
                        help="have both games report match stats: to a local lobby server whose stored lines are checked, or to ADDRESS, only checking that the matches play")
    args = parser.parse_args()
    if args.group and (args.stats or args.force_desync) and (args.chat or args.stats not in (None, "local")):
        parser.error("group reporting uses the local collector and a single match without --chat")
    if args.online == "mixed" and args.group != 4:
        parser.error("--online mixed needs --group 4")
    if args.server_delay_ms and not args.online:
        parser.error("--server-delay-ms needs --online")
    if args.disband and (args.online or args.change_setup):
        parser.error("--disband is for a LAN game alone")
    with tempfile.TemporaryDirectory() as scratch:
        output = (args.output or Path(scratch)).resolve()
        output.mkdir(parents=True, exist_ok=True)
        if args.host_menu:
            check_host_menu(args.exe.resolve(), output)
        elif args.group:
            check_group(args.exe.resolve(), output, args.group, args.chat, args.online, args.stats, args.force_desync)
            if not args.online:
                test(args.exe.resolve(), output, leave_during_load=True)
        else:
            test(args.exe.resolve(), output, args.long_agreement, args.online, args.force_resync, args.server_delay_ms, args.chat, args.force_desync, args.fog, args.stats, args.change_setup, args.disband)
