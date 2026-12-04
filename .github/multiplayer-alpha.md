A test build of two-player LAN games for the Cortex Command Community Project. Only the Duel Activity is supported so far. Expect bugs.

## New in alpha 11

- The pie menu, its sub-menus and the inventory carousel open, follow your mouse or stick, and close straight away. The slice you pick still acts after the input delay.
- Switching actors with Q and E moves the view straight away, and so does picking an actor while holding Q or E. The cursors for AI orders and the landing zone, and the view after your actor dies, follow straight away too. Orders and deliveries are still placed after the delay.
- The buy menu and inventory cursors follow the mouse straight away. What's under the cursor lights up after the delay, but clicks land where you clicked.
- On turrets, drones and dreadnoughts the guns follow your aim straight away, and so does your actor's head.
- Aiming over or under your actor to its other side no longer makes the gun jump.
- Moving, shooting and the sounds for all of these still wait for the delay.
- None of this has been tried with a real gamepad yet.

Alpha 11 also plays against alphas 9 and 10.

## Install

Download the zip for your system below and unzip it into a new folder. It contains the whole game, so you don't need another copy.

- **Windows:** run `Cortex Command.exe`.
- **macOS (Apple silicon):** open the `.tar` file inside to get `Cortex Command.app`, and keep it in the same folder as `Data`. If macOS refuses to open it, go to System Settings > Privacy & Security and click Open Anyway.
- **Linux:** run `CortexCommand.AppImage`. If it doesn't start, make it executable with `chmod +x CortexCommand.AppImage`.

There is no build for Intel Macs yet.

## Who can play together

- Both players need to be on the same local network: the same router, not a guest network or a VPN.
- Both need this same build, the same game resolution and the same mods.
- Windows players can only play other Windows players. macOS and Linux players can play each other.
- Only play with people you trust. The host can very likely run code on the joining player's computer.

## Host a game

1. In the main menu, click Scenario Battle.
2. Choose the Duel Activity, pick a scene and click Start Here.
3. Tick Host LAN Game.
4. Put yourself (P1) on a team. Once the other player has joined, picked the other team and is ready, click Start Game.

## Join a game

1. In the main menu, click Multiplayer.
2. Select the host's game in the list and click Join Game.
3. Put yourself (P2) on the team the host isn't on, then click Ready.

The Controls button switches between mouse and keyboard, keyboard only and gamepad. Each of you plays with your own computer's Player 1 key bindings.

## During a game

- Esc pauses the game for both players. Ending a paused match asks you to confirm.
- When a match ends, both players go back to the lobby, where you can start a rematch.

## Problems

- **The game isn't in the list:** check that you're both on the same network. On Windows, allow Cortex Command when the firewall asks, or later under Windows Security > Firewall & network protection > Allow an app through firewall. On macOS, allow incoming connections if asked.
- **The lobby says you differ in something:** change that setting on one side so both match.
- **Lag on a Mac over Wi-Fi:** the AirDrop and Handoff link interrupts Wi-Fi about twice a second. Turn it off with `sudo ifconfig awdl0 down` until Wi-Fi restarts, or use a network cable.
- **Reporting a bug:** send it to whoever shared this page, with these files from the game folder. Both players should send theirs, even if only one had the problem.
  - `LogMultiplayerHost.txt` if you hosted, or `LogMultiplayerJoiner.txt` if you joined. It keeps your last few hours of games, so it still has the one that went wrong after you restart.
  - `AbortLog.txt`, if the game crashed.
  - `LogConsole.txt`.

## Earlier alphas

- Alpha 10: with a mouse or gamepad, your arms, gun and aiming dots follow your aim straight away, and the view looks ahead along it.
- Alpha 9: fewer desyncs in matches with gold, you no longer hear the other player's menu sounds, and resyncs over a slow connection are faster.
- Alpha 8: Esc or Start backs out of the buy menu instead of pausing, you only hear your own game, and the camera stays still while paused. Also fewer stalls over slow connections, fewer desyncs with fog of war and AI, and on macOS and Linux a crash closes the game instead of freezing it.
- Alpha 6: games over a slow connection no longer freeze or end with "Lost the connection" after a long wait.
- Alpha 5: each game writes a log for you to send with bug reports.
- Alpha 4: games with Fog of War on no longer keep resyncing.
