# Two to four players in multiplayer

Design for the multiplayer branch, 12 December 2026. Development started from Alpha 21 (`6de684ca2`). Alpha 22 (`939056dbe`) was released during implementation. Include its fixes and the subsequent release workflow update (`fa17f36bc`).

## Goal and scope

Friends can start and finish a match with two, three or four people on separate machines. Use the same activity, team and player limits as the base game, including any tighter restrictions already imposed by multiplayer. Keep local play unchanged. Each machine uses its own Player 1 controls and shows its player's view. LAN, listed online games and private codes all use the same rules.

The agreed design uses host-mediated deterministic lockstep. Non-host departures leave the match running while its activity permits. The host manages the session. These rules also apply at two players.

No fifth player, new game mode, new AI commander, mixed local and remote seats, spectators, host migration, mid-match joining or reconnection. Keep the existing platform, simulation build, resolution and mod agreement requirements. Preserve the existing multiplayer feature set, including chat, control selection, local input feedback, desync recovery and rematches.

## Approaches

- **Host-mediated lockstep (chosen).** At four players the host handles three links. Guests send their own inputs to the host, which distributes the common input stream. This builds on the host's existing role in starting and correcting games and gives one place to decide departures. The host needs more upload bandwidth. Inputs between guests travel two links.
- **Full mesh.** Six links at four players could shorten input paths. Every pair would need connectivity and relay fallback, plus a policy for partial partitions.
- **Hybrid.** Direct guest links with host forwarding as a fallback might reduce latency. Switching routes, deduplicating traffic and testing partial failures add complexity for a maximum of four players.

## Lobby and launch

Use the existing scenario team grid and CPU column. Show each occupied slot's number, name, device, team and readiness to everyone. Empty slots are available up to the activity limit. The games list shows occupancy and capacity. A private game keeps its invite code. Show per-player compatibility or waiting reasons, including who is still choosing a team. Keep mistakes recoverable in the lobby.

The host is P1. Assign arrivals the lowest free slot P2 through P4. A lobby departure frees its slot without moving other players. Each person picks their own team. The host controls the activity, map, game settings and CPU placements. Preserve locked teams and CPU exclusions. Serialize every enabled CPU team from the grid and apply them in team order as local play does. The current single CPU team field can lose selections. For a shared team the host controls tech on their team, otherwise the lowest occupied slot on that team controls it. All settings still pass through the host's validation.

### Activity eligibility and player limits

Discover built-in and modded activities through the same menu-visible GameActivity presets and compatible scenes as Scenario Battle. Keep the existing hosting filter for this release. It requires `MaxPlayerSupport >= 2` and `HumansCanSpectate = 0`. The latter currently excludes even activities where spectating is optional. Hosting eligibility does not guarantee that an activity's scripts are deterministic.

Use the loaded preset for capacity, with no activity names in lobby logic. The upper bound is the smaller of the engine's four slots and `MaxPlayerSupport`, which defaults to four. `MinTeamsRequired` counts occupied teams, including CPU teams. Two teams can support four humans. Player defaults such as `TeamOfPlayer1` and `TeamOfPlayer2` do not set a human limit.

Replace the existing `DuelTeamsConflict` name check with a proposed optional activity property, `MaxNetworkPlayersPerTeam`. It defaults to unrestricted team sharing and has no effect on local play. Set it to one in Duel's preset to express the existing multiplayer rule that each human needs a separate team. With two eligible teams this permits two players. A preset with four eligible teams and the same rule could host four. Brain vs Brain allows 1v2 and 2v2 on two teams. Skirmish Defense offers four teams.

Derive the advertised capacity from the largest legal human assignment under these constraints, including active teams and locked CPU placements. Allow changes to optional CPU assignments before starting. Check actual placements separately at start. Share the same rules across host and guest menus, admission, setup validation and launch. Read limits from local presets on each machine. During setup, explain which assignment or limit prevents starting. A game with no legal two-human assignment cannot be hosted.

Do not silently drop players when switching activities. Block selection of an activity that cannot fit the current group, explain why and keep the previous setup.

The host publishes a revisioned roster and setup. A join, departure or change to shared configuration or controls invalidates previous readiness. Readiness itself does not change the revision. Guests acknowledge the exact revision and mark themselves ready. Start is the host's confirmation. Require at least two people, every occupied slot assigned, legal teams and activity settings, compatible content and every guest ready. Empty slots never block start.

