# Predictive Input Buffering

Stops you from jumping too early or holding too long, without ever pressing for you.

## How it works
Every physics tick while you're holding jump, the mod runs a hidden copy of your player ahead through the game's own physics and asks: *if I hold for this one tick and then let go, do I die?*

- If you'd die, and doing the same a few ticks later (up to 12 ticks, 50 ms) would keep you alive longer, the game doesn't see your button on this tick.
- Otherwise your hold goes through as normal.

So on a frame-perfect triple spike you can press a little early and keep holding: the jump only happens on the first tick that clears it. In a wave, holding too long into a spike ceiling gets cut off at the last safe tick. A press on an orb that would throw you into spikes is ignored.

The mod **never presses for you**. The game only sees the button down on ticks where you're really holding it, and it can only make inputs later, never earlier.

## Settings
- **Enabled** and **Toggle Hotkey** (default **F8**). The hotkey shows "PIB", Enabled/Disabled and the lookahead in frames and milliseconds in the top-left corner.
- **Lookahead Frames**: 1–480 (default 120). It has to cover a full jump to see spikes you'd land on, about 100 physics ticks for a cube. 1 physics tick ≈ 4.17 ms, so 240 ticks = 1 second.
- **Window Unit**: physics ticks (240 per second, the same on every PC) or rendered frames (depends on your FPS).
- **Game Modes**: turn the mod on or off for cube, ship, ball, UFO, wave, robot, spider and swing separately.
- **Debug Log**: writes each allow/block decision to the Geode log.

## Limits
- The hidden player stops looking ahead at portals, coins and triggers, so it can't see past them.
- Higher lookahead costs more CPU while you hold jump.
