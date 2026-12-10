A test build of two-player games over a LAN or the internet for the Cortex Command Community Project. Duel and Brain vs Brain are the Activities tested so far. Expect bugs.

## New in alpha 20

- Brain vs Brain: Fog of War no longer covers your own bunker when it sits across the edge of a wrapping map, as on Highlands Bunkers.
- Fewer desyncs in games with AI: the AI hears alarms in the same order on both computers.
- The lobby checks that you both have the same copy of each mod, not only the same version, and names the mod that differs.
- Buy menu: buying right after you reorder the cart buys it in the new order.
- Buy menu: you hear the error sound when a purchase fails because your gold ran out just before it arrived.

Alpha 20 only plays against alpha 20.

## New in alpha 19

- The other player stays in your game while you go back to the planet to pick another activity or map. The planet screen shows the game you're hosting and a Disband Lobby button.
- Games on big maps run faster. The desync check of Fog of War took too long on them.
- After a desync the game also sends the multiplayer server the state of the game at that moment and which mods and global scripts are on. No names or chat.


## New in alpha 18

- Chat accepts Russian, Ukrainian and Belarusian letters.
- Brain vs Brain: you always see your own build area, also when the fight starts with Fog of War on.
- Fog of War no longer depends on your screen size. That difference could cause desyncs.
- The game reports match numbers (ping, input delay, waits, desyncs) and your IP address to the multiplayer server. No names or chat.

## New in alpha 16

- Chat during a match: Enter opens it, Enter sends, Escape cancels. Lines are up to 80 characters.

## New in alpha 15

- Online games: set Multiplayer to Online or Online (code only) when hosting, and join from the Multiplayer list or by code. No VPN or Radmin is needed.
- When the routers block a direct link, the game goes through the server's relay.
- The line at the bottom left of the screen says whether the game is peer-to-peer or on the relay.
- Online games need a player name.
- Enter works in text boxes.

## Install

Download the zip for your system below and unzip it into a new folder. It contains the whole game, so you don't need another copy.

- **Windows:** run `Cortex Command.exe`.
- **macOS (Apple silicon):** open the `.tar` file inside to get `Cortex Command.app`, and keep it in the same folder as `Data`. If macOS refuses to open it, go to System Settings > Privacy & Security and click Open Anyway.
- **Linux:** run `CortexCommand.AppImage`. If it doesn't start, make it executable with `chmod +x CortexCommand.AppImage`.

There is no build for Intel Macs yet.

## Who can play together

- Over the internet, no VPN or Radmin is needed: Online games go through a lobby server. A title with "(relayed)" means the routers blocked a direct link, so the server passes everything on, unencrypted, with more ping.
- The server sees both players' IP addresses. Joining an Online game gives the joiner the host's addresses and the host the joiner's, relayed or not. The list shows no addresses, but anyone can join a listed game that has room.
- Opening the Multiplayer screen contacts the server (`cccp-mp.fly.dev:27650`), even for a LAN game, and so does hosting Online or Online (code only). Hosting on the LAN and single player don't.
- Online games need a name (letters and digits, 32 at most): when hosting, in the Name box on the Scenario Battle setup screen; when joining, in the Name box on the Multiplayer screen. Join from the Multiplayer list, or with "Join by code" and the code from the host's title.
- `LobbyServerAddress` in `Settings.ini` points the game at another server (source in `Tools/lobby_server`), and `-` turns online play off and contacts no server.
- For a LAN game, both players need to be on the same local network: the same router, not a guest network or a VPN.
- Both need this same build, the same game resolution and the same mods.
- Windows players can only play other Windows players. macOS and Linux players can play each other.
- Only play with people you trust.

## Host a game

1. In the main menu, click Scenario Battle.
2. Choose the Duel or Brain vs Brain Activity, pick a scene and click Start Here.
3. Set Multiplayer to LAN, Online or Online (code only). Online shows a six-character code in the title.
4. Put yourself (P1) on a team. Once the other player has joined, picked the other team and is ready, click Start Game.

## Join a game

1. In the main menu, click Multiplayer.
2. Select the host's game in the list and click Join Game.
3. Put yourself (P2) on the team the host isn't on, then click Ready.

The Controls button switches between mouse and keyboard, keyboard only and gamepad. Each of you plays with your own computer's Player 1 key bindings.

## During a game

- Esc pauses the game for both players. Ending a paused match asks you to confirm.
- When a match ends, both players go back to the lobby, where you can start a rematch.
- To play another activity or map, the host presses Esc in the lobby and picks one on the planet. The other player waits in the game. Disband Lobby or Back to Main Menu ends the game for both.

## Problems

- **The game isn't in the list:** check that you're both on the same network. On Windows, allow Cortex Command when the firewall asks, or later under Windows Security > Firewall & network protection > Allow an app through firewall. On macOS, allow incoming connections if asked.
- **The lobby says you differ in something:** change that setting on one side so both match. If it names a mod, copy that mod's folder from one player to the other.
- **Lag on a Mac over Wi-Fi:** the AirDrop and Handoff link interrupts Wi-Fi about twice a second. Turn it off with `sudo ifconfig awdl0 down` until Wi-Fi restarts, or use a network cable.
- **Reporting a bug:** send it to whoever shared this page, with these files from the game folder. Both players should send theirs, even if only one had the problem.
  - `LogMultiplayerHost.txt` if you hosted, or `LogMultiplayerJoiner.txt` if you joined. It keeps your last few hours of games, so it still has the one that went wrong after you restart.
  - `AbortLog.txt`, if the game crashed.
  - `LogConsole.txt`.

## Earlier alphas

- Alpha 13: the game stops much less often to wait over a slow connection, the input delay comes back down within seconds after a lag spike, a computer that stalls catches up, and the match starts for both players at the same moment.
- Alpha 12: pie sub-menus work, the buy menu responds at once and your saved loadouts work again, and the logs say what differed when two games stop matching.
- Alpha 11: the pie menu, actor switching, cursors and the buy menu cursor follow you straight away, turret guns and the head follow your aim, and aiming across your actor no longer makes the gun jump.
- Alpha 10: with a mouse or gamepad, your arms, gun and aiming dots follow your aim straight away, and the view looks ahead along it.
- Alpha 9: fewer desyncs in matches with gold, you no longer hear the other player's menu sounds, and resyncs over a slow connection are faster.
- Alpha 8: Esc or Start backs out of the buy menu instead of pausing, you only hear your own game, and the camera stays still while paused. Also fewer stalls over slow connections, fewer desyncs with fog of war and AI, and on macOS and Linux a crash closes the game instead of freezing it.
- Alpha 6: games over a slow connection no longer freeze or end with "Lost the connection" after a long wait.
- Alpha 5: each game writes a log for you to send with bug reports.
- Alpha 4: games with Fog of War on no longer keep resyncing.
