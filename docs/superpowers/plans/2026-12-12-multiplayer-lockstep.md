# Two to four players in multiplayer — Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Host and complete two-, three- and four-person games through LAN, public online listings or private codes, including continued play after a guest leaves.

**Architecture:** Each machine simulates locally. P1 orders inputs, membership changes and recovery across up to three independent guest links. Build the deterministic core with headless tests first, use it for the menu launch path, then connect it to a versioned introduction and relay service.

**Tech Stack:** C++20, SDL3, UDP, INI activity presets, Lua, Meson, MSBuild, Rust 2021 standard library, Python 3.

**Spec:** [Approved multiplayer design](../specs/2026-12-12-multiplayer-lockstep-design.md), updated after Alpha 22. Read both documents before execution.

## Global Constraints

- Use the `multiplayer` worktree. Keep local play, saved controls and the old two-process command line working. Preserve the two-player experience within the current build, including the approved changes to permissions and departures. No changes to the legacy streaming server.
- One human per machine. Two to four starters. Stable slots P1–P4, P1 hosts. No spectators, extra seats, live joins, reconnection, migration or replacement AI commander.
- Require the same simulation build, resolution and mod agreement. Windows pairs with Windows. Linux and macOS can mix. LAN hosting must work offline.
- Use preset rules for all activities, including mods. Require `MaxPlayerSupport >= 2` and `HumansCanSpectate = 0`. Treat `MaxNetworkPlayersPerTeam` as optional and network-only.
- Maintain bounded parsing and memory, the 1,200-byte datagram ceiling including relay overhead, correction validation, opt-outs and existing quotas except the new three-guest introduction allowance.
- Support only the current multiplayer protocol. Alpha 22 is the latest published release and uses simulation version 21. Use version 22 after task 11a. Test online against loopback only. No live deployment.

## Review Focus

1. A delayed ready message from the previous occupant of P2 cannot ready the new P2 (2).
2. A burst spanning more than one fragment group cannot advance a partially received update (4).
3. P2 leaving the editor while holding input cannot block play or shift P4's view (7).
4. Losing one peer during a rebuild cannot release the others into different epochs (8).
5. Three guests sharing one public IP can use independent relays without cross-delivery or shared teardown (12).

---

## File map and execution conventions

- `Source/Entities/Activity.*` owns the preset field. New `Source/System/NetRules.*` and `NetRoster.*` own eligibility and setup state. `NetLobby.*` coordinates discovery, launch and return.
- New `Source/System/NetLinks.*`, `NetFrames.*` and `NetRecovery.*` own transport, ordering and recovery. `NetLockstep.*` drives them from the simulation. Keep game object operations in `Source/Activities/GameActivity.*`.
- `Source/Menus/` owns player interaction. `Source/Main.cpp` owns test arguments and the existing menu automation interface. `Tools/` owns process tests and reports.
- `Tools/lobby_server/src/` owns the service. `Source/System/NetLobbyServer.*` owns its C++ codec. Tasks 11–12 can run independently after agreeing the wire format. Task 13 joins the service and game work.
- Paths below are repo-relative. A C++ stem ending in `.{h,cpp}` means both files. Register each new pair in `Source/System/meson.build`, `RTEA.vcxproj` and `RTEA.vcxproj.filters` with its task. Include these registrations in that commit.
- Use `RTE` types throughout. Internal slots and teams are 0–3. A `Mask` is a validated low-four-bit `uint8_t`, bit 0 for P1 or team 1. `Tick` is `long long`. Slot arrays always have four entries. Wire identifiers use explicit widths.
- In the worktree root configure a Linux test build with `meson setup build -Db_pch=false` if needed. Define these shell functions for the repeatable checks below. Rebuild before every game check. Use a display for menu tests.

```sh
build_game() { meson compile -C build; }
check_game() { build_game && build/CortexCommand -headless -net-no-stats -check-security && build/CortexCommand -headless -net-no-stats -check-instant-aim; }
check_lockstep() { build_game && python3 Tools/lockstep_test.py --exe build/CortexCommand "$@"; }
check_menu() { build_game && python3 Tools/duel_lan_test.py --exe build/CortexCommand "$@"; }
check_service() { cargo test --locked --manifest-path Tools/lobby_server/Cargo.toml "$@"; }
```

For C++ checks add a named boolean check before lockdown in `Source/System/SecurityCheck.cpp`, include its result in `SecurityCheck::Run()` and use the existing `expect` pattern. Test blocks below give the required assertions inside their named fixtures. Create the fixture with the test. The C++ checks run after data load. The earlier `-check-instant-aim` checks must stay independent of loaded presets. A red build must fail on the named missing interface or behavior. Green means exit zero with the named checks actually executed, including “Security check passed.” for `check_game`. After each task inspect `git diff --check` and commit only its listed files, including its tests.

### Baseline for task 15

- [ ] Before editing code, run `check_game`, `check_service` and `check_lockstep --real-time --latency 50 --jitter 10 --loss 3 --updates 1500` on the approved documentation commit (same game sources as Alpha 21). Preserve the timing output, settings, build options and seeds 1 and 2 outside the checkout. Repeat three times on the same host. Record any pre-existing failures separately.

## Milestone 1 — Prove the simulation using independent processes

### Task 1 — Preset capacity