Freeze admissions during launch. Agree on a match ID, roster, setup, control schemes and initial simulation state. Require every participant to confirm that setup and finish loading before releasing the first update. Repeat lost handshake messages idempotently. If someone leaves, fails to load or times out before release, cancel the launch for everyone and return the remaining group to the lobby with readiness cleared. Unlist running games.

## Session controls

| Action | Host | Guest |
| --- | --- | --- |
| Pause | Yes | Yes |
| Resume | Always | Only their own pause |
| Restart or end for everyone | Yes | No |
| Leave | Ends the session | Removes that guest |
| Kick a guest | Lobby or match | No |
| Change map or activity | Lobby | No |
| Choose own team | Yes | Yes |

The host orders simultaneous requests. The first accepted pause owns the pause until resumed. Show who paused. A guest leaving while owning the pause triggers the ordinary resume countdown. Keep processing synchronized control updates while gameplay is paused. Keep networking, timeouts and host controls working during pauses. A guest's Leave action is distinct from ending the game. Confirm disruptive host actions and enforce permissions on receipt as well as in the menus. A kick revokes the current connection and any automatic return. The person can manually join an open lobby again. Do not ban by name or IP.

On normal completion or host End, return connected players to the lobby together. Preserve settings, teams and slot identity where valid and ask guests to ready again. A host restart repeats the match automatically with the remaining group only when the setup is still legal and everyone returns and confirms. Otherwise stay in the lobby. A guest who left or was kicked never auto-returns. If the host quits or disappears, tell everyone why and return guests to the games menu.

## Simulation and transport

All machines simulate locally. The host decides which inputs and membership changes belong to each update. This section and the implementation details below are proposed engineering choices.

- Keep four indexed player slots with separate connected and participating state. Never renumber surviving players. Replace the single peer in NetLobby and NetLockstep with independent link state for each guest at the host and one host link at each guest. Scope messages to the lobby or match, sender session and simulation epoch. A reused slot gets a fresh session. Discard stale traffic.
- Each guest submits only its own ordered input, including explicit completion for updates with no input. Bind sender identity to the link. Include device events, menu commands and other simulation actions. The host queues its input the same way. Keep local prediction visual only.
- Forward a complete, immutable set for each update once the host has all required contributions. Commit updates in order and send ready future updates promptly, independently of rendering. At launch and after an epoch reset, explicitly cover the initial delay interval with empty input so the first update can start. A guest applies only complete host-approved updates. Apply membership changes first, then inputs in ascending occupied slot order, preserving each player's event order. Use contiguous sequence numbers, acknowledgements and bounded retransmission per link. Missing fragments never count as empty input. Never skip a slow player's contribution based on a guest's clock.
- Retain bounded datagrams, fragmentation, validation and resource limits. Pace retransmits and correction transfers per link. Keep adaptive delay, measuring both guest-to-host delivery and onward distribution. Use a common host-advertised target based on the slowest required path, with the existing fixed-delay test override. Never reschedule committed input. Attribute waits to the relevant player or link. Route chat through the host with sender slot, name and duplicate suppression.
- Carry all occupied slots through NetLobby launch, ActivityMan, virtual devices, local camera and HUD, control restoration, checkpoints and saves. Audit places that assume P2 is the only guest or that the other player is one minus the local index. Map player IDs to actual screens even with gaps. Iterate occupied slots instead of assuming that a count of three means P1 through P3 are present. Preserve the existing two-process command-line test path.

### Departures

A guest quit, host kick or host-confirmed timeout uses the same synchronized removal. Announce the player and reason. At the first update the host has not committed, exclude the departing slot from the required input set and discard its uncommitted inputs. Deliver the change with that update to every survivor. Already committed updates remain valid and retransmittable. Process simultaneous removals in slot order before checking victory. During a pause, update session ownership immediately and queue the simulation change for the first uncommitted update. Do not wait for an absent player to resume, finish editing or acknowledge a correction.

Release held controls, pending menus and actor ownership. If teammates remain, return the controlled unit to normal unit AI. Leave the brain in the world and available to teammates, clear its departed assignment, and preserve team funds and existing units. Surviving teammates may take control under ordinary rules. Deactivate the player and remove them from human, editing and readiness checks. Audit Activity::DeactivatePlayer, which updates active flags but leaves human flags and actor assignments intact.

When a team's last human leaves, eliminate that human team. Cancel its queued deliveries and remove its remaining actors and brains using the engine’s existing team elimination behavior, as in MetaFight. They cannot keep it in contention or block victory. Leave CPU teams alone. Use the activity's existing victory rules, including during build phases once play can proceed. Continue with a lone host if the activity still has a playable AI opponent or objective. Do not end a match just because fewer than two humans remain. Never change this behavior for local games.

