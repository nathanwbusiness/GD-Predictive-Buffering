# Predictive Input Buffering

You stay in control. The mod runs a hidden copy of your player ahead through the game's own physics and only steps in when an input would get you killed or was clearly early.

## Cube, ball, UFO, spider, swing
A press goes straight through if you can still be saved after it, by a later click at any timing or an orb you can hit. If you can't, the press is held until the first tick where you can be. If no tick in the **Buffer Window** works, it goes through as normal.

If you let go before a held press was sent, it still lands as a tap on that tick. Releases always go straight through, so the mod never holds longer than you.

## Wave
For every tick in the Buffer Window, the mod works out how long you'd survive if your input landed there. Presses and releases follow the same rules:

- **The input would kill you**: it waits for the tick that survives longest.
- **A later tick gets past the spot where your input would crash, through the same opening**: it waits for that tick. That's an early click into a gap. "Same opening" means no block or spike sits between the two paths. If the later tick would take a different route, yours wins.
- **Anything else goes straight through.** Waiting only to hit the same wall a bit later doesn't count, so in open space and straight sections you have full freedom.

## Robot and ship
Presses work like cube: straight through unless nothing could save you. Releases work like wave.

## Dash orbs
While you're dashing, in any mode, releases work like wave, and the mod can end the dash for you (see below). A press onto a dash orb works like cube.

## Letting go for you
In robot, ship and wave, and in any mode while dashing: if you're holding, letting go is the only way to survive, and letting go right now clearly survives, the mod lets go for you on the latest tick that still works. It never presses for you, so to go back up you let go and press again.

## Settings
- **Enabled**, and **Toggle Hotkey** (F8) to switch it on or off during a level.
- **Buffer Window**: how far an input may be moved, in physics ticks (240 per second, the same on every PC). The time it covers is shown under the name. Default 16 ticks (about 67 ms), up to 120 ticks (half a second).
- **Debug Graph**: dots along your upcoming path for each tick in the window, green where your next input would survive and red where it wouldn't, plus a note in the bottom-left corner saying why the mod last held or sent an input.

Platformer levels, and dual mode where one button moves both players, are left alone.