**Files** Modify `Source/Entities/Activity.{h,cpp}`, `Data/Base.rte/Activities.ini`, `Source/Menus/ScenarioActivityConfigGUI.{h,cpp}`, `Source/System/NetLobby.{h,cpp}`. Create `Source/System/NetRules.{h,cpp}`. Test in `Source/System/SecurityCheck.cpp`.

**Interfaces** `int Activity::GetMaxNetworkPlayersPerTeam() const`. Define `Mask`, `Tick` and `using Teams = std::array<int,4>` in NetRules.h. `int NetRules::Capacity(const GameActivity&)` and `std::string NetRules::Error(const GameActivity&, Mask humans, const Teams&, Mask cpus)` return maximum occupancy and the first validation error (empty on success).

- [ ] Write the failing preset capacity test.

```cpp
// CheckNetworkRules. Load presets, clone Duel under a new name, set a mod's maximum to 3.
expect("renamed", NetRules::Capacity(renamed) == 2);
expect("limits", NetRules::Capacity(mod) == 3 && NetRules::Capacity(skirmish) == 4);
expect("sharing", NetRules::Error(brain, 15, {0,0,1,1}, 0).empty());
expect("locked CPU", !NetRules::Error(wave, 3, {0,1,-1,-1}, 1).empty());
expect("excluded", !NetRules::Capacity(tutorial) && !NetRules::Capacity(aiBattle));
```

- [ ] Run `check_game`. Expect missing capacity rules.
- [ ] Read, clone and save the new property. Zero or omitted means unrestricted. Set one only on the Duel preset. Keep local placement unchanged.
- [ ] Implement Error for counts, enabled teams, human limits, CPU locks and disjoint assignments, minimum occupied teams and sharing. For Capacity enumerate 4 down to 2 humans, enabled team assignments and legal CPU masks, returning zero if none work. No dependence on current optional choices.
- [ ] Replace both menu errors and `DuelTeamsConflict` with these rules. Keep setup parsing structural and validate against the loaded preset before launch. Retain the current two-seat transport until task 9.
- [ ] Repeat `check_game`. Verify all fixtures pass and `rg 'DuelTeamsConflict|Base.rte/Duel' Source/System/NetLobby.* Source/Menus/ScenarioActivityConfigGUI.*` finds no match.
- [ ] Commit as `Derive network capacity and team placement from activity presets`.

### Task 2 — Revisioned roster

**Files** Create `Source/System/NetRoster.{h,cpp}`. Modify and test `Source/System/NetLobby.{h,cpp}` and `Source/System/SecurityCheck.cpp`.

**Interfaces** Consume `Teams`, `Mask`, `NetRules::Error`. Define `NetRoster` in its own header with `Mask occupied`, `Mask ready` and `uint64_t revision`. `NetRoster` exposes `int Join(uint64_t session, int capacity)`, `void Leave(int slot)`, `bool Ready(uint64_t session, uint64_t revision, bool value)`, `int TechOwner(int team) const`, `bool CanStart(const GameActivity&) const`. `NetLobby::Setup` carries occupied mask, Teams, CPU mask and revision.

- [ ] Write the failing revisioned roster test.

```cpp
// CheckRoster. Host and three compatible assigned guests are ready at revision rev.
expect("full", roster.Join(55, 4) == -1);
roster.Leave(1);
expect("reuse", roster.Join(55, 4) == 1 && roster.occupied == 15);
expect("stale", !roster.Ready(oldSession, rev, true) && !roster.Ready(55, rev, true));
expect("reset", !roster.CanStart(brain) && roster.ready == 0);
```

- [ ] Run `check_game`. Expect missing roster.
- [ ] Store session, name, device, scheme, team, compatibility and acknowledged revision per slot. Assign lowest free slot. Deduplicate retries by session. Validate ownership of team and tech requests. P1 wins tech ownership on their team, else lowest teammate.
- [ ] Increment revision and clear guest readiness once per effective membership, setup or control change. Reject an activity swap below occupancy without changing the prior setup. CanStart requires all current guests ready and compatible plus legal assignments.
- [ ] Extend `Setup::ToText`, `FromText` and `Check` with bounded versioned fields. Round-trip sparse slots and multiple CPUs. Use the current setup format in network play. Keep the two-seat adapter until task 9.
- [ ] Repeat `check_game`. Verify a repeated ready message leaves revision unchanged, changing a scheme invalidates readiness, and no empty seat blocks start.
- [ ] Commit as `Track four stable seats and bind readiness to setup revisions`.

### Task 3 — Independent link delivery

**Files** Create `Source/System/NetLinks.{h,cpp}`. Modify `Source/System/NetFragments.h`, `Source/System/Fuzzing.cpp`. Test `Source/System/SecurityCheck.cpp`.

**Interfaces** `NetLinks` owns the UDP socket and per-peer state. `bool Send(int slot, std::string_view payload)`, `void Pump()`, `std::optional<Packet> Take()` with `Packet { int slot; std::string payload; }`. `bool Accept(int slot, std::string_view wire)` runs the same decoder under test after endpoint lookup.

- [ ] Write the failing independent link delivery test.

```cpp
// CheckLinks. Bind two peers, interleave identical sequence numbers across links.
expect("half", links.Accept(1, a0) && !links.Take());
expect("other", links.Accept(2, b) && links.Take()->slot == 2);
expect("complete", links.Accept(1, a1) && links.Take()->payload == original);
expect("old session", !links.Accept(1, stale));
```

