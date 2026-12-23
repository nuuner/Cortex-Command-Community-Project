# Windows, Mac and Linux Crossplay Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 64-bit Windows, macOS and Linux players can join the same online match without desyncs.

**Architecture:** Every build uses the PortableMath routines, checked by one hash of their results. CI records determinism traces on Linux and verifies them on Windows. The lobby opens only once those traces match.

**Tech Stack:** C++20, C, MSBuild, Meson, LuaJIT 2.1, Python 3, GitHub Actions.

**Spec:** `docs/superpowers/specs/2026-12-23-windows-crossplay-design.md`

## Global Constraints

- 32-bit Windows stays separate from everyone else.
- The lobby must not open before Duel, Bunker Breach with fog and Wave Defense match in CI.
- No test or script contacts `cccp-mp.fly.dev` or Backblaze. Every game run passes `-net-no-stats`; CI sets `CCCP_LOBBY_SERVER: "-"`.
- Never read `.server_env`. Never use `pkill` or `killall`.
- Run Python through `uv` locally. Headless runs are preferred; never run two game tests at once.
- Work on branch `windows-crossplay`. Commit subjects are one short line. Never force-push.

## Review Focus

- A repair or rebuild sent between Windows and Linux restores the same state (Task 5, two-machine match with a forced desync).
- Stock AI calls `math.tanh` (`HumanBehaviors.lua:1179`, `CrabBehaviors.lua:326`), which PortableMath lacks on every platform (Task 1).
- Lua gives the same math results with its JIT on and off (Task 1).
- An older build joining a new lobby is refused by version, not left to desync (Task 4).
- 32-bit Windows is still refused with the "different system" message (Task 4).

---

### Task 1: The same math functions in the Windows build

**Files:**
- Modify: `Source/System/PortableMath/PortableMath.c`, `RTEA.vcxproj`, `meson.build:243-256`, `Source/Main.cpp:205`
- Create: `Source/System/PortableMathCheck.h`, `Source/System/PortableMathCheck.cpp` (add to `Source/System/meson.build` and `RTEA.vcxproj`)
- Modify: `.github/workflows/windows-lockstep.yml`

**Interfaces:**
- Produces: `bool RTE::PortableMathCheck::Check()`, run by the existing `-check-instant-aim` flag, whose exit code is 0 only if every check passes.

- [ ] **Step 1: Write the check.** Hash the result bits (`StateHasher`) of `sin cos tan asin acos atan atan2 exp log log2 log10 pow sinh cosh tanh` and their float versions over 10,000 fixed inputs, passed through `volatile` so nothing is folded. Build the inputs from integers and include 0, -0, ±1, tiny, large and out-of-range values. Count every NaN as one value, since its bits aren't portable. Do the same through a fresh `luaL_newstate`, once with `jit.on()` and once with `jit.off()`; both Lua hashes must be equal. Compare with `constexpr uint64_t c_ExpectedCpp` and `c_ExpectedLua`, and print the function name and actual hash on a mismatch.
- [ ] **Step 2: Add `sinh`, `cosh`, `tanh`, `sinhf`, `coshf`, `tanhf`** to `PortableMath.c`, built from `SDL_uclibc_exp`, with a series near zero where the subtraction loses digits. Correct the comment that says nothing uses them.
- [ ] **Step 3: Build on the Mac, take the expected hashes from it, and run the check.** Run: `build/CortexCommand -check-instant-aim -ApplePersistenceIgnoreState YES; echo $?`. Expected: `0`.
- [ ] **Step 4: Run the check in Windows CI before changing the Windows build.** Add a step to the `test` job after Mesa is set up, and add `windows-crossplay` to the workflow's branches. Commit and push. Expected: the new step FAILS with differing hashes.
- [ ] **Step 5: Build PortableMath with MSVC.** Compile the 20 `.c` files in `RTEA.vcxproj` for x64 with no precompiled header, no forced include, `/fp:precise`, intrinsics off and whole program optimization off. Use `#pragma function(...)` where MSVC treats a name as intrinsic, `sqrt`/`rint` in place of the `__builtin_` calls, and leave `sincos` out. Where the runtime's header declares a function `dllimport`, also define its `__imp_<name>` pointer, so the import library's version is never pulled in.
  Fallback if the linker still reports duplicates: export the functions as `pm_<name>`, map the names with macros in `StandardIncludes.h`, and map them in LuaJIT's `vm_x64.dasc`, `lj_vmmath.c` and `lj_ircall.h`.
- [ ] **Step 6: Do the same for Meson's MSVC path** by dropping the `gcc` condition and choosing flags by compiler. No CI builds this path, so say so in the commit.
- [ ] **Step 7: Push.** Expected: the check passes on Windows with the Mac's hashes, and the existing Windows lockstep tests still pass.
- [ ] **Step 8: Commit** as `Use PortableMath in Windows builds`.

### Task 2: Compare Linux and Windows in CI

**Files:**
- Modify: `Tools/determinism_test.py`
- Create: `Tools/test_determinism_test.py`, `.github/workflows/crossplay.yml`

**Interfaces:**
- Produces: `determinism_test.py --verify-only`, which needs `--trace-dir` and verifies the traces there without recording. Recording alone is the existing `--runs 0 --trace-dir DIR`.

