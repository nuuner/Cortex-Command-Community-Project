A test build of LAN and online multiplayer for the Cortex Command Community Project. Expect bugs.

## What's new in Multiplayer Alpha 28

**Everyone in the lobby needs multiplayer version 26.** Update together before hosting or joining. Alpha 27 and earlier builds cannot join Alpha 28 games.

- **Reconnect automatically.** If your connection drops mid-match, keep the game open. After three seconds of silence, the host holds your slot for 30 seconds. The group pauses while you reconnect.
- **Keep playing with the same team.** The game checks the players, units, funds, fog and terrain before resuming. If the check fails, the host sends a snapshot. The waiting screen shows transfer progress. Each failed snapshot gets one retry.
- **Continue without a missing guest.** The host can press **F2**, **F3** or **F4** for the guest shown on the countdown, then **Enter** to confirm or **Esc** to keep waiting.

[Compare Alpha 27 and Alpha 28](https://github.com/nuuner/Cortex-Command-Community-Project/compare/multiplayer-alpha-27...multiplayer-alpha-28)

### Known limits

Reconnecting requires the original game process and a working route back to the host. Switching networks can prevent a return. The countdown covers reconnecting. Transferring a large map can take longer. Some activities and mods can still desync. If recovery fails, include the activity, scene and each player's log in your report.

## Install

Extract the download for your system into a new folder. Each package includes the full game.

- **Windows:** run `Cortex Command.exe`.
- **macOS (Apple silicon):** open the `.tar` inside to get `Cortex Command.app`, and keep it next to `Data`. If macOS refuses to open it, click Open Anyway in System Settings > Privacy & Security.
- **Linux:** run `CortexCommand.AppImage` (`chmod +x` it if it doesn't start).

There is no Intel Mac build.

## Who can play together

- Use the same build, game resolution and mods. Windows players need other Windows players. macOS and Linux players can play together.
- For LAN, use the same local network. Guest networks and VPNs may block discovery.
- Online games need a name of up to 32 letters and digits. Anyone can join a listed game with room. Share a private code only with people you trust.
- **All players may learn one another's IP addresses**, including in publicly listed games. The online server also sees your address. Forwarding through the host or server does not encrypt traffic or guarantee that your address stays private.
- The Multiplayer screen and online hosts contact the lobby service (`cccp-mp.fly.dev:27650`). LAN hosting needs no service. Match reports can include your IP address, timing and game state after a desync. Launch with `-net-no-stats` to disable reports. Set `LobbyServerAddress = -` in `Userdata/Settings.ini` to disable online play and reporting.

## Start a game

1. **Host** — **Multiplayer → Host Game**. Choose an activity and visibility, select a site on the planet and click **Start Here**. For a private game, choose **Online (code only)** and share the code using **Copy**.
2. **Guests** — Main menu > Multiplayer. Check the player count and capacity, select a game and click Join Game, or use Join by code. P1 hosts. Each guest gets the lowest free slot from P2 to P4.
3. **Everyone** — Pick your own team. Each computer uses its own Player 1 controls and view. Use Controls for mouse and keyboard, keyboard only or gamepad. The host sets the game options and CPU teams. The lowest-numbered player on each human team chooses its tech where available.
4. **Guests** — Click Ready. A player joining or leaving, a setup change or a controls change clears readiness. Check your team and ready up again.
5. **Host** — Click Start Game once every guest is ready and the teams are legal. You can leave slots empty. If someone fails to load, the group can retry in the lobby.

### Activity limits

The list shows the largest group that can fit. A particular setup can still need changes. Humans cannot join a CPU team. The host can move optional CPUs. Locked CPU teams stay in place. To change the scene or activity, press Esc in the host lobby and pick again on the planet. Choose an activity that fits everyone or use Disband Lobby.

If guests are connected, click **Confirm** to disband. To change the Multiplayer setting, select the new mode twice within five seconds. Returning to the main menu or resuming a local game also needs a second press. Waiting five seconds cancels the prompt. After a match ends or a launch is cancelled, the private invite code remains in the lobby and on the planet screen.

If a join request expires while the host changes activities, try joining the same code again. The host can keep the players already connected.

For mod authors, the same rules apply to all menu-visible activity presets and compatible scenes.

- Hosting requires `MaxPlayerSupport >= 2` and `HumansCanSpectate = 0`. Capacity is at most four, the default for `MaxPlayerSupport`.
- `MinTeamsRequired` counts occupied teams, including CPUs. `TeamOfPlayer1` and similar fields set defaults.
- `MaxNetworkPlayersPerTeam` is optional. Team sharing is unrestricted by default. Duel sets it to 1, so its two teams fit two opponents. This limit has no effect on local games.

## During a game

Press **Enter** for chat. Anyone can pause with **Esc**. The host or the player who paused can resume with Esc. While paused, use these keys and confirm with Enter or cancel with Esc.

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
- **Lobby mismatch** — Check the named setting or file. If the mod differs, move the old mod folder out of `Mods`, install a fresh copy from the same archive on both computers and restart the game.
- **Custom scene mismatch** — Check that everyone has the same scene definition and images. After editing or installing a scene, restart the game to reload it. Terrain repairs apply to the current match and leave your installed files untouched.
- **Lag** — Use wired connections where possible. Each computer needs upload capacity for every other player. P1 may also forward traffic. The slowest required link affects everyone. A guest departure can briefly pause the group while the remaining players agree on the last input to keep.
- **Mac Wi-Fi** — A cable can help. The earlier alpha workaround, `sudo ifconfig awdl0 down`, disables the Apple wireless direct link interface until Wi-Fi restarts.
- **Bug reports** — Collect each player's log from the game folder, plus `LogConsole.txt` and, after a crash, `AbortLog.txt`. Include the activity, scene and slots.

| Player | Log |
| --- | --- |
| P1 | `LogMultiplayerHost.txt` |
| P2 | `LogMultiplayerJoiner.txt` |
| P3 | `LogMultiplayerP3.txt` |
| P4 | `LogMultiplayerP4.txt` |

## Earlier alphas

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