### Desync recovery

Compare each guest's hashes with the host at the same epoch and update. Retain per-slot diagnostics. On disagreement, stop committing new updates and bring everyone to the first uncommitted boundary. Keep links alive. Apply the existing validated correction from the host to mismatching guests, verify everyone and resume together. If a rebuild is needed, rebuild the whole group from one host snapshot and advance the epoch together. Track fragments, acknowledgements and verdicts separately for each guest. Clear obsolete data and preserve valid pending input exactly once.

If a guest drops during recovery, complete recovery for survivors and apply removal at the boundary. If a guest alone cannot recover, remove that guest after the existing recovery attempts. If the host cannot establish a consistent state for the group, stop safely with a reason and return to the lobby. Preserve current validation of incoming corrections.

## Online service and compatibility

NetLobbyServer and the Rust server in Tools/lobby_server must support up to three independent guest sessions under one game code. Reserve capacity atomically while introducing guests, expire failed reservations and let the host make the final admission decision. Keep private games unlisted. A host socket must handle multiple remote addresses and distinguish multiple relays sharing a server address. Use a session identifier and per-link credentials for relay routing. The current relay lookup by sender address alone is insufficient. Support any combination of direct and relayed links. A failed link must not tear down the others. LAN hosting stays independent of the service.

Bump the multiplayer compatibility version and distinguish the new server protocol. Reject mismatched games clearly. Use only the current server protocol (`CCO2`). Alpha 22 already uses simulation version 21, so this build uses 22. Require matching clients and update the service and game together. Update the server, reports and desync evidence handling to accept P1 through P4 with the same match ID. Allow three guests behind the same public IP, identified by separate sessions. For the new protocol, raise the per-game introduction cap per IP from two to three. Test this case through the relay. Keep reporting opt-outs, all other rate limits and data boundaries. Update release and troubleshooting notes. No live deployment is part of design approval.

## Verification and release criteria

Extend Tools/lockstep_test.py and the existing network CI checks to run two, three and four independent processes, compare deterministic traces across every survivor and label logs by slot. Cover the following before release.

1. Complete ordinary two-player Duel, three-player 1v2 and four-player 2v2 Brain vs Brain matches, plus a four-team Skirmish Defense game. Check compatible co-op play against CPU. Verify gamepad and mouse controls, fog, menus, chat, individual views and a rematch.
2. Test a renamed copy of Duel, a mod with a three-player limit, team sharing on a two-team preset and an unrestricted four-player preset. Verify matching list, admission and start limits. Exercise LAN, public listings and private codes against a local test server. Cover competing joins for the last slot, full games, manual rejoining after a kick, slot reuse, setup changes, missing content, a failed launch, mixed relay routes and incompatible versions. Confirm that a game advertising a different build cannot be joined.
3. Exercise pause ownership and host override, guest attempts at restricted actions, restart, kick, quit, timeout and host loss. Drop P2 with P3 and P4 still active. Verify teammate control and brain survival, elimination of the last human on a team, CPU survival, simultaneous departures, no stranded edit or pause state and no stale inputs after removal.
4. Force a single guest and multiple guests out of sync. Test fog correction, full rebuild, loss during recovery and a failed recovery. Confirm equal hashes after recovery and continued progress. Repeat under simulated loss, latency, jitter, low bandwidth and one slow machine. Check that recovery traffic cannot starve keepalives.
5. Compare two-player input delay and stalls against Alpha 21 under identical conditions. Report guest-to-guest latency, per-link waits and aggregate host upload at three and four players. Investigate regressions before release. Check existing determinism, server, malformed-message and local play tests.

## Approved defaults

The optional per-team setting for preserving Duel’s opposing-team rule, shared tech ownership, readiness resets, handling of a smaller activity, removal of an abandoned team's actors and pending deliveries, manual rejoining after a kick and shared-IP support are approved. Supporting previous client versions is out of scope. The user selected the four-player ceiling, host-mediated lockstep, match controls and the rules for continuing after departures.

## Left to the builder

Choose exact packet encodings, link storage and socket layout, pacing and delay tuning, menu placement, test fixtures and implementation order. Reuse existing validation, timers, menu controls and test infrastructure where applicable. Activity-specific compatibility fixes must preserve normal local rules. The project does not guarantee that every third-party script handles player departures.
