# Lobby server

A small UDP server for Cortex Command's online multiplayer. It keeps the list of public games and
looks up games by invite code. It introduces up to three guests to one host for direct UDP
connections and relays individual links when punch-through fails. It uses RustCrypto's `hmac` and `sha2` crates for source identifiers.

## Multiplayer compatibility

This build requires simulation version 31 and **CCO3** for listed and code-only games.
Alpha 32 clients use simulation version 30. The service keeps listings and invite codes separate by version. LAN games check the same version locally and work offline.

A host advertises occupied slots and a capacity of two to four, set by the activity. Code-only games
stay off the public list. An introduction reserves a slot until the host accepts or releases it, or it
expires. Guests behind one public IP have separate sessions. A host can mix direct and relayed guests.
The relay checks the sending side's key and forwards with the receiving side's key. Closing one link
leaves the others intact. This routing check does not encrypt traffic.

P1 authorizes up to three additional guest pairs for a frozen match. These pairs do not consume
player seats. Players exchange inputs directly where possible. A guest pair can also use P1
forwarding or request a relay. Host links take priority under the four-relayed-pairs-per-IP
limit. Refusing a standby relay leaves existing seats and working paths in place.

Each pair belongs to its launch and two admitted sessions. Offers expire after 30 seconds if
unused. Cancellation, removal, return to the lobby and disbanding revoke the affected pairs.
A rematch uses fresh pair IDs.

The host waits for a revisioned acknowledgement before accepting a new guest's hello. A delayed notice
can name an offer that expired during a capacity change. The service replies with `expired` for the
specific token and revision. P1 can then release that pending seat and refresh the listing.
During a match `unhost` keeps the code and routes for a rematch. On a host exit `disband` releases
all sessions from the original host socket and removes the listing in one operation.

### Manual release order

1. Build the client and service from the same revision. From the repository root, run the checks below.
   Start with the game's settings file present. For menu tests use a display. Each online fixture starts
   its own loopback server and disables match reporting.
2. The simulation version bump alone requires no CCO3 service restart. If a separate server change
   is needed, let existing games finish first. Restarting loses registrations, codes and relays.
3. Verify listings, invite codes and a relayed match with matching test clients before publishing the
   game. Keep the previous client release available until verification succeeds.
4. Only after verification, manually push a `multiplayer-alpha-*` tag to publish the matching clients. Ask all players
   to upgrade and hosts to recreate their lobbies. CI tests alone do not release or deploy anything.

```sh
cargo test --locked --manifest-path Tools/lobby_server/Cargo.toml
python3 Tools/test_telemetry_report.py
python3 Tools/test_multiplayer_matrix.py
python3 Tools/test_atom_travel.py --exe build/CortexCommand
python3 Tools/multiplayer_matrix.py --exe build/CortexCommand --report /tmp/cccp-multiplayer-timing.json
python3 Tools/duel_lan_test.py --exe build/CortexCommand --chat
python3 Tools/duel_lan_test.py --exe build/CortexCommand --group --chat
for route in list code relay mixed; do
    python3 Tools/duel_lan_test.py --exe build/CortexCommand --group --online "$route" || exit 1
done
```

The matrix's `--quick` subset covers group loss, departure, forced correction and a route change
during fragmented input. The full run repeats the two-player timing comparison three times. Use
`--trace-dir PATH` to keep each case's inputs, logs and traces. Compare only real-time runs for
gameplay latency. Dispatch and receipt clocks are comparable only on the same machine.

The JSON includes delay in updates, stalls, waits and input delivery by direction in milliseconds,
maximum datagram sizes, primary path changes and input datagrams per path. Active paths count
peers that used each path during the run, including retries. Overlap copies count simultaneous
duplicates. Upload counts UDP payload offered per sender and in total, including simulated losses,
retries, forwarding and envelopes. A killed process leaves a partial sample, marked
`upload_complete: false`. Expected aborts report traffic separately from match timings.
The menu tests exercise the local service independently of the timing matrix.

## Run locally

    cargo run --release -- --bind 127.0.0.1:27650

Without `--bind` it uses `LOBBY_BIND`, then `0.0.0.0:27650`. IPv4 only.

## Run on any Linux machine

Build with `cargo build --release --locked`, copy `target/release/lobby_server` to `/usr/local/bin`, open UDP 27650, and run it under systemd:

    [Unit]
    Description=Cortex Command lobby server
    [Service]
    ExecStart=/usr/local/bin/lobby_server
    Restart=always
    DynamicUser=yes
    [Install]
    WantedBy=multi-user.target

## Run on Fly

    cd Tools/lobby_server
    fly launch --no-deploy --copy-config
    fly ips allocate-v4
    fly deploy --ha=false
    fly status

`fly status` must show exactly one machine; if it shows two, run `fly scale count 1`. Run them from `Tools/lobby_server` (the Dockerfile and `fly.toml` are there). Set `app` in `fly.toml` (or pass `--name` to `fly launch`) before launching. UDP on Fly needs a dedicated IPv4 address (about $2/month), and the
smallest machine (`shared-cpu-1x`, 256 MB) is about $2/month.