- [ ] Run `check_game`. Expect missing link decoder.
- [ ] Use `sendto` and `recvfrom` on the unconnected host socket. Validate endpoint, session, match ID, epoch, direction and channel before dispatch. Keep control, input and recovery sequence spaces independent.
- [ ] Bound each message to 16 pieces and reserve space for all headers before splitting. Maintain a per-link receive window, contiguous acknowledgements and retries for missing sequences. Reassemble independently per sequence so later packets cannot retire gaps. Reject overflow and duplicates, apply backpressure on a full window and service every peer each pump.
- [ ] Feed the new decoder from existing lobby and lockstep replay entry points. Keep the old regression corpus usable.
- [ ] Repeat `check_game`. Verify loss, duplicates, reordered fragments, stale epochs and packets over 1,200 bytes never produce extra deliveries.
- [ ] Commit as `Isolate UDP delivery and fragment state by player session`.

### Task 4 — Host-ordered updates

**Files** Create `Source/System/NetFrames.{h,cpp}`. Test `Source/System/SecurityCheck.cpp`.

**Interfaces** Use task 1 types. `using Lines = std::vector<std::string>` and `Frame { Tick tick; Mask active, removed; std::array<Lines,4> inputs; }`. `NetFrames(Mask active, Tick first)`, `bool Submit(int slot, Tick tick, Lines lines)`, `void Remove(int slot)`, `std::optional<Frame> Commit()`, `Tick Next() const`.

- [ ] Write the failing host-ordered updates test.

```cpp
// CheckFrames. Each burst fits one existing 7,000-byte input message.
NetFrames q(15, 31);
for (int p : {3,0,2}) q.Submit(p,31,burst[p]);
expect("gap", !q.Commit());
expect("empty", q.Submit(1,31,{}));
auto f = q.Commit();
expect("once", f && f->tick == 31 && f->inputs[3] == burst[3] && !q.Commit());
expect("immutable", !q.Submit(1,31,burst[1]));
```

- [ ] Run `check_game`. Expect missing frame queue.
- [ ] Accept a complete contribution per active slot within the existing 120-update window. Reject conflicting repeats. Commit only the next tick. Freeze its mask and inputs. Remove a departing slot starting at Next, discarding its uncommitted input.
- [ ] Encode the host decision and one bounded contribution per occupied slot as separately sequenced records via NetLinks. On reception require matching tick and mask plus every part before delivery. Add a round-trip test with three 7,000-byte contributions and the final record withheld. Use `std::vector<std::string> NetFrames::Encode(const Frame&)` and `std::optional<Frame> NetFrames::Receive(std::string_view record)` for these records.
- [ ] Repeat `check_game`. Verify the partial 21,000-byte aggregate never commits and the complete frame plays exactly once in slot order.
- [ ] Commit as `Commit complete input frames in host order`.

### Task 5 — Four-process lockstep

**Files** Modify `Source/Main.cpp`, `Source/Managers/ActivityMan.cpp`, `Source/System/NetLockstep.{h,cpp}`, `Source/System/InstantInput.cpp`, `Source/System/PendingInput.cpp`. Extend `Tools/lockstep_test.py` and its log diagnostics in `Tools/compare_lockstep_logs.py`.

**Interfaces** `void NetLockstep::StartWhenGameStarts(NetLinks&& links, const NetRoster& roster, int localPlayer, uint64_t matchID)` with a temporary two-seat menu adapter. `void NetLockstep::SetTestRoster(const Teams&, int slot)` consumes zero-based values. Python `--players N --teams 1 2 ...` maps to new test-only `-net-teams` CSV and `-net-slot` with one-based values.

- [ ] Write the failing four-process lockstep test.

```python
# check_traces(traces), after normalizing the existing process-local fields
assert len(traces) == options.players
assert all(t and t == traces[0] for t in traces)
if using_default_seeds: assert options.input_seeds == list(range(1, options.players+1))
```

- [ ] Run `check_lockstep --players 4 --teams 1 2 3 4 --activity GAScripted 'Skirmish Defense' 'Ketanot Hills' --updates 600 --loss 3`. Expect the game cannot form four distinct slots.
- [ ] Extend the runner to launch N unique processes, seeds, logs, settings and traces, preserve existing two-player flags and terminate the entire group on timeout. Default seeds to 1 through N. Keep explicit equal seeds legal. Add `--desync-slots` and the fog-only fault mapping in task 8.
- [ ] Replace the command-line pair handshake with host-confirmed slots, validate all assignments after preset load and initialize every occupied player and virtual device. Wait for all loaded peers. Save and restore every original scheme.
- [ ] Route captured input through NetFrames and NetLinks in `BeginSimUpdate`. Seed the delay gap with empty contributions. Pump during stalls and dispatch ready future frames immediately. Apply only committed records including menu events. Keep pending local feedback separate from simulation. Keep the existing pair correction path active through task 8. For larger headless runs compare hashes per slot and fail explicitly on divergence until task 8 wires group recovery.
- [ ] Repeat `check_lockstep --players 4 --teams 1 2 3 4 --activity GAScripted 'Skirmish Defense' 'Ketanot Hills' --updates 600 --loss 3`. Verify four nonempty equal traces. Repeat `check_lockstep --players 3 --teams 1 2 3 --activity GAScripted 'Skirmish Defense' 'Ketanot Hills' --updates 600` and `check_lockstep --input-burst 300 --updates 600`.
- [ ] Commit as `Run deterministic lockstep across two to four independent processes`.

