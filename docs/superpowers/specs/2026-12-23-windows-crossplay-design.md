# Windows, Mac and Linux crossplay

Approved 2026-12-23.

## Why
Windows players can only play other Windows players online. They should be able to join Mac and Linux players without desyncs.

## Goals
- 64-bit Windows, macOS and Linux builds of the same version produce identical checkpoints from the same input.
- CI catches a change that breaks this.
- The lobby lets these builds play together.

## Not goals
- 32-bit Windows, which stays separate.
- Different screen resolutions (roadmap item 2).
- Checking mods. CI covers stock content only.

## Must not happen
The lobby must not open before the CI check passes on Duel, Bunker Breach with fog and Wave Defense.

## Approaches
1. **Compare traces in CI, fix, then open the lobby (picked).** Finds the first differing checkpoint without a Windows PC.
2. Open the lobby and let testers find desyncs. Quicker to ship, but each desync is much harder to trace.
3. Build Windows with GCC. Avoids some compiler differences, but replaces the Windows build setup.

## Design
1. Linux CI records checkpoint traces from fixed settings and input. Windows CI replays and verifies them with the existing determinism checker.
2. The MSVC build, LuaJIT included, uses PortableMath.
3. Fix the known order dependencies: the two random draws in the item pickup ray (`AHuman.cpp`) and scripts written in `unordered_map` order (`MovableObject.cpp`). Then fix what the check finds.
4. The lobby's "system" line becomes the same for 64-bit Windows, macOS and Linux. Raise `c_SimVersion`.
5. A tester plays one real Windows against Mac match before the release.

## Left to the builder
How MSVC is made to use PortableMath, and how the CI jobs pass traces along.
