# Player names above controlled actors implementation plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Identify other human players above their current actors in LAN and online games.

**Architecture:** Read the same slot names as chat, filtered through the active participant mask. Draw a centered line inside the shared actor health HUD so visibility, wrapping and other status rows follow existing rules.

**Tech Stack:** C++, Allegro, Meson and Ninja.

**Spec:** [Approved design](../specs/2026-12-14-player-names-design.md)

## Global Constraints

Keep offline play, simulation, network messages and settings unchanged. Use the existing small font with no background.

## Review Focus

- Local and remote players can have identical names. Compare slots.
- Invalid, departed and unnamed players must leave no blank row.
- A switch or AI takeover must clear the old label.
- Hidden enemy health must hide the name too.
- Wrapped actors carrying gold need separate aligned rows.

---

### Task 1: Filter and draw player names

**Files:** Modify `Source/System/NetLockstep.h`, `Source/System/NetLockstep.cpp`, `Source/Entities/Actor.cpp`. Register the self-check in `Source/Main.cpp`.

**Interfaces:** Use `NetLockstep::IsParticipating(int slot)` and `Actor::IsPlayerControlled() const`. Add static `const std::string* NetLockstep::GetRemotePlayerName(int slot)` and `bool NetLockstep::CheckRemotePlayerNames()`.

- [x] Add the check to `-check-instant-aim`. With equal names in slots 0 and 1 and local slot 1, check that only slot 0 returns the name. Check null for slots -1 and 4, missing name, removed participant and offline play. Restore test state.
- [x] Start with a null lookup. Run `ninja -C build CortexCommand && build/CortexCommand -ApplePersistenceIgnoreState YES -check-instant-aim` and expect the remote name check to fail.
- [x] Return a pointer to the stored name only for a participating, nonlocal, named slot. In `Actor::DrawHUD`, inside the existing player-controlled block before gold, center the name at the wrapped health position one row up. Reserve nine pixels only when drawn.
- [x] Repeat the build and self-check. Expect exit 0. Check the HUD with two views, switching control and AI takeover, enemy visibility, and a long name over gold at a wrap seam where available.
- [x] Run `git diff --check` and commit only the plan and the four listed files.