### Task 6 — Shared input delay

**Files** Modify `Source/System/InputDelayRule.{h,cpp}`, `Source/System/NetLockstep.cpp`, `Tools/lockstep_delay_report.py`. Test `InputDelayRule::Check()` and `Tools/lockstep_test.py`.

**Interfaces** `static double InputDelayRule::PathMS(const std::array<double,4>& rtt, uint8_t active)` estimates the sampling-to-broadcast network budget. The host advertises a delay in updates through task 4's frame stream.

- [ ] Write the failing shared input delay test.

```cpp
// Check path with just P2, then with three guests and an inactive outlier.
std::array<double,4> ping{0,30,80,400};
if (PathMS(ping,3) != 30 || PathMS(ping,7) != 80 || PathMS(ping,15) != 400) return false;
```

- [ ] Run `check_game`. Expect missing PathMS.
- [ ] Budget half the slowest active guest RTT inbound plus half outbound, including the origin receiving its authoritative frame. Feed twice this one-way estimate into the existing RTT-based rule. Preserve its smoothing, 1–30 clamp and fixed override. Fill delay growth with empty records and never rewrite already submitted ticks on shrink.
- [ ] Log per-slot waits, slow-PC versus connection explanations, host bytes sent and per-origin input dispatch times. For local test processes record receive times against the same machine-wide monotonic clock and match by epoch, tick and slot. Report guest-to-guest timing and aggregate host upload.
- [ ] Repeat `check_game`. Verify the rule checks and `check_lockstep --players 3 --teams 1 2 3 --activity GAScripted 'Skirmish Defense' 'Ketanot Hills' --real-time --jitter 10 --spike 400 80 1 --updates 1200` show convergence and equal traces.
- [ ] Commit as `Adapt input delay to the slowest required host path`.

### Task 7 — Synchronized departures

**Files** Modify `Source/System/NetLockstep.cpp`, `Source/Entities/Activity.{h,cpp}`, `Source/Activities/GameActivity.{h,cpp}`, `Source/Managers/FrameMan.cpp`, `Source/Managers/CameraMan.cpp`, `Source/Managers/UInputMan.cpp`. Test `Tools/lockstep_test.py`.

**Interfaces** `void GameActivity::RemoveNetworkPlayers(uint8_t removed)` consumes `Frame::removed` once before input. `void NetLockstep::DropGuest(int slot, std::string_view reason)` calls `NetFrames::Remove`. Add runner option `--drop SLOT UPDATE` (repeatable, one-based).

- [ ] Write the failing synchronized departures test.

```python
# check_drop. P2 holds input in Brain vs Brain editing, P1 shares P2's team.
assert survivors == {1,3,4} and retained_brains[1] == before_brains[1]
assert screen_owner[4] == 4 and not held[2] and not waiting_for_editor[2]
assert traces[1] == traces[3] == traces[4] and last_tick > removal_tick
```

- [ ] Run `check_lockstep --players 4 --teams 1 1 2 2 --activity GAScripted 'Brain vs Brain' 'Fredeleig Bunkers' --drop 2 300 --updates 900`. Expect missing removal and survivor assertions.
- [ ] In the runner use deterministic input and slot-tagged state observations for departure fixtures. Stop the selected process after the requested progress marker. Compare survivors through the final tick, with departed traces checked only over their common prefix.
- [ ] Converge quit, timeout and kick on the host's next uncommitted boundary. Notify survivors with name and reason. Retain committed history. On host loss stop every guest with an explanation.
- [ ] Release input, editors, menus, actor and brain assignments, clear human flags and deactivate departed slots in order. Preserve assigned teams of survivors, AI control, available brains and funds. Audit screen lookup and count-based loops for holes. Keep surviving slots attached to their own virtual devices.
- [ ] After applying the whole batch, cancel deliveries and call `KillAllTeamActors` only for newly abandoned human teams. Retain CPU teams and let the existing activity decide victory. Add fixtures for simultaneous exits, a surviving lone host against CPU and a last-human exit in four-team Skirmish.
- [ ] Repeat `check_lockstep --players 4 --teams 1 1 2 2 --activity GAScripted 'Brain vs Brain' 'Fredeleig Bunkers' --drop 2 300 --updates 900`. Verify survivors progress, team counts and brain ownership agree, and no removal renumbers P4.
- [ ] Commit as `Continue the session after synchronized guest removal`.

### Task 8 — Group recovery

**Files** Create `Source/System/NetRecovery.{h,cpp}`. Modify `Source/System/NetLockstep.{h,cpp}`, `Source/System/NetFrames.{h,cpp}`. Test `Tools/lockstep_test.py`, `Source/System/SecurityCheck.cpp`.

**Interfaces** `void NetRecovery::Begin(Tick boundary, Mask active, Mask divergent)`, `void Verdict(int slot, int epoch, bool matches)`, `void Remove(int slot)`, `bool CanResume() const`. Use `NetFrames::Next()` as the barrier. Bind the recovery object to the current epoch when creating it. Add `--desync-slots` and `--drop-during-rebuild SLOT` to the runner.

