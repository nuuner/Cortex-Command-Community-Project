# Player names above controlled actors

In LAN and online matches, players should be able to tell who is controlling each visible actor, even when several actors look alike.

## Approaches

We chose **A**, a centered line above health. It keeps the health indicator in place and gives longer names room to extend in both directions. **B** would put the name beside health, saving a row but making the indicator wider on one side.

## Behavior

Show the lobby name of each other human player, teammate or opponent, directly above the health indicator on their current actor. Use the existing small HUD font without a background.

```text
   Hen
  ♥ 100
 [actor]
```

Hide your own name. Leave AI actors unnamed. When control changes, the name moves with it. A player leaving the match must leave no label behind. Follow the health indicator's visibility rules, including fog of war, hidden HUDs and the enemy HUD setting. Leave offline play unchanged.

## Implementation proposal

Use the current controller's player slot to look up the name already held by NetLockstep for chat. Skip missing names and invalid, local or inactive slots. Draw in Actor::DrawHUD using the existing wrapped coordinates. Reserve one row above health before drawing other status text. Leave pixel spacing to the implementer. No new settings, network messages or simulation changes.

## Checks

Compare both players' views in a match. Check teammates, visible and hidden enemies, switching actors, AI takeover and a player leaving. Check that long names and carried gold occupy separate rows and that the name stays aligned across the map seam.