It must be exactly one always-running machine: games and codes live in that machine's memory, so a
second machine would have its own list, and a stopped machine would lose every game.

`LOBBY_BIND` is `fly-global-services:27650` because Fly delivers UDP to that address only. Bound to
`0.0.0.0`, replies leave from the wrong source address and clients drop them.

## Checking a deployment

    uv run --no-project python probe.py <host>:27650 --join-test

Run it from two different connections (home, phone hotspot). Python standard library only.

- `MATCH`: the lobby server and a STUN server see the same public address and port, so Fly keeps source ports and a player's NAT mapping is what the server records.
- `DIFFERENT`: the two addresses differ. Expected when testing against a local server. Against Fly it means source ports are rewritten.
- `peer notice received`: a message the server started itself reached a player behind NAT. `NOT received` means those messages are dropped.

If Fly rewrites source ports or drops server-started messages, punch-through cannot work there and
the server needs another host (the Linux machine section). Relaying still works.

The probe registers a private game named `probe` and removes it again. It skips external STUN for loopback servers. Probing a deployed server also contacts `stun.l.google.com:19302`.

## Limits

| Limit | Value |
| --- | --- |
| Datagram size | 1200 bytes including the 44-byte relay envelope where applicable |
| Listed games | 2000 |
| Listed games per IP | 4 |
| Requests per IP | 50 per second |
| Game stays in the list | 10 s after its last `host` |
| Code and secret held | 3 hours |
| Introductions in flight (including relayed) | 2000 |
| Introductions per IP | 8 |
| Introductions per game per IP | 3, subject to available slots |
| Unconfirmed introduction expires, even when relayed | 30 s |
| Relayed pairs | 200 |
| Relayed pairs per IP | 4 |
| Relay rate | 1,000,000 bytes/s per direction (burst: one second's worth) |
| Relay rate, all pairs together (`RELAY_BYTES_PER_SEC_TOTAL`) | 2,000,000 bytes/s (burst: one second's worth) |
| Send budget, everything the server sends (`SEND_BUDGET_BYTES_PER_30_DAYS`) | 250 GB per 30 days, refilled continuously (burst: 20 GB, starts full at each restart) |
| Relay stops at (`SEND_BUDGET_RELAY_RESERVE`) | 1 GB left in the send budget; at 0 the server sends nothing until it refills (it keeps receiving) |
| Games per list reply (`MAX_GAMES_PER_PAGE`) | 40 |
| List pages | 10 (later pages are empty) |
| Player name | letters and digits only, 32 at most (other characters are removed) |
| Relay closes after silence | 150 s |
| `stats` reports per IP | 12 per minute |
| `stats` reports, all senders together | 20 MB per 24 hours |
| `desync` pieces per IP (`DESYNC_PER_IP_PER_MIN`) | 600 per minute |
| `desync` pieces, all senders together (`DESYNC_BYTES_PER_DAY`) | 200 MB per 24 hours |

## What the server can see

Player addresses (public and LAN), game names, player names, activity and scene names, and all relayed
game traffic. Every match participant may learn the others' IP addresses, including in listed
games. P1 forwarding and relay traffic are unencrypted.

Reports use the same match ID for P1 through P4. Clients can disable match and desync reports with
`-net-no-stats`. A `stats` request carries match numbers (ping, input delay, waits, desyncs). After a desync,
`desync` pieces carry the game state and the active mods and global scripts. Neither report includes player names or chat.

The server uses the source address in memory for networking and rate limits. Before queuing either kind of
report for storage, it replaces the source address with a pseudonymous ID. Reports from the same public IPv4
address share one ID across ports and matches until restart. Multiple players behind a router can share an ID.
The reporting tool counts distinct IDs, which cannot reliably measure distinct people.

At startup the server draws a new 256-bit key from `/dev/urandom` and keeps it only in memory.
It stores the first 128 bits of HMAC-SHA-256 over a label and the four address bytes. The labels
`src1` for telemetry and `log1` for operational logs produce separate IDs. The archive key cannot reproduce them.
Anyone administering the live server can still observe incoming addresses.

The server writes hourly files in `STATS_DIR`, encrypts them with `STATS_FILE_KEY` and uploads them to
`STATS_ENDPOINT` and `STATS_BUCKET` using `B2_KEY_ID` and `B2_APP_KEY`. Restoring the current hour at startup
replaces old address fields with `legacy`. Earlier archives and retained object versions can still contain
addresses. The reporting tool excludes those fields from summaries.

## Known limits

- The service does not verify player identities. Someone who can spoof source IP addresses can fill the public list, push held codes out, burn another IP's rate allowance, or use up a victim IP's session allowance with spoofed joins.
- Per-IP caps may refuse honest players who share one address behind carrier-grade NAT.
- Relayed players must keep sending: the relay closes after 150 s of silence.
- The relay can send up to 2 MB/s (about 170 GB a day) if abused. That is billed egress on a metered host; `RELAY_BYTES_PER_SEC_TOTAL` is the knob.
- Address changes do not migrate an established session. A player must manually rejoin an open lobby.
- Pending introductions count against capacity until released or expired.
- One address staying inside every limit can push all held-but-unlisted codes out in about a quarter of an hour.
