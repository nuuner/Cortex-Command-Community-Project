**Everyone in the lobby needs the same build.** This build uses multiplayer version 31. Update together and have the host create a new lobby.

## What's new since Alpha 32

- **Chat history.** Scroll through the last 64 messages in the lobby or during a match. Recent messages stay visible for four seconds after you send or close chat.
- **Chat settings.** Before joining or hosting, open **Settings → Online** from the main menu to show 1–15 lines of in-game chat and adjust the volume of incoming message alerts. Set it to **0%** to mute alerts.
- **Scene selection.** Hosts can left-click **Scene** for the previous map or right-click for the next one without leaving the lobby.
- **Collision fix.** Changing attachments during terrain contact could crash the game, including when a modded actor picked its outfit on spawn.

## Alpha 32

- **Bunker Breach.** Defender AI spreads guard searches over several updates, reuses door searches for repeated targets and can call drops on maps without reinforcement doors.
- **Map loading.** Teams reuse the initial terrain scan before calculating their own door costs.

## Alpha 31

- **Multiple network connections.** If the same LAN lobby appears over Wi-Fi, Ethernet or a VPN, it gets one listing. Joining checks up to four addresses and requests a seat through the first one that answers.
- **LAN joins.** Guests get three seconds for a reply after the first join attempt, even if the menu stalled or checking addresses took time. The host checks the lobby ID before assigning a seat so an old listing can't send you into a different game.
- **Full lobbies.** If the first reply gets lost, a LAN host repeats the full-game message when the guest retries.
- **Connection troubleshooting.** The host logs how many requests arrived, how many replies went out and whether any failed to send. The guest logs how many requests it sent before a timeout. These messages stay local and contain no IP addresses.

### Known limits

Reconnecting requires the original game process and a working route back to the host. Switching networks can prevent a return. The countdown covers reconnecting. Transferring a large map can take longer. Some activities and mods can still desync. If recovery fails, include the activity, scene and each player's log in your report.

## Install

Extract the download for your system into a new folder. Each package includes the full game.

