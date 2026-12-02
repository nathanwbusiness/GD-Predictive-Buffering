# Predictive Input Buffering

Ever pressed jump a split second **before** landing, or right before reaching an orb, and nothing happened? This mod remembers that press and fires it the moment it would actually work.

## How it works
1. You press jump while the player **can't** act (mid-air, or not yet touching an orb).
2. The press is stored for the **Buffer Window** (1–240 frames).
3. If the player lands or touches an orb within that window, and you've already let go, the press is replayed for one physics tick.
4. If the window runs out first, the press is dropped.

If you're still *holding* jump when you land, GD's own hold-to-jump takes over and nothing extra is sent.

## Survival lookahead
When you press or release, the mod runs a hidden copy of your player ahead through the game's own physics:
- If acting right now would kill you sooner than acting a little later (a triple spike pressed too early, a tight wave gap), your input is held back to the best tick in the Buffer Window.
- If acting at any tick would kill you sooner than not acting at all (an orb that throws you into spikes), the press is ignored.
- It can only move an input **later**, never earlier, so a late press can't be saved.
- The hidden player stops looking ahead at portals, coins and triggers, so it can't see past them.

## Settings
- **Enabled**: on or off.
- **Buffer Window**: 1–240 frames (1 physics tick ≈ 4.17 ms, so 240 ticks = 1 second).
- **Window Unit**: physics ticks (240 per second, the same on every PC) or rendered frames (depends on your FPS).
- **Buffer Ground Jumps** / **Buffer Orb Presses**: choose what gets buffered.
- **Survival Lookahead**, **Timing Choice** (latest, middle or earliest safe tick), **Lookahead Distance**, **Hold Back Releases**, **Drop Deadly Presses**.
- **Game Modes**: turn the mod on or off for cube, ship, ball, UFO, wave, robot, spider and swing separately.
- **Toggle Hotkey**: default **F8**, works during a level. Shows "PIB", Enabled/Disabled and the window in ticks and milliseconds in the top-left corner.
