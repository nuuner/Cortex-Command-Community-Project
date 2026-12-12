# Multiplayer TODO

## Reduce input delay for two to four players

**Proposal for after Alpha 23.** Keep deterministic lockstep and host control. Send each player's input directly to every other player when possible.

Alpha 23 sends guest input to P1 and waits for P1 to send the complete update back, even for two players. Earlier Duels only needed one-way delivery. With 50 ms one-way latency, up to 10 ms jitter and 3% loss, the two-player delay rose from 5 updates in Alpha 21 to 9.0–9.4 in Alpha 23 (about 67–73 ms extra at 60 Hz).

- [ ] Start with two players. Keep local input immediately and exchange inputs in parallel. Extend to a full mesh with three links for three players and six for four.
- [ ] Choose a reliable route per pair using measured delivery times. Try direct UDP, host forwarding or server relay. Avoid rapid switching and deduplicate late packets across routes.
- [ ] Apply a tick only when all required inputs are complete, in stable slot order. Keep P1 in charge of launch, pause, restart, kicks, departures, recovery and the shared adaptive delay. Agree on a departure tick that no survivor has already simulated differently.
- [ ] Budget delay for the slowest required delivery plus jitter. Keep local aiming, camera and menu feedback immediate where safe. Defer rollback until snapshots and replay of terrain, physics and Lua state are fast and reliable.
- [ ] Compare against Alpha 23 with `Tools/multiplayer_matrix.py`. Check input delay, stalls, upload and matching traces under loss, mixed routes, route changes and mid-tick departures. Aim for one-way delay on direct Duels without increasing stalls.