- [ ] Write the failing group recovery test.

```cpp
// CheckRecovery. Rebuilding to epoch 2, local verification complete.
recovery.Begin(401,15,12);
recovery.Verdict(1,2,true);
recovery.Remove(2);
recovery.Verdict(3,1,true);
expect("old verdict", !recovery.CanResume());
recovery.Verdict(3,2,true);
expect("survivors", recovery.CanResume());
```

- [ ] Run `check_game` and `check_lockstep --players 4 --teams 1 2 3 4 --activity GAScripted 'Skirmish Defense' 'Ketanot Hills' --force-resync 302 --drop-during-rebuild 3 --updates 900`. Expect no per-slot recovery barrier.
- [ ] Track each active guest's hashes and evidence against the host. Freeze commits at the boundary, drain committed frames and keep every link alive. Apply existing validated corrections to mismatches only. Require all survivors to verify the result.
- [ ] If necessary share one host rebuild across all survivors. Separate blob IDs, progress, pacing and verdicts per link. Advance epoch together, reseed delay gaps, replay only uncommitted surviving inputs once and ignore old epochs. Remove lost guests from the barrier and synchronize their removal on resumption. Drop an isolated unrecoverable guest after existing retry limits. Abort on inconsistent host state.
- [ ] Extend runner comparisons to separate intentional divergence from re-convergence. Require equal nonempty post-repair intervals. Add separate cases for one and two divergent guests, fog-only mismatch, failed correction, failure of host verification and low-bandwidth recovery with ongoing keepalives.
- [ ] Repeat `check_game` and `check_lockstep --players 4 --teams 1 2 3 4 --activity GAScripted 'Skirmish Defense' 'Ketanot Hills' --force-resync 302 --drop-during-rebuild 3 --updates 900`. Verify one surviving epoch with matching hashes. Repeat the four-player command replacing the two fault flags with `--force-desync 301 --desync-slots 2 4 --loss 3`.
- [ ] Commit as `Coordinate repair and rebuild across surviving players`.

## Milestone 2 — Play through the LAN menus

### Task 9 — LAN lobby and launch

**Files** Modify `Source/System/NetLobby.{h,cpp}`, `Source/System/NetLockstep.{h,cpp}`, `Source/Menus/ScenarioActivityConfigGUI.{h,cpp}`, `Source/Menus/ScenarioGUI.cpp`, `Source/Menus/LANGamesGUI.{h,cpp}`, `Data/Base.rte/GUIs/ScenarioGUI.ini`, `Data/Base.rte/GUIs/LANGamesGUI.ini`, `Source/Main.cpp`. Extend `Tools/duel_lan_test.py`.

**Interfaces** `static const NetRoster& NetLobby::GetRoster()`, `static int NetLobby::GetLocalPlayer()`, `static void NetLobby::CancelStart(std::string_view reason)`. Replace pair getters and call task 5's launch API. New menu test `--group` stages four processes using existing `stage` and script commands.

- [ ] Write the failing lan lobby and launch test.

```python
# check_group. Script joins P2–P4, changes the map and retries a failed start.
assert listed == (3,4) and all(peer.roster == host.roster for peer in guests)
assert host.ready_after_change == 0 and not host.can_switch_to_duel
assert all(p.first_tick is None for p in cancelled)
assert len({p.match_id for p in launched}) == 1 and len(launched) == 4
```

- [ ] Run `check_menu --group`. Expect unknown group option or only one guest.
- [ ] Extend `lanstate` observations with slots, teams, revision, readiness, route and launch status. Stage one isolated directory per player. Drive ordinary clicks through the scenario grid with barriers between joins. Capture per-screen screenshots. Use a separate cancellation fixture for a load timeout.
- [ ] Bind lobby requests and compatibility checks to task 2 sessions. Announce occupied/capacity counts. Show names, devices, team selection, compatibility reasons, readiness and free slots. Recompute legal controls on every revision. Preserve setup on invalid switches. Reject incompatible simulation versions clearly.
- [ ] Bump `NetLobby::c_SimVersion` from 20 to 21 initially. Task 11a moves it to 22 after the concurrent Alpha 22 release. Freeze admissions on Start. Repeat prepare, confirm and loaded messages by match and revision, unlist and release tick one only after everyone's initial state matches. Abort all participants to an unready lobby on departure, mismatch or timeout before release.
- [ ] In `NetLobby::LaunchGame` add occupied players and each enabled CPU team in order, hand off the open socket and links without connecting the host to one address, and remove the temporary menu adapter. Exercise mismatched mods, resolution and platform compatibility through existing agreement checks.
- [ ] Repeat `check_menu --group`. Verify all four views and schemes map correctly. Run `check_menu --change-setup` as the two-player regression.
- [ ] Commit as `Launch revisioned LAN lobbies with up to four people`.

### Task 10 — Match permissions and return

**Files** Modify `Source/System/NetLobby.{h,cpp}`, `Source/System/NetLockstep.{h,cpp}`, `Source/Menus/ScenarioActivityConfigGUI.cpp`, `Source/Menus/LANGamesGUI.cpp`, `Source/Managers/MenuMan.cpp`, `Source/Activities/GameActivity.cpp`, `Source/Main.cpp`, `Data/Base.rte/GUIs/ScenarioGUI.ini`. Test `Tools/duel_lan_test.py`, `Source/System/SecurityCheck.cpp`.