- [ ] **Step 1: Write the failing unit tests**, with `run_game` patched: `test_verify_only_never_records` (no call gets `-determinism-record`, one gets `-determinism-verify`), `test_verify_only_keeps_recorded_settings` (the recorded `.Settings.ini` is unchanged) and `test_verify_only_fails_without_trace` (a missing or empty trace returns `False`).
- [ ] **Step 2: Run** `uv run Tools/test_determinism_test.py`. Expected: FAIL.
- [ ] **Step 3: Add `--verify-only`.** It uses the recorded settings and input files, so both systems run with the same ones.
- [ ] **Step 4: Run the tests again.** Expected: PASS.
- [ ] **Step 5: Write `crossplay.yml`**, on push to `multiplayer` and `windows-crossplay`:
  - `record` (Ubuntu): build as `meson.yml` does with release settings, make `Userdata/Settings.ini` with a 10-update run, then record under `xvfb-run` with Mesa and upload the trace folder.
  - `build-windows`: call `msbuild.yml` with `upload_artefacts: true`.
  - `verify` (Windows, needs both): set up as `windows-lockstep.yml` does, download the traces, run with `--verify-only`, and upload the traces and logs on failure.
  - `record` first verifies its own trace once (`--runs 1`), so a Linux-only failure isn't blamed on Windows.
  - Scenarios, each with `--random-input 1 2 --updates 3000`: `Duel` on `Ketanot Hills`, `Bunker Breach` on `Zekarra Mining Outpost` with fog, `Wave Defense` on `Ketanot Hills`. Pass fog the way `lockstep_test.py --fog` does.
- [ ] **Step 6: Commit** as `Compare Linux and Windows simulations in CI` and push. Expected: `record` passes. `verify` either passes or names the first differing checkpoint, which Task 3 starts from.

### Task 3: Make the simulations match

**Files:**
- Modify: `Source/Entities/AHuman.cpp:2056`, `Source/Entities/MovableObject.cpp:483,688`, and whatever the check points at.

**Interfaces:**
- Consumes: the `verify` job from Task 2.

- [ ] **Step 1: Fix the item pickup ray.** Draw the reach first and the angle second, each into its own variable. Draw the angle only when `m_pItemInReach` is null, as now.
- [ ] **Step 2: Go through scripts in loading order.** In `Save` and `EnableOrDisableAllScripts`, loop over `m_AllLoadedScripts` and look up `m_EnabledScripts`.
- [ ] **Step 3: Search multi-line calls** in `Source/Entities`, `Source/Activities` and `Source/Managers` for two arguments or operands that both draw random numbers, including through a function they call. Split each one the same way.
- [ ] **Step 4: Push and read the `verify` result.** For each mismatch, use superpowers:systematic-debugging: find the cause from the update and label, fix it in the shared code, and commit it separately. Suspects, in order: evaluation order, `unordered_map` order, `long` (32 bits on Windows), unstable `std::sort` ties, float-to-int conversion out of range.
- [ ] **Step 5: Stop and report to the user** if five fixes in a row leave a scenario failing, or if a fix would change how the game plays.
- [ ] **Step 6: Done when** all six runs pass in `verify` and `windows-lockstep.yml` passes on the same commit.

### Task 4: Open the lobby

**Files:**
- Modify: `Source/System/NetLobby.cpp:2383-2388,2664`, `Source/System/NetLobby.h:27`, `Source/System/SecurityCheck.cpp:2961`
- Modify: `README.md:142`, `.github/multiplayer-alpha.md:5`

**Interfaces:**
- Consumes: a passing `verify` job. Don't start without one.

- [ ] **Step 1: Change the lobby check** so 64-bit Windows, macOS and Linux all write `system\t64-bit`, and 32-bit Windows writes `system\tWindows 32-bit`. Update the "platform mismatch" case to compare those two lines and still expect "different system".
- [ ] **Step 2: Raise `c_SimVersion` to 32** and update the `online admission` expectation.
- [ ] **Step 3: Update the player text.** Remove the Windows-only note from the README. The release page says: "Windows, Linux and macOS players can share a lobby." Leave the alpha number and download links to the release.
- [ ] **Step 4: Run** `-check-instant-aim` and `-check-security` on the Mac build. Expected: exit code 0 from both.
- [ ] **Step 5: Commit** as `Let Windows play with Mac and Linux`, push, and check that all CI jobs pass.

### Task 5: Real match and sign-off

- [ ] **Step 1: Run one local `Tools/duel_lan_test.py --exe build/CortexCommand`.** It takes about 2¼ minutes and fills the screen, so tell the user first.
- [ ] **Step 2: Give the user the Windows build from CI and the matching Mac build** for one tester match: a full Duel, then Wave Defense for at least 15 minutes. In one of them, force a repair by starting the host with the same forced-desync setting `lockstep_test.py --force-desync` uses.
- [ ] **Step 3: Compare both logs** with `Tools/compare_lockstep_logs.py HOST_LOG JOINER_LOG`. Expected: only the forced desync, repaired, and no others.
- [ ] **Step 4: Update `MP_TODO.md`**, then ask the user before merging into `multiplayer` or tagging a release.
