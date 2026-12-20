**Everyone needs Alpha 33 (multiplayer version 31).** Update together and have the host create a new lobby. Use the same game resolution and enable the same mods in the same order.

## Download and play

Each ZIP includes the full game. Extract it into a new folder. Windows requires an all-Windows lobby. Linux and macOS players can share a lobby.

| Download | How to start |
| --- | --- |
| [Windows](https://github.com/nuuner/Cortex-Command-Community-Project/releases/download/multiplayer-alpha-33/CortexCommand.windows.zip) | Run `Cortex Command.exe`. |
| [Linux](https://github.com/nuuner/Cortex-Command-Community-Project/releases/download/multiplayer-alpha-33/CortexCommand.linux.zip) | Run `CortexCommand.AppImage`. If needed, run `chmod +x CortexCommand.AppImage` first. |
| [macOS · Apple silicon](https://github.com/nuuner/Cortex-Command-Community-Project/releases/download/multiplayer-alpha-33/CortexCommand.macos-arm64.zip) | Open the `.tar` inside the ZIP. Keep `Cortex Command.app` next to `Data`. |

## What's new in Alpha 33

- **Chat history.** Scroll through the last 64 messages with the mouse wheel or **PgUp/PgDn**. Hover over lobby chat or press **Enter** in a match. Press **End** in a match to jump to the latest messages.
- **In-game chat.** Recent messages stay visible for at least four seconds after you send a message or close chat with **Esc**.
- **Online settings.** Before joining or hosting, open **Settings → Online**. Choose 1–15 lines of in-game chat and adjust alert volume. Set it to **0%** to mute alerts.
- **Map selection.** Hosts can left-click **Scene** for the previous map or right-click for the next one without leaving the lobby.
- **Collision fix.** Changing attachments on terrain contact could crash the game, including when a modded actor picked an outfit on spawn.

## Start a match

1. **Host** — Open **Multiplayer → Host Game**. Choose LAN, a public listing or a private code. Pick an activity and a map. For a private game, share the code with your group.
2. **Guests** — Select the game under **Multiplayer** or choose **Join by code**. Pick a team and click **Ready**.
3. **Host** — Click **Start Game** when everyone is ready.

**Privacy.** Other players may see your IP address, even in relayed games. Multiplayer traffic is unencrypted. Opening Multiplayer contacts the lobby service. Matches, including LAN games, send timing reports by default. After a desync, the game also sends game state, active mods and global scripts. The server sees your IP address. Launch with `-net-no-stats` to disable reports. For offline LAN play, set `LobbyServerAddress = -` in `Userdata/Settings.ini`.

<details>
<summary>Connection problems and bug reports</summary>

If a guest disconnects, keep the game open while it tries to reconnect. Losing the host ends the session. Some activities and mods can still desync.

Include the activity, map, mods and player slots in your report. Collect each player's `LogConsole.txt` and multiplayer log, plus `AbortLog.txt` after a crash. Check for names, addresses and local file paths before sharing logs.

| Player | Multiplayer log |
| --- | --- |
| P1 | `LogMultiplayerHost.txt` |
| P2 | `LogMultiplayerJoiner.txt` |
| P3 | `LogMultiplayerP3.txt` |
| P4 | `LogMultiplayerP4.txt` |

</details>

[Multiplayer guide](https://github.com/nuuner/Cortex-Command-Community-Project/blob/multiplayer-alpha-33/README.md#online-games) · [Alpha 32 and earlier changes](https://github.com/nuuner/Cortex-Command-Community-Project/releases/tag/multiplayer-alpha-32)