**Interfaces** `enum class MatchAction { Pause, Resume, Leave, End, Restart, Kick }`. `bool NetRoster::Allows(int slot, MatchAction action, int pauseOwner, int target) const` in `Source/System/NetRoster.{h,cpp}`. `void NetLobby::Kick(int slot)` and task 7's DropGuest cover each phase.

- [ ] Write the failing match permissions and return test.

```cpp
// CheckPermissions. P3 paused, P2 tries to resume, restart, end and kick.
for (auto action : {MatchAction::Resume,MatchAction::Restart,MatchAction::End,MatchAction::Kick})
    expect("unauthorized", !roster.Allows(1,action,2,3));
expect("owner", roster.Allows(2,MatchAction::Resume,2,-1));
expect("override", roster.Allows(0,MatchAction::Resume,2,-1));
```

- [ ] Run `check_game` and `check_menu --group --chat`. Expect missing action validation or guest can end everyone's game.
- [ ] Apply the same checks to menus and inbound requests. Order requests by committed update and slot. Allow any pause, first owner wins. Show owner and allow host override. Continue control updates and keepalives while paused. Use the existing countdown if the owner leaves.
- [ ] Expose confirmed host End, Restart and targeted Kick, plus distinct Leave. Revoke kicked sessions without banning manual return. Route chat once per sender and sequence, preserving sanitization, names and sound.
- [ ] Preserve valid slots, teams, settings and invite code on normal return. Require fresh readiness. For restart accept automatic confirmations from the remaining legal roster only. Revert to manual ready on missing confirmations. Clear return tokens for departed guests. Update legacy scripts that assumed guests could end the game.
- [ ] Script simultaneous pauses, owner quit, manual return after kick, restart with one missing guest, host loss and a completed rematch. Check permission rejection at two and four players and assert each chat message appears once.
- [ ] Repeat `check_game` and `check_menu --group --chat`. Verify `check_menu --chat` and the group test complete without a stranded pause, stale occupant or unintended restart.
- [ ] Commit as `Enforce host controls and return surviving players to their lobby`.

## Milestone 3 — Online play and release checks

Use one current protocol, `CCO2`, for the client and server. Older clients need to upgrade. Extend the existing bounded text grammar with occupancy and capacity after the old Full field, and session-token lists for host admission updates. Use the server's existing per-side keys. The relay envelope carries a session token and the sender's key to the service, which replaces that key with the recipient's key on forwarding. Include the envelope in the packet budget. Never expose a participant's private key to another player.

### Task 11 — Online admission

**Files** Modify and test `Tools/lobby_server/src/proto.rs`, `Tools/lobby_server/src/state.rs`, `Tools/lobby_server/tests/udp.rs`.

**Interfaces** Keep `State::handle(&mut self, now: Duration, from: SocketAddrV4, datagram: &[u8]) -> Out`. Update `proto::parse(datagram: &[u8]) -> Option<Request>` and `State::session_slot(&self, from: SocketAddrV4, code: &str) -> bool`.

- [ ] Write the failing online admission test.

```rust
// v2_last_seat in state.rs. Drive State::handle using a fake clock and four sockets.
assert_eq!(occupied + pending, 4);
assert_eq!(first_token, retry_token);
assert_eq!(last_reply, format!("CCO2 full\n{code}").into_bytes());
assert!(state.session_slot(late_guest, &code)); // after pending lease expires
```

- [ ] Run `check_service`. Expect missing v2 admission.
- [ ] Parse only the current protocol. Validate counts, fit list pages to response budget, isolate versions and private listings, retain code ownership through unlisting and reuse the configured introduction expiry.
- [ ] Count unique occupied and reserved seats once, including the host. Serialize joins at the server. Host refresh confirms accepted session tokens, releases rejected or departed ones and ignores stale revisions. Expire unconfirmed reservations. Cap new introductions at three guests per game per IP.
- [ ] Add UDP tests for simultaneous last-seat joins, duplicate notices, expiry, private codes, mismatch, capacity shrinking and rejection of obsolete requests.
- [ ] Repeat `check_service`. Verify only one guest wins the last seat and the current protocol enforces quotas and private listings.
- [ ] Commit as `Reserve versioned lobby seats under a shared invite code`.

### Task 11a — Incorporate the Alpha 22 release

**Files** Integrate the incoming changes between `6de684ca2` and `fa17f36bc` into the multiplayer worktree, preserving both branches' work. Resolve the recovery changes in `Source/System/NetLockstep.{h,cpp}`, bump `Source/System/NetLobby.h`, and reconcile `Source/Main.cpp`, `Tools/lockstep_test.py` and `Tools/duel_lan_test.py`. Preserve the incoming actor, diagnostics, documentation and workflow edits.

**Interfaces** Keep Alpha 22's `-net-force-gold-desync` and Python `--force-gold-desync UPDATE` on all paths. Use `--desync-slots` for the targeted guests. Set `NetLobby::c_SimVersion` to 22. No clients from previous builds are supported.

