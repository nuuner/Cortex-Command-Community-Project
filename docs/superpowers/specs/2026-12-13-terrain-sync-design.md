# Multiplayer terrain synchronization

## Intent and scope

The Rhino Cliffs screenshots suggest different terrain while three sessions recorded zero desyncs. The cause remains unconfirmed. Players should start on the same terrain and recover automatically if it diverges later. This covers material, foreground and terrain background pixels, including purely visual differences. Camera, parallax, rendering defects and unrelated Lua drift are outside scope. Keep existing fog checks.

## Approaches

1. Transfer the host's map on mismatch. Convenient, but distributing definitions and scripts introduces content installation and trust issues.
2. Reject every mismatch. Simple, but a generated difference can make compatible maps unplayable.
3. **Hybrid, selected by the user.** Block incompatible definitions, align generated terrain to the host before play and repair subsequent drift. This needs an extra launch check and bounded live work.

The remaining details are proposed engineering choices.

## Lobby and compatibility

Retain existing mod agreement. Bind a selected scene fingerprint to the qualified preset and setup revision. For UserScenes.rte, track the source of the loaded preset, its included definition files and referenced terrain images outside already checked modules. Use the existing mod hashing conventions, stable module-relative paths, normalized text and raw image bytes. Scope to the selected scene's source files, including the whole defining INI if shared. Ignore unrelated files. Bind to loaded content and invalidate on reload or scene change. Avoid doing disk work per frame. Missing, unreadable or unresolved dependencies fail closed with the scene name. Never treat two failures as agreement.

Keep Ready disabled while checking. Clear stale readiness on changes. For example, show “Enodias Rhino Cliffs Bunker differs from the host’s copy. Install the same map version.” Recheck at launch, including direct launches using the actual selected scene. Preserve existing checks on mods, settings, roster and non-terrain state. Bump multiplayer protocol version and reject mixed versions normally. Never install files from a peer.

## Before the first simulation update

Extend NetLockstep::AwaitLaunch and the mesh launch handshake. Keep the existing loaded digest separate from a terrain descriptor containing dimensions, layer presence and full per-layer hashes in fixed order. Only compatible peers with matching existing launch checks and identical layout can take the terrain repair path. A mismatch in objects, RNG or fog still fails launch. A layout mismatch gives a clear error.

Hold the entire roster before play. If pixels differ, exchange 64-pixel tile hashes and send the host's differing tiles to affected guests using the bounded reliable recovery transport. Use a distinct launch phase, independent of tick-zero correction sentinels. Validate epoch, sender, dimensions, tile indices, lengths and decompression bounds before applying pixels in memory. Refresh affected rendering and material-dependent caches, including pathfinding. Avoid running gameplay or consuming simulation randomness. Confirm full layer hashes and the existing state digest on every peer before release. On timeout, departure or failed verification, cancel launch with a visible reason. A matching launch sends no pixels. Repeat for rematches.

## During play

Extend the live hash in both lockstep paths with a deterministic slice of each terrain layer. Use the simulation update modulo 60 and partition each layer's pixels into 60 contiguous ranges, respecting row pitch. Include layer identity and dimensions. No wall clock, full scan every update or reliance on dirty notifications. Every persistent difference reaches a comparison within 60 simulation updates plus network latency. Transient changes between visits can escape detection.

Reuse the existing mismatch barrier and host correction flow. Include background in ForEachTile, digest comparison, tile copying, full rebuild and post-repair verification. Use consistent layer order and handle clipped edge tiles. Refresh caches on material edits. Keep existing retry, rebuild and disconnect rules. No simulation resumes on an unverified correction. Reset history at each new match or recovery epoch.

## Evidence and acceptance

Keep layer hashes and slice index with each pending sample. Include local values, update, phase, scene, peer, repair tile counts and outcome in paired logs. Capture startup mismatches before correcting and preserve evidence through cancellation. Use existing telemetry opt-out, quotas and size limits. Update the comparison tool to identify the differing layer from paired samples. Never upload maps or local paths. Report startup alignment separately from gameplay desyncs in the evidence text.

Test differing and missing selected definitions and assets, unrelated custom scenes, stale ready messages, mixed versions and rematches. Inject one pixel per layer at launch and during play, including partial edge tiles and a change just after its slice. Confirm pre-play equality, bounded detection, successful repair and continued matching with two and four players, including one divergent guest. Exercise failed verification, malformed transfers, packet loss, disconnect, fog, forced rebuild and telemetry comparison. Verify matching peers transfer no tiles. Compare release-build baseline and changed build on the same large scene and seeds, recording startup, median and p95 update costs and bytes. Target under 5% p95 regression during normal play. Tune slice implementation before changing detection latency.

The builder owns helper boundaries, wire encoding, cache implementation and test fixtures within these constraints.
