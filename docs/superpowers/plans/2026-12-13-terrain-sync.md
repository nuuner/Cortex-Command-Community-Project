# Multiplayer Terrain Synchronization Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Reject incompatible scenes and align compatible terrain before play and after drift.

**Architecture:** Keep source agreement, generated pixels and simulation state independently comparable. Share one layer walker and validated tile codec between launch and recovery. Adapt the launch barrier to both existing transports.

**Tech Stack:** C++, Allegro BITMAP, Meson, MSBuild, Python lockstep harness.

**Spec:** [Approved design](../specs/2026-12-13-terrain-sync-design.md)

## Global Constraints

- Use multiplayer version 24 for this coordinated change. Do not release intermediate commits.
- Preserve fog, roster, settings, mod and simulation checks. Never install peer content.
- Compare material, foreground and terrain background in this order. Use 64-pixel tiles and 60 simulation updates per sweep. Target under 5% p95 regression.
- Run locally, sequentially, with telemetry disabled and no live lobby. Follow workspace CLAUDE.md. Use the multiplayer worktree root. Paths beginning with System/ below are relative to Source/.
- Use Bash and define shell variables once. Each red run must fail on the named assertion or missing new interface. Green requires exit zero and all listed assertions. Each commit stages only the task files via explicit paths.

```sh
unit='meson compile -C build && build/CortexCommand -headless -check-instant-aim -ApplePersistenceIgnoreState YES'
pair='python3 Tools/lockstep_test.py --exe build/CortexCommand --updates 360'
mesh="$pair --players 4 --activity GAScripted 'Skirmish Defense' 'Ketanot Hills'"
```

## Review Focus

- A slow fingerprint for the previous scene cannot enable Ready.
- Two missing files cannot compare equal.
- Padded bitmap rows and partial corner tiles cannot corrupt adjacent pixels.
- A late launch reply from a previous round cannot release a rematch.
- A connected guest with matching terrain must wait while another repairs without receiving pixels.

---

### Task 1 — Selected scene agreement

**Files:** System/{Reader,DataModule,NetLobby}.{h,cpp}, System/NetLockstep.cpp. Extend NetLobby::CheckModFilesAgreement.

**Interfaces:** Use PresetMan::GetEntityDataLocation and actual Reader include resolution. Produce `NetLobby::SceneAgreement(const Scene& scene) -> std::optional<uint64_t>` for loaded scenes, empty on failure. Keep pending status separate in lobby state.

- [x] Add temporary fixture tests for two revisions of the same selected scene, an included INI, external terrain PNG, unrelated scene and text normalization. Exercise Ready and restart using the existing setup checks.

```cpp
// CheckModFilesAgreement fixture outcomes
expect("scope", original == unrelatedEdit && original == crlf);
expect("dependencies", original != editedIni && original != editedImage && original != editedInclude);
expect("missing", !missingA && !missingB && !ready);
expect("stale revision", !readyAfterOldResult && !readyAfterReload);
expect("protocol", !acceptsVersion23);
```

- [x] Run `eval "$unit"` and confirm red.
- [x] Record loaded source identities and include edges during parsing. Resolve inherited terrain files and placed terrain dependencies outside checked modules. Hash the whole defining INI and its dependencies using existing mod rules, sorted module-relative names and full 64-bit digest. Cache by loaded generation and qualified scene. Invalidate on reload and reject unresolved files.
- [x] Set c_SimVersion to 24. Bind scene agreement to setup revision in NetLobby, invalidate stale readiness and surface the named map error from the spec. Wait for background hashing without blocking lobby pumping. Recheck actual scene at launch, including direct play. Keep existing mod checks.
- [x] Run `eval "$unit"` and confirm green.
- [x] Commit as `Check selected user scene dependencies before Ready`.

### Task 2 — Layer comparison and correction

**Files:** Create System/TerrainSync.{h,cpp}. Register in System/meson.build, RTEA.vcxproj and RTEA.vcxproj.filters. Modify Source/Main.cpp, System/NetLockstep.cpp, System/RebuildPacket.{h,cpp} where needed and Source/Entities/Scene.cpp for cache invalidation.

**Interfaces:** In RTE::TerrainSync define Layers = std::array<BITMAP*,3>, Descriptor with per-layer presence, width, height and uint64_t hash. Expose `Descriptor Measure(Layers, int slice = -1)`, `std::vector<uint64_t> Tiles(Layers)`, `std::string Encode(Layers, std::span<const uint32_t> indices)`, `bool Apply(Layers, std::string_view bytes)`, `bool Check()`. Use -1 for full scans.

- [x] Wire Check into -check-instant-aim. Build synthetic 65×67 byte layers with padded rows. Loop each layer, corner mutation and all 60 slices.

```cpp
assert(changedSlices == 1 && visitedPixels == 65 * 67);
assert(changedTiles == 1 && cornerIndex == 3);
assert(Apply(copy, packet) && Measure(copy) == Measure(source) && paddingUnchanged);
assert(!Apply(copy, invalid) && Measure(copy) == before);
```