- [ ] Run `git diff --stat 6de684ca2..fa17f36bc`. Confirm Alpha 22 tag `939056dbe` is an ancestor. Work only on the local multiplayer topic branch. Run `git merge --no-ff --no-commit fa17f36bc` with a clean index. Resolve each conflict without discarding local input, diagnostics or recovery work.
- [ ] Write the group regression before adapting the implementation. Require `assert all(post and post == traces[0] for post in traces)` on the post-rebuild segment and verify one common rebuild when guest gold differs.
- [ ] Run `check_lockstep --players 4 --teams 1 2 3 4 --activity GAScripted "Skirmish Defense" "Ketanot Hills" --force-gold-desync 301 --desync-slots 3 --updates 900`. Verify failure on a missing gold hook or missing rebuild.
- [ ] Carry over the deterministic HUD position, readable particle logging and telemetry notes. Apply the gold mismatch check to host-mediated recovery as well as the existing pair test path. Trigger the shared rebuild directly when object correction cannot fix funds. Keep the new activity property and group protocol intact.
- [ ] Repeat the four-player command, `check_lockstep --force-gold-desync 301 --updates 900`, `check_game`, `python3 Tools/test_telemetry_report.py` and `check_menu --chat`. Require matching survivors, a single rebuild on gold divergence and a working HUD probe. Verify `git diff --cached --check` and the merge index, including the Alpha 22 release page and macOS workflow.
- [ ] Commit the local integration as `Integrate Alpha 22 fixes into multiplayer lockstep`. No release, tag, remote push or live deployment.

### Task 12 — Independent online relays

**Files** Modify and test `Tools/lobby_server/src/state.rs`, `Tools/lobby_server/src/proto.rs`, `Tools/lobby_server/tests/udp.rs`.

**Interfaces** `State::forward(&mut self, now: Duration, from: SocketAddrV4, datagram: &[u8], out: &mut Out)` consumes task 11 sessions. Relay payloads use `CCO2 data` followed by newline-delimited token and key then binary payload.

- [ ] Write the failing independent online relays test.

```rust
// v2_shared_router. One host socket and three different ports on one guest IP.
assert_eq!(destinations, vec![p2,p3,p4]);
assert!(wrong_key_out.is_empty() && expired_out.is_empty());
assert_eq!(after_p3_left, vec![p2,p4]);
assert!(wire_sizes.iter().all(|n| *n <= 1200));
```

- [ ] Run `check_service`. Expect host address cannot distinguish simultaneous relays.
- [ ] Key new routes by session token and direction. Validate endpoint and its own key, replace credentials for delivery and enforce existing relay byte and pair budgets. Charge data to relay budgets separately from lobby control requests. Remove the address-only forwarding path.
- [ ] Remove routes and accounting independently on timeout, refusal or teardown. Check direct peers stay connected when a relayed peer disconnects. Exercise both directions through the real loopback UDP binary.
- [ ] Repeat `check_service`. Verify three isolated data streams, rejection of unframed data and unchanged rate-limit tests.
- [ ] Commit as `Route concurrent relays independently for one host socket`.

### Task 13 — Online game integration

**Files** Modify `Source/System/NetLobbyServer.{h,cpp}`, `Source/System/NetLobby.{h,cpp}`, `Source/System/NetLinks.{h,cpp}`, `Source/Menus/LANGamesGUI.cpp`. Test `Source/System/SecurityCheck.cpp`, `Tools/duel_lan_test.py`.

**Interfaces** Extend `NetLobbyServer::ListedGame` and `NetLobby::Game` with `int Occupied, Capacity`. `NetLobbyServer::Reply NetLobbyServer::Parse(std::string_view)` decodes the new protocol. `bool NetLinks::SetRelay(int slot, std::string_view token, std::string_view key)` configures only the selected peer.

- [ ] Write the failing online game integration test.

```python
# check_mixed in the --group fixture, force relay only on P3.
assert routes == {2:"direct",3:"relay",4:"direct"}
assert all(p.code == original_code for p in returned)
assert len({p.match_id for p in launched}) == 1
assert all(p.max_wire_bytes <= 1200 for p in launched)
```

- [ ] Run `check_menu --group --online mixed`. Expect missing mixed routes.
- [ ] Implement task 11 request and reply fields with bounded C++ parsing. Update parser fixtures and verify cross-version rejection. Carry counts, readiness and accepted sessions from the real roster. Keep online service lookup disabled during LAN hosting.
- [ ] Track introductions, direct probes and fallback by session through lobby, play, recovery and return. Wrap and validate relayed fragments per task 12. Give each guest only the host route. Keep the same code across rematches.
- [ ] Extend the local server fixture for `mixed`. Run public, code-only and forced relay cases at four seats. Verify privacy, full listing updates, manual rejoin after kick and unaffected direct links after losing the relay.
- [ ] Repeat `check_menu --group --online mixed`. Verify the mixed test, `check_game`, `check_menu --group --online list`, `check_menu --group --online code` and `check_menu --group --online relay` all pass.
- [ ] Commit as `Connect multiple direct and relayed guests to the same lobby`.

### Task 14 — Per-player reporting

**Files** Modify `Source/System/NetLockstep.cpp`, `Tools/lobby_server/src/proto.rs`, `Tools/lobby_server/src/state.rs`, `Tools/telemetry_report.py`. Test `Tools/test_telemetry_report.py`, `Tools/duel_lan_test.py` and server unit tests.

