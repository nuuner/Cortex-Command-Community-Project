# Multiplayer TODO

## Alpha 24 input delivery

- [x] Keep local input immediately and send it in parallel across one, three or six links.
- [x] Choose between direct UDP, P1 forwarding and service relay per pair. Avoid rapid switching and deduplicate late packets across routes.
- [x] Apply complete inputs in stable slot order. Keep P1 in charge of launch, pause permissions, restart, kicks, departures, recovery and adaptive delay. Agree on a departure tick beyond every survivor's applied history.
- [x] Budget delay for the slowest required path plus jitter. Preserve immediate local aiming, camera and menu feedback where safe.
- [x] Compare delay, stalls, upload and survivor traces against Alpha 23. Exercise mixed routes, mid-fragment route changes and mid-tick departures.
- [ ] Investigate the longer four-player waits under loss. Repeat on separate machines and real networks before drawing conclusions about Internet play.

Rollback remains deferred until snapshots and replay of terrain, physics and Lua state are fast and reliable.

## Linux release measurements

`Tools/multiplayer_matrix.py` ran local processes with simulated one-way latency of 50 ms, up to 10 ms jitter and 3% random loss. Real-time runs used 1,500 updates with input seeds 1 through the player count. Alpha 23 used the saved baseline binary and scripts. Its three-player comparison used a separate matching run because the old matrix had no equivalent case. The tests share a machine and clock. Do not compare timestamps across PCs.

### Duel

Each cell gives average input delay in simulation updates and the percentage of playing time spent waiting. All six matches had 111,163 identical checkpoints between the two players.

| Run | Alpha 23 P1 | Alpha 23 P2 | Alpha 24 P1 | Alpha 24 P2 |
| --- | --- | --- | --- | --- |
| 1 | 8.96 / 0.8% | 8.96 / 0.8% | 5.00 / 0.1% | 5.00 / 0.3% |
| 2 | 9.00 / 0.7% | 9.00 / 0.6% | 5.00 / 0.0% | 5.00 / 0.2% |
| 3 | 8.96 / 0.6% | 8.96 / 0.6% | 5.00 / 0.2% | 5.00 / 0.5% |
| Median | 8.96 / 0.7% | 8.96 / 0.6% | 5.00 / 0.1% | 5.00 / 0.3% |

The delay reduction was about 66 ms at 60 Hz. In the slowest Alpha 24 run P2 waited 59 ms at tick 711 even though P1's input had arrived. P2 held back its next submission and P1 then waited 42 ms at tick 716. No route changes or overlap copies occurred in Duel. A preliminary trial exposed a separate startup issue. Counting loading time in a probe raised the delay to 30. The results above use the corrected build that rejects expired probes and measures the active transport during loading.

### Skirmish Defense

These are single real-time runs per build. Slots are in player order. Stalls count waits longer than one update and include the first loading wait, which the waiting percentages exclude. Delivery ranges cover the means for each guest-to-guest direction. Alpha 23 measured arrival of the complete frame via P1. Alpha 24 measures the individual input.

| Players | Build | Delay | Waiting (%) | Stalls | Guest delivery (ms) | P1 upload (bytes) |
| --- | --- | --- | --- | --- | --- | --- |
| 3 | Alpha 23 | 9.00 | 1.2 / 1.3 / 1.3 | 5 / 6 / 5 | 129.6–135.3 | 1,957,567 |
| 3 | Alpha 24 | 6.44 | 0.9 / 1.0 / 1.0 | 3 / 2 / 5 | 66.0–76.3 | 892,040 |
| 4 | Alpha 23 | 9.84 | 1.2 / 1.2 / 1.2 / 1.2 | 4 / 5 / 5 / 5 | 129.2–131.4 | 3,427,682 |
| 4 | Alpha 24 | 6.80 | 2.0 / 1.8 / 2.4 / 2.0 | 6 / 5 / 5 / 8 | 64.6–69.8 | 1,320,147 |

All players in each run matched through 108,163 checkpoints. Four-player waiting increased despite faster average delivery. P2's inputs for ticks 6 and 1344 reached P3 after 327 and 322 ms. P4's tick 872 took 324 ms to reach P2. These gaps delayed the next submissions and other players waited too.

Alpha 24 upload totals were 2,211,301 bytes for three players and 3,964,067 for four. Totals include UDP payloads submitted for transmission, simulated losses, retries, probes and forwarding. Alpha 23 recorded only P1 upload. Three players had two route changes and 16 overlap copies in 9,213 input datagrams. Four had three changes and 43 copies in 18,183. The overlap was temporary. The largest datagram across these two runs was 197 bytes. The forced route switch during fragmented input reached 1,156 bytes and delivered the input once.