- [x] Run `eval "$unit"` and confirm red.
- [x] Implement logical ranges [N*s/60,N*(s+1)/60) with 64-bit arithmetic, row pointers and StateHasher. Require matching layout before transfer. Validate complete sorted unique tile IDs, clipped lengths, bounded expansion and exact consumption before mutation. Test truncated, duplicate, extra, oversized and out-of-range packets.
- [x] Reuse layer traversal in ForEachTile and both correction paths, preserving fog order. Include all three layers in full verification and rebuild round trips. Explicitly mark renderer layers updated and refresh material-dependent pathfinding on every participant at the same frozen boundary without advancing RNG. Verify legacy pair corrections against full terrain too.
- [x] Run `eval "$unit"` then `$pair --force-resync 120 --fog`. Require equal full descriptors after reload and matching remaining input traces.
- [x] Commit as `Share terrain comparison and verified three-layer repairs`.

### Task 3 — Launch barrier

**Files:** System/{NetMatch,NetLockstep,NetRecovery}.{h,cpp}, System/TerrainSync.{h,cpp}, Tools/lockstep_test.py.

**Interfaces:** Consume Tasks 1–2. Add `bool NetLockstep::AlignLaunchTerrain()` and `bool NetMatch::LaunchAgreementComplete() const`, `void NetMatch::ConfirmTerrain()`. Add harness --terrain-case with PHASE:LAYER:SLOT, phases launch/live, layers material/foreground/background, one-based slot.

- [x] Inject a single pixel before launch measurement. Extend the harness to parse per-slot launch results, assert full hashes and gate first dispatch. Add in-process phase tests for stale session/epoch, wrong sender, failed final verification, departure, cancelled launch, timeout, lost acknowledgment, layout and non-terrain mismatch.

```python
assert all(p.verified_before_input for p in peers)
assert len({p.terrain for p in peers}) == 1
assert [p.tiles_received for p in guests] == [0, 1, 0]  # P3 changed
```

- [x] Run `eval "$mesh --terrain-case launch:background:3 --loss 3"` to confirm red.
- [x] Keep Loaded agreement separate. Require all loaded and mesh confirmation before alignment, then gate release on all current participants verifying. Route dedicated launch messages through NetRecovery while pumping NetMatch and lobby heartbeats. For MeetAtStart, exchange version, scene, settings and state digests and run alignment via existing reliable pair blobs before ping/start. Ignore premature input as a release signal.
- [x] Use a distinct launch message kind bound to match and epoch. Exchange descriptors, request tile hashes only on differences and send bounded differing tiles only to affected guests. Verify every full descriptor and state again. Retransmit idempotently and reject invalid phase transitions. Abort visibly on incompatibility, timeout, departure or verification failure. Clear pending state on rematch.
- [x] Run `eval "$unit"`, then for each layer in `material foreground background` run `$pair --terrain-case launch:$layer:2` and `eval "$mesh --terrain-case launch:$layer:3 --loss 3"`. Also run `$pair --players 2` with zero tile payload. Require the phase tests and harness assertions to pass.
- [x] Commit as `Align compatible terrain before releasing either launch path`.

### Task 4 — Detect persistent drift

**Files:** System/NetLockstep.{h,cpp}, Tools/lockstep_test.py.

**Interfaces:** Add `TerrainSync::Descriptor Terrain` and `int TerrainSlice` to StateHashParts. Use Task 2 Measure and Task 3 harness.

- [x] Wire live terrain faults into the harness recovery predicate, divergent slot selection, trace comparison window and --fail-correction eligibility. Keep launch cases outside gameplay recovery accounting. Inject immediately after the selected pixel's slice at update 120 in a quiet area. Check the first differing sample separately from network arrival and correction time.

```python
assert 0 < first_bad_sample - injected_at <= 60
assert first_bad_sample == 180 if background_only else repaired
assert repaired and verified and matched_through_end
```

- [x] Run `meson compile -C build && $pair --terrain-case live:background:2` and confirm missed detection.
- [x] Add a distinct terrain slice parameter to GetStateHash so launch and full verification never accidentally use the fog slice interval. For both live callers mix Measure(layers, update % 60) into state and retain that descriptor until comparison. Keep full scans off ordinary ticks. Clear pending samples on recovery and rematch. Use existing recovery escalation.
- [x] Rebuild with `meson compile -C build`. For each layer run `$pair --terrain-case live:$layer:2` and `eval "$mesh --terrain-case live:$layer:3 --fog --loss 3"`. Require bounded detection, equality through update 360 and unchanged fog checks. Repeat one mesh fault with --fail-correction for rebuild fallback.
- [x] Commit as `Detect terrain drift within sixty simulation updates`.

### Task 5 — Evidence and performance acceptance

**Files:** System/NetLockstep.cpp, Tools/{compare_lockstep_logs,telemetry_report,test_telemetry_report,lockstep_test}.py, create Tools/terrain_benchmark.py.

**Interfaces:** Extend DescribeStateHashParts and existing comparison output. Benchmark CLI takes --exe and --baseline paths, runs sequential local trials and exits nonzero on regression.

