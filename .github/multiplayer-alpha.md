A test build of two-player games over a LAN or the internet for the Cortex Command Community Project. Tested with Duel and Brain vs Brain. Expect bugs.

## New in alpha 21

- Restart a match for both players: press Esc, then F9, then Enter. You both go back to the lobby and the match starts again by itself.
- Chat lines have a dark background, and a message from the other player plays a sound. To change the sound, replace `Data/Base.rte/Sounds/GUIs/ChatMessage.flac`.
- When the game waits for the other player, the line at the bottom left says why: "connection unstable" or "NAME's PC can't keep up".
- When a player leaves or the connection drops, the game shows why for 2 seconds before going back to the lobby.

Alpha 21 only plays against alpha 21.

## Install

Unzip the zip for your system into a new folder. It holds the whole game.

- **Windows:** run `Cortex Command.exe`.
- **macOS (Apple silicon):** open the `.tar` inside to get `Cortex Command.app`, and keep it next to `Data`. If macOS refuses to open it, click Open Anyway in System Settings > Privacy & Security.
- **Linux:** run `CortexCommand.AppImage` (`chmod +x` it if it doesn't start).

There is no Intel Mac build.

## Who can play together

- Both players need this build, the same game resolution and the same mods.
- Windows only plays Windows. macOS and Linux play each other.
- LAN: the same local network, not a guest network or a VPN.
- Online: no VPN needed. Online games need a name (letters and digits, up to 32). A "(relayed)" title means the server passes everything on, unencrypted, with more ping.
- The server sees both players' IP addresses, and joining an Online game gives each player the other's. Anyone can join a listed game that has room. Only play with people you trust.
- The Multiplayer screen and Online hosting contact the server (`cccp-mp.fly.dev:27650`). LAN hosting and single player don't. `LobbyServerAddress = -` in `Settings.ini` turns online play off.

## Host

1. Main menu > Scenario Battle. Pick Duel or Brain vs Brain and a scene, then Start Here.
2. Set Multiplayer to LAN, Online or Online (code only). The code shows in the title.
3. Put yourself (P1) on a team. When the other player is ready, click Start Game.

## Join

1. Main menu > Multiplayer. Select the game and click Join Game, or use Join by code.
2. Pick the other team and click Ready.

Each of you plays with your own Player 1 controls. The Controls button switches between mouse and keyboard, keyboard only and gamepad.

## During a game

- Esc pauses for both players. While paused, F9 restarts the match and F10 ends it, for both.
- After a match, both go back to the lobby for a rematch.
- To change activity or map, the host presses Esc in the lobby and picks one on the planet. Disband Lobby ends the game for both.

## Problems

- **The game isn't in the list:** check you're on the same network, and allow Cortex Command through the firewall.
- **The lobby says you differ:** change that setting on one side. If it names a mod, copy that mod's folder from one player to the other.
- **Lag on a Mac over Wi-Fi:** run `sudo ifconfig awdl0 down` (lasts until Wi-Fi restarts), or use a cable.
- **Bugs:** both players send `LogMultiplayerHost.txt` or `LogMultiplayerJoiner.txt`, `LogConsole.txt`, and `AbortLog.txt` after a crash, all from the game folder.

## Earlier alphas

- Alpha 20: Fog of War no longer covers your own bunker on wrapping maps, fewer desyncs with AI, the lobby names a mod whose copy differs, and buy menu fixes.
- Alpha 19: the other player waits in your game while you pick another activity or map, big maps run faster, and desyncs send the game's state to the server.
- Alpha 18: Cyrillic chat, your own build area always visible in Brain vs Brain, and match numbers and your IP sent to the server.
- Alpha 16: chat during a match (Enter).
- Alpha 15: Online games through a lobby server, with a relay when routers block a direct link.
- Alpha 13: fewer waits over slow connections and a lower input delay after lag spikes.
