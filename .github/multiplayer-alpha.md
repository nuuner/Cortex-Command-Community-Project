A test build of LAN and online multiplayer for the Cortex Command Community Project. Expect bugs.

## What changed from Alpha 24 to Alpha 25

**Everyone needs Alpha 25.** Update together and create a new lobby. Alpha 25 uses simulation version 24, so Alpha 24 clients cannot join. Online games still use the same CCO3 lobby service. LAN games work offline.

### Find or host a game

- Open **Multiplayer** to enter your name, choose controls, browse games or host. Filter by **All Games**, **LAN** or **Online**, or refresh the list. The browser now tells you when an online search has finished with no games.
- Select a game to see its scene preview when available, activity, host and open slots. Full games and incompatible versions have joining disabled. If the selected host disappears, choose another game explicitly.
- **Host Game** opens the familiar planet screen with activities that support multiplayer. Choose LAN, a public listing or a private code before picking a site. The picker remembers the previous activity and site when available. You can still host from **Scenario Battle**.
- Use **Copy** in the lobby to share the six-character invite code. If hosting fails, the setup screen explains how to retry.

### Set up a match together

- The lobby uses the single-player team grid, device icons, difficulty and starting gold sliders, activity options, CPU controls, technology and AI skill settings. Guests see the host's settings and can change the choices they own.
- Hosts can cycle through compatible sites with **Scene**. The lobby shows the scene preview, player count, names, open and closed slots, and each player's status. Your column is highlighted. Use **Join** or **Clear** to change your team. Empty cells use the single-player background. Team limits now apply when you choose a team, so Duel blocks a second player from joining an occupied team. Activities that allow teammates still support shared teams.
- Guests can ready up or cancel Ready. The lobby explains what is holding up the start. Hosts can remove a guest by clicking their name and confirming.
- **Lobby chat** lets you coordinate before launch. Press **Enter** or click **Send** in the lobby chat box. Messages support up to 80 printable ASCII characters. Sending a message keeps everyone ready, and a guest's draft survives a map change. Rapid repeat sends keep the draft for retry. Pasting into length-limited fields now follows the same rules as typing.

### Custom maps and terrain

- **Before Ready**, the game checks the selected custom scene and the files it uses, including included definitions, inherited presets and image frames. Reselecting a scene checks it again. A missing, unreadable or different copy blocks Ready and identifies the map. Install the same files on every machine.
- **During loading**, the host compares the terrain layout and all three layers before play starts. If compatible copies generate different pixels, only players who need repairs receive the affected tiles. Everyone verifies the result before the first update. Incompatible layouts or starting states stop the launch.
- **During play**, the game checks the terrain's material, foreground and background over 60 simulation updates, about one second at full speed. A persistent difference can briefly pause the match for repair. If a repair needs a full rebuild, it now includes all three terrain layers. The game checks the result, including fog, before play continues. Repairs affect the running match and leave installed files alone.
- Recalculating paths for different teams now preserves damage to doors. Players retry missing state comparisons after packet loss so a later matching update cannot hide a missed terrain or fog check. Recovery retries missing acknowledgements, checks who sent each repair and rejects malformed tiles or extra compressed data.

### Diagnostics and testing

- Player logs and desync reports now distinguish launch problems from differences during play. They identify affected terrain layers, tile transfers by player and whether verification, repair or a rebuild succeeded. The log comparison and reporting tools read these details. The reporting opt-out also covers launch diagnostics. Use `-net-no-stats` to opt out.
- New tests cover the hosting shortcut, team limits, lobby chat, map dependencies, lost messages, invalid terrain data and recovery. The multiplayer test tools now use simulation version 24 for listings, relay checks and match reports. A new benchmark measures startup time, simulation work and network traffic. The extra terrain check can increase loading time.
- [Full Alpha 24 to Alpha 25 code comparison](https://github.com/nuuner/Cortex-Command-Community-Project/compare/multiplayer-alpha-24...multiplayer-alpha-25)

### What we tested and known limits

All 31 local multiplayer scenarios passed on Apple silicon, including Duel, shared teams in Brain vs Brain, Skirmish Defense, cooperative Wave Defense, packet loss, departures and recovery. Separate four-player tests covered LAN, public listings, private codes, relays and mixed connections using a local server.

Some activities and mods can still desync. **Repeated recovery failures can cause a long pause.** In one test we forced two guests to fail verification while a third disconnected. The remaining players waited about two minutes through ten attempts before the match ended. If you encounter a problem, include the activity, scene and each player's log.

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

In the lobby, the host can click a guest's name, then **Confirm** within four seconds. A kicked player can manually rejoin an open lobby. There are no spectators, mid-match joins, reconnections or host transfers.

When a guest leaves, gets kicked or times out, the other players keep their slots. Teammates keep the team's units, brains and funds. A team losing its last human is eliminated and its deliveries are cancelled. CPU teams stay in play. The activity decides when the match is over. When it finishes, connected players return to the lobby and guests can ready up for a rematch. Losing the host ends the session.

## Problems

- **Missing game** — Check the build, network and firewall. For online games check the server version too.
- **Lobby mismatch** — Match the named setting or install the same version of the named mod on each computer.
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
