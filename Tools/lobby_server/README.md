# Lobby server

A small UDP server for Cortex Command's online multiplayer. It keeps the list of public games and
looks up games by invite code. It introduces two players to each other so their NATs let the game
through (punch-through), and relays their traffic when that fails. Standard library only, no dependencies.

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

The probe registers a private game named `probe` and removes it again. It contacts only the given server and `stun.l.google.com:19302`.

## Limits

| Limit | Value |
| --- | --- |
| Datagram size | 1200 bytes |
| Listed games | 2000 |
| Listed games per IP | 4 |
| Requests per IP | 50 per second |
| Game stays in the list | 10 s after its last `host` |
| Code and secret held | 3 hours |
| Introductions in flight (including relayed) | 2000 |
| Introductions per IP | 8 |
| Introductions per game per IP | 2 |
| Introduction lapses if not relayed | 30 s |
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
| `desync` pieces per IP (`DESYNC_PER_IP_PER_MIN`) | 600 per minute |
| `desync` pieces, all senders together (`DESYNC_BYTES_PER_DAY`) | 200 MB per 24 hours |

## What the server can see

Player addresses (public and LAN), game names, player names, activity and scene names, and all relayed
game traffic. Relayed traffic is not encrypted. Logs mask the last two bytes of addresses.

A `stats` request carries match numbers (ping, input delay, waits, desyncs) and no names or chat. The server
stores each report with the full IP address in an hourly file in `STATS_DIR`. It encrypts these files and
uploads them to a storage bucket (`STATS_ENDPOINT`, `STATS_BUCKET`). The secrets are `B2_KEY_ID`, `B2_APP_KEY`
and `STATS_FILE_KEY`. On start the container restores the current hour's file from the bucket.

After a desync the game also sends `desync` pieces, which the server stores with the full IP address like the stats:
the game's own log of that desync (the state of the game at that moment) and which mods and global scripts are on,
with no names or chat.

## Known limits

- There is no authentication. Someone who can spoof source IP addresses can fill the public list, push held codes out, burn another IP's rate allowance, or use up a victim IP's session allowance with spoofed joins.
- A former peer who can spoof the other side's address can keep a dead relay pair alive.
- Per-IP caps may refuse honest players who share one address behind carrier-grade NAT.
- Relayed players must keep sending: the relay closes after 150 s of silence.
- The relay can send up to 2 MB/s (about 170 GB a day) if abused. That is billed egress on a metered host; `RELAY_BYTES_PER_SEC_TOTAL` is the knob.
- A player whose address changes mid-session keeps getting introduced under the old one until the session ends (30 s, or as long as a relayed pair lives).
- A third join attempt to the same game from one IP within 30 s (new ports each time) gets no answer.
- One address staying inside every limit can push all held-but-unlisted codes out in about a quarter of an hour.