- [x] Add paired fixtures for each layer, missing guest pieces, cancelled startup, opt-out, legacy logs and unchanged layers. Add benchmark threshold tests.

```python
assert "terrain background" in verdict and "slice 0" in verdict
assert "launch" in cancelled and "Userdata/" not in cancelled
assert not opted_out_uploads and legacy == previous_verdict
assert passes(100, 104.9) and not passes(100, 105)
```

- [x] Run `python3 Tools/test_telemetry_report.py` and confirm red.
- [x] Capture pre-repair local descriptors, phase, scene, peer, tick, slice, counts and outcome, including launch cancellation. Separate startup alignment from gameplay counts. Reuse capped evidence capture and existing opt-out. Compare only corresponding samples and mark incomplete evidence. Exclude file paths and pixels.
- [x] Instrument test-only per-update work time excluding waits, startup time and transferred bytes in both release builds identically. Compare commit 3a0208f15 with final code on Bunker Breach, Zekarra Mining Outpost with fog, seeds 3 and 4, 3000 updates. Use three sequential matched trials per build and report median and p95 from pooled samples. Use the same runtime assets and build flags.
- [x] Run `python3 Tools/test_telemetry_report.py` and `python3 Tools/terrain_benchmark.py --exe build/CortexCommand --baseline "$BASELINE_EXE"` with BASELINE_EXE pointing to the instrumented baseline. Require passing fixtures, zero normal tile payload, p95 ratio below 1.05 and no desyncs. Record numbers and build IDs. Tune hashing if needed without widening the sweep.
- [x] Commit as `Explain terrain differences in reports and measure normal play cost`.

## Validation record

All tests ran locally on macOS with release builds. The multiplayer version changed from 23 to 24. Both peers need the new build. No live uploads or deployments were performed.

| Check | Result |
| --- | --- |
| Scene agreement | Derived scene, external dependencies, missing sources, file replacement, line endings and stale readiness covered in the headless checks |
| Terrain | Partial 64-pixel tiles, padding, malformed packets, each layer, full rebuild and a damaged door across two teams covered |
| Launch | Eight runs passed, including a clean two-player mesh with no pixel transfers and a four-player mesh with 3% loss where only P3 received a tile |
| Live | Seven fault runs passed. Mutation after update 120 first differed at 180. Fallback rebuild and ordinary repair both continued in sync |
| Evidence | Paired reports isolated a background difference at update 180. Four-player logs distinguished matching guests from the repaired guest. Cancellation coverage used fixtures |
| Performance | The original byte loop increased p95 by 15.25%. After tuning, commit a617a6672 measured 2.105 ms against 2.102 ms, with 17,994 samples per build. Startup medians were 3.207 s and 2.703 s respectively |

Run the matching build comparison using the instructions in Tools/terrain_benchmark.py. Work timings exclude network waits. Startup includes loading and the first update.

### Engineering choices

- Use release-active checks. Ordinary assertions can disappear under optimization.
- Collect inherited dependencies during CopyOf resolution. This adds load work. An external preview referenced by the definition can also affect agreement.
- Batch tile transfers under the existing transport size limit. Large repairs may take multiple round trips.
- Reuse the NetRecovery interface and keep StateHashParts private. The comparison tool consumes the logs.
- Use four parallel hash accumulators for complete 32-byte stripes and hash the remaining bytes separately. Tests cover ordering, padded rows and short tails.

### Final integration checks at 36e2eb050

The final review led to three changes. The loader tracks the numbered bitmap frames and fallback extensions that the engine resolves. Reselecting a scene rechecks missing and restored assets. Direct peers acknowledge consecutive samples and retry gaps. A test dropping packets at updates 180–182 in both directions previously detected drift at 240. It now identifies sample 180 and matches 11,576 checkpoints after repair.

The final four-player launch test changed P3's foreground and simulated 3% loss. All four verified terrain before input and matched 25,969 checkpoints. The release checks for scene selection, image resolution, inherited dependencies, opt-out, malformed tiles and telemetry passed. Referenced presets use weak links to avoid ownership cycles. An edited scene may require a reload.

| Final benchmark | Baseline 3a0208f15 | Candidate 36e2eb050 |
| --- | ---: | ---: |
| Samples | 17,994 | 17,994 |
| Median work (ms) | 1.506645 | 1.530460 |
| p95 work (ms) | 2.100100 | 2.144922 |
| Median startup (ms) | 2705.3 | 3183.4 |
| Total UDP payload (bytes) | 2,485,181 | 2,574,330 |

The p95 increase was 2.13%. Neither build transferred tiles or desynced on the unchanged map.

### Remaining limitations

The broader headless `-check-security` suite failed on both builds with eight network link failures covering acknowledgements, redundancy, replays and final comparison. Both also intermittently failed the leading terminal tick check. Only the candidate retry reported four group launch “all origins” failures. The loopback check gives sockets eight pump rounds. The cause remains open despite the successful four-player match. The existing duplicate -lz linker warning remains. No release, live upload, Windows build or reproduction with the original Rhino Cliffs files was attempted.