- **Windows:** run `Cortex Command.exe`.
- **macOS (Apple silicon):** open the `.tar` inside to get `Cortex Command.app`, and keep it next to `Data`. If macOS refuses to open it, click Open Anyway in System Settings > Privacy & Security.
- **Linux:** run `CortexCommand.AppImage` (`chmod +x` it if it doesn't start).

There is no Intel Mac build.

## Who can play together

- Use the same build, game resolution and enabled mods in the same load order. Extra disabled mods are fine. Windows players need other Windows players. macOS and Linux players can play together.
- For LAN, use the same local network. Guest networks and VPNs may block discovery.
- When hosting online, press Enter to accept the suggested name or type your own to save it. Names allow up to 32 letters and digits. Anyone can join a listed game with room. Share a private code only with people you trust.
- **All players may learn one another's IP addresses**, including in publicly listed games. The online server also sees your address. Forwarding through the host or server does not encrypt traffic or guarantee that your address stays private.
- The Multiplayer screen and online hosts contact the lobby service (`cccp-mp.fly.dev:27650`). You can host a LAN game offline.
- Multiplayer games, including LAN games, report match timing by default. After a desync they also send game state, active mods and global scripts. The server sees your IP address when it receives a report. Launch with `-net-no-stats` to disable reports. Set `LobbyServerAddress = -` in `Userdata/Settings.ini` to disable online play and reporting.

## Start a game

1. **Host** — **Multiplayer → Host Game**. Choose an activity and visibility, select a site on the planet and click **Start Here**. For a private game, choose **Online (code only)** and share the code using **Copy**.
2. **Guests** — Main menu > Multiplayer. Check the player count and capacity, select a game and click Join Game, or use Join by code. P1 hosts. Each guest gets the lowest free slot from P2 to P4.
3. **Everyone** — Pick your own team. Each computer uses its own Player 1 controls and view. Use Controls for mouse and keyboard, keyboard only or gamepad. The host sets the game options and CPU teams. The lowest-numbered player on each human team chooses its tech where available.
4. **Guests** — Click Ready. A player joining or leaving, a setup change or a controls change clears readiness. Check your team and ready up again.
5. **Host** — Click Start Game once every guest is ready and the teams are legal. You can leave slots empty. If someone fails to load, the group can retry in the lobby.

### Activity limits

The list shows the largest group that can fit. A particular setup can still need changes. Humans cannot join a CPU team. The host can move optional CPUs. Locked CPU teams stay in place. The host can cycle compatible maps with the **Scene** button or press Esc to choose a scene or activity on the planet. Choose an activity that fits everyone or use Disband Lobby.

If guests are connected, click **Confirm** to disband. To change the Multiplayer setting, select the new mode twice within five seconds. Returning to the main menu or resuming a local game also needs a second press. Waiting five seconds cancels the prompt. After a match ends or a launch is cancelled, the private invite code remains in the lobby and on the planet screen.

If a join request expires while the host changes activities, try joining the same code again. The host can keep the players already connected.

For mod authors, the same rules apply to all menu-visible activity presets and compatible scenes.

- Hosting requires `MaxPlayerSupport >= 2` and `HumansCanSpectate = 0`. Capacity is at most four, the default for `MaxPlayerSupport`.
- `MinTeamsRequired` counts occupied teams, including CPUs. `TeamOfPlayer1` and similar fields set defaults.
- `MaxNetworkPlayersPerTeam` is optional. Team sharing is unrestricted by default. Duel sets it to 1, so its two teams fit two opponents. This limit has no effect on local games.

## During a game

Press **Enter** to open chat. Use the mouse wheel or **PgUp/PgDn** to scroll, and **End** to return to the newest messages. Press **Enter** to send or **Esc** to close without sending. In the lobby, hover over chat to scroll.

Anyone can pause with **Esc**. The host or the player who paused can resume with Esc. While paused or waiting, click a button or use its shortcut. Confirm with Enter or cancel with Esc.

| Who | Key | Action |
| --- | --- | --- |
| Guest | F10 | Leave the match |
| Host | F2 / F3 / F4 | Kick P2 / P3 / P4 respectively |
| Host | F8 | Leave and close the session for everyone |
| Host | F9 | Restart with the remaining group if the setup is still valid |
| Host | F10 | End the match and return everyone still connected to the lobby |

In the lobby, the host can click a guest's name, then **Confirm** within four seconds. A kicked player can manually rejoin an open lobby. Leaving or getting kicked ends eligibility to reconnect to the current match. There are no spectators, new mid-match joins or host transfers.

When a guest leaves, gets kicked or times out, the other players keep their slots. Teammates keep the team's units, brains and funds. A team losing its last human is eliminated and its deliveries are cancelled. CPU teams stay in play. The activity decides when the match is over. When it finishes, connected players return to the lobby and guests can ready up for a rematch. Losing the host ends the session.

## Problems

- **Missing game** — Check the build, network and firewall. For online games check the server version too.
- **LAN game appears but the host doesn't answer** — Check that both firewalls allow the game on your local network. Try **Online (code only)** if LAN traffic is blocked. To report a failed join, close the lobby, quit the game and share the LAN lines from both players' `LogConsole.txt` files.
- **Lobby mismatch** — Check the named setting or file. After changing enabled mods in Mod Manager, restart the game. If copies of a mod differ, move the old mod folder out of `Mods`, install a fresh copy from the same archive on both computers and restart the game.
- **Custom scene mismatch** — Check that everyone has the same scene definition and images. After editing or installing a scene, restart the game to reload it. Terrain repairs apply to the current match and leave your installed files untouched.
- **Lag** — Use wired connections where possible. Each computer needs upload capacity for every other player. P1 may also forward traffic. The slowest required link affects everyone. A guest departure can briefly pause the group while the remaining players agree on the last input to keep.
- **Mac Wi-Fi** — A cable can help. The earlier alpha workaround, `sudo ifconfig awdl0 down`, disables the Apple wireless direct link interface until Wi-Fi restarts.
- **Bug reports** — Collect each player's log from the game folder, plus `LogConsole.txt` and, after a crash, `AbortLog.txt`. Include the activity, scene and slots. Check logs for names, addresses and local file paths before sharing them publicly.

| Player | Log |
| --- | --- |
| P1 | `LogMultiplayerHost.txt` |
| P2 | `LogMultiplayerJoiner.txt` |
| P3 | `LogMultiplayerP3.txt` |
| P4 | `LogMultiplayerP4.txt` |

## Earlier alphas

- Alpha 30 added random fallback names, clearer mod checks and private telemetry IDs. It fixed match recovery, Bunker Breach saves and Solaris firing timing.
- Alpha 29 improved particle synchronization, reduced repair sizes, added clickable pause controls and expanded desync reports.
- Alpha 28 added automatic reconnects, recovery progress and the option to continue without a missing guest.
- Alpha 27 identified the first differing mod file or game version and added Cyrillic lobby chat.
- Alpha 26 added player names above controlled actors, local fullscreen switching and a notice when the multiplayer console is unavailable.
- Alpha 25 updated the game browser and team setup, added lobby chat and custom map checks, and improved terrain synchronization and recovery.
- Alpha 24 added direct connections between players, relay and host forwarding, and route changes during play.
- Alpha 23 added games for up to four people, guest departures and host controls.
- Alpha 22 reduced desyncs when mods position objects above actors and fixed repeated desyncs caused by differences in team gold.
- Alpha 21: restart a match for both players (Esc, F9, Enter), chat background and sound, the reason the game waits, and the reason a match ended.
- Alpha 20: Fog of War no longer covers your own bunker on wrapping maps, fewer desyncs with AI, the lobby names a mod whose copy differs, and buy menu fixes.
- Alpha 19: the other player waits in your game while you pick another activity or map, big maps run faster, and desyncs send the game's state to the server.
- Alpha 18: Cyrillic chat, your own build area always visible in Brain vs Brain, and match numbers and your IP sent to the server.
- Alpha 16: chat during a match (Enter).
- Alpha 15: Online games through a lobby server, with a relay when routers block a direct link.
- Alpha 13: fewer waits over slow connections and a lower input delay after lag spikes.