**Interfaces** Keep `NetLockstep::SendReport(bool isFinal)` and Python `report_desyncs(lines, out_dir)` call shape. Use one match ID, one-based player IDs 1–4 and the existing sequence and evidence indices.

- [ ] Write the failing per-player reporting test.

```python
# Tools/test_telemetry_report.py, after evidence() and pieces()
four = sum((pieces(evidence(p),p) for p in range(1,5)), [])
report = t.report_desyncs(four + four, od)
assert all(f"P1 vs P{p}" in report for p in (2,3,4))
assert "P2 vs P4" in t.report_desyncs(pieces(j,2)+pieces(evidence(4),4), od)
```

- [ ] Run `python3 Tools/test_telemetry_report.py`. Expect pair-only comparison.
- [ ] Accept players 1–4 on v2 stats and evidence only. Keep both game and server opt-outs and bounded records. Correlate reports by match and slot. Record actual route per guest and document how mixed host links are summarized.
- [ ] Compare each player with the host or lowest available slot, mark unavailable evidence and deduplicate by match, event, slot and part. Preserve old reports. Assert all four records in the local server fixture and zero requests when reporting is disabled.
- [ ] Repeat `python3 Tools/test_telemetry_report.py`. Verify four-player reports and legacy fixtures pass. Run `check_service` and `check_menu --group --online mixed --stats --force-desync 300` against the local collector.
- [ ] Commit as `Correlate match reports and recovery evidence for all four seats`.

### Task 15 — Release regression matrix

**Files** Modify `.github/workflows/windows-lockstep.yml`, `.github/multiplayer-alpha.md`, `Tools/lobby_server/README.md`. Create `Tools/multiplayer_matrix.py` and test `Tools/test_multiplayer_matrix.py`.

**Interfaces** `def cases() -> list[list[str]]` in the matrix returns argument lists for `Tools/lockstep_test.py`. `--exe PATH` selects the local binary. `--quick` selects the short CI cases, `--report PATH` saves local timing summaries.

- [ ] Write the failing release regression matrix test.

```python
# test_multiplayer_matrix.py
from multiplayer_matrix import cases
runs = cases()
assert {run[run.index("--players")+1] for run in runs} == {"2","3","4"}
assert all(any(flag in run for run in runs) for flag in
           ("--loss","--force-desync","--host-slow","--bandwidth","--drop"))
```

- [ ] Run `python3 Tools/test_multiplayer_matrix.py`. Expect missing matrix.
- [ ] Keep existing Windows coverage. Add three-player and four-player Skirmish with 3% loss, a P2 dropout and a forced recovery to the quick suite. Run the server suite separately. Preserve log and trace artifacts per slot on failure.
- [ ] Include the delay spike from task 6, 20 ms host slowdown, 250 ms latency with input burst at 300 and rebuild at 302, `--bandwidth 64`, `--delay 5`, fog and CPU co-op using Wave Defense on Ketanot Hills with all humans on team 2 and its preset CPU on team 1 in the full matrix. Run each comparable pair case with the same seeds and settings as the baseline. Fail on missing evidence, divergence after recovery, timeout or excessive datagram size.
- [ ] Document the new limits, menu actions, kicking, activity settings, the need to upgrade clients and the lobby server together, guest logs and service upgrade order. Retain the Alpha 22 history and describe the new changes as unreleased. Distinguish modes exercised from modes merely eligible. Keep the release and deployment steps manual.
- [ ] Repeat `python3 Tools/test_multiplayer_matrix.py`. Verify the matrix assertions pass and complete the acceptance checks below before the commit.
- [ ] Commit as `Exercise and document multiplayer for two to four players` after the following checks pass.

### Task 15 acceptance checks

- [ ] Run `check_game && check_service && python3 Tools/test_telemetry_report.py`. Require zero failures in the current client and server suites.
- [ ] Run `python3 Tools/determinism_test.py --exe build/CortexCommand`. Require matching traces. Launch a local scenario with multiple controllers and verify unchanged placement, including the absence of network-only limits.
- [ ] Run `python3 Tools/multiplayer_matrix.py --exe build/CortexCommand --report /tmp/cccp-multiplayer-timing.json`. Check the 2/3/4 process counts, per-slot waits, end-to-end guest timing and host upload. Compare three repetitions of the baseline pair command with the recorded baseline. Investigate repeatable increases in delay or stalls before release.
- [ ] Replay existing malformed-message fixtures from the root. Require exit status zero and a nonzero replay count per target.

```sh
for path in Tools/fuzz-regressions/*; do
    build/CortexCommand -headless -net-no-stats -activity GAScripted Duel "Ketanot Hills" -fuzz-replay "${path##*/}" "$path" || exit 1
done
```

- [ ] Finish two-player Duel, 1v2 and 2v2 Brain vs Brain, four-team Skirmish Defense and co-op Wave Defense through the menus. Use separate mouse and gamepad clients. Check local views, fog, purchases, chat, input feedback, automatic lobby returns and control restoration. Capture results per platform combination. Record unavailable environments as unverified.
- [ ] Repeat group launch through each local server route from task 13. Check two-process public and code fixtures on the same build and verify mismatched builds cannot join. Verify no real lobby, telemetry or deployment endpoint was contacted.
