# Multiplayer TODO

## Alpha 24 input delivery

- [x] Keep local input immediately and send it in parallel across one, three or six links.
- [x] Choose between direct UDP, P1 forwarding and service relay per pair. Avoid rapid switching and deduplicate late packets across routes.
- [x] Apply complete inputs in stable slot order. Keep P1 in charge of launch, pause permissions, restart, kicks, departures, recovery and adaptive delay. Agree on a departure tick beyond every survivor's applied history.
- [x] Budget delay for the slowest required path plus jitter. Preserve immediate local aiming, camera and menu feedback where safe.
- [x] Compare delay, stalls, upload and survivor traces against Alpha 23. Exercise mixed routes, mid-fragment route changes and mid-tick departures.
- [x] Reproduce and address four-player waits caused by reordered history, adjacent losses and missed probes.
- [ ] Repeat on separate machines and real networks before drawing conclusions about Internet play.

Rollback remains deferred until snapshots and replay of terrain, physics and Lua state are fast and reliable.

## Linux release measurements

`Tools/multiplayer_matrix.py` ran local processes with simulated one-way latency of 50 ms, up to 10 ms jitter and 3% random loss. Real-time runs used 1,500 updates with input seeds 1 through the player count. Alpha 23 used the saved baseline binary and scripts. Its three-player comparison used a separate matching run because the old matrix had no equivalent case. The tests share a machine and clock. Do not compare timestamps across PCs.

### Duel

Each cell gives average input delay in simulation updates and the percentage of playing time spent waiting. All six matches had 111,163 identical checkpoints between the two players.

| Run | Alpha 23 P1 | Alpha 23 P2 | Alpha 24 P1 | Alpha 24 P2 |
| --- | --- | --- | --- | --- |
| 1 | 8.96 / 0.8% | 8.96 / 0.8% | 5.00 / 0.1% | 5.00 / 0.3% |
| 2 | 9.00 / 0.7% | 9.00 / 0.6% | 5.00 / 0.1% | 5.00 / 0.3% |
| 3 | 8.96 / 0.6% | 8.96 / 0.6% | 5.00 / 0.1% | 5.00 / 0.3% |
| Median | 8.96 / 0.7% | 8.96 / 0.6% | 5.00 / 0.1% | 5.00 / 0.3% |

The delay reduction was about 66 ms at 60 Hz. The longest logged Alpha 24 wait after the first update was 45 ms for P2 at tick 7 in run 2. P1 waited 113 ms for the initial input and sent tick 7 about 53 ms after P2 sent its own. No route changes or overlap copies occurred in Duel. A preliminary trial exposed a separate startup issue. Counting loading time in a probe raised the delay to 30. The results above use the corrected build that rejects expired probes and measures the active transport during loading.

### Skirmish Defense

Slots are in player order. Stalls count waits longer than one update and include the first loading wait, which the waiting percentages exclude. Delivery ranges cover the means for each guest-to-guest direction. Alpha 23 measured arrival of the complete frame via P1. Alpha 24 measures the individual input. Each build ran one three-player match and three four-player matches. Run 1 is the matrix case and runs 2 and 3 repeat those settings.

| Players | Build | Delay | Waiting (%) | Stalls | Guest delivery (ms) | P1 upload (bytes) |
| --- | --- | --- | --- | --- | --- | --- |
| 3 | Alpha 23 | 9.00 | 1.2 / 1.3 / 1.3 | 5 / 6 / 5 | 129.6–135.3 | 1,957,567 |
| 3 | Alpha 24 | 5.88 | 1.2 / 1.2 / 1.3 | 5 / 3 / 4 | 65.1–65.5 | 848,881 |
| 4 | Alpha 23 run 1 | 9.84 | 1.2 / 1.2 / 1.2 / 1.2 | 4 / 5 / 5 / 5 | 129.2–131.4 | 3,427,682 |
| 4 | Alpha 23 run 2 | 9.00 | 0.9 / 1.0 / 0.9 / 0.9 | 3 / 4 / 5 / 6 | 132.8–136.8 | 3,413,421 |
| 4 | Alpha 23 run 3 | 9.88 | 1.0 / 1.1 / 1.1 / 1.1 | 3 / 5 / 5 / 4 | 133.2–137.3 | 3,382,173 |
| 4 | Alpha 24 run 1 | 6.36 | 0.2 / 0.4 / 0.3 / 0.2 | 3 / 3 / 3 / 3 | 62.5–66.4 | 1,255,657 |
| 4 | Alpha 24 run 2 | 5.92 | 0.3 / 0.3 / 0.2 / 0.3 | 2 / 2 / 2 / 3 | 62.7–66.4 | 1,259,431 |
| 4 | Alpha 24 run 3 | 6.16 | 0.2 / 0.2 / 0.2 / 0.2 | 2 / 3 / 2 / 2 | 62.6–65.8 | 1,286,181 |

All players in each run matched through 108,163 checkpoints. Four-player median delay fell from 9.84 to 6.16 updates. Median waiting fell from 1.0 / 1.1 / 1.1 / 1.1% to 0.2 / 0.3 / 0.2 / 0.2%.

Three-player waiting changed little. P3 waited 223 ms at tick 663 despite having received both remote inputs. P3 then submitted tick 669 late, leaving P1 waiting 192 ms and P2 waiting 194 ms. The logs do not establish why P3 held tick 663.

A previous Alpha 24 build had worse four-player waiting in three runs, with medians of 2.8 / 2.7 / 2.8 / 2.9%. P4's tick 1004 reached P3 after 944 ms following a switch to forwarding. Tests reproduced three problems. A late packet could lose its only useful history record, adjacent gaps cost separate round trips, and lost probes could trigger a switch while inputs kept arriving. The measured build accepts missing records from validated history, retries up to three consecutive outstanding records in one datagram and uses unambiguous delivery acknowledgements to distinguish missed probes from a failed path. The longest delivery across its three four-player runs was 146 ms.

Alpha 24 uploaded 2,146,417 bytes with three players and 3,889,210 / 3,916,718 / 3,913,072 bytes with four. Totals include UDP payloads submitted for transmission, simulated losses, retries, probes and forwarding. Alpha 23 recorded only P1 upload. The three-player match had no route changes or overlap copies in 9,040 input datagrams. The four-player matches had no route changes or overlap copies across 54,225 input datagrams. The largest datagram across these four group matches was 205 bytes. The forced route switch during fragmented input reached 1,156 bytes and delivered the input once.
