# Predictive Input Buffering

Ever pressed jump a split second **before** landing, or right before reaching an orb, and nothing happened? This mod remembers that press and fires it the moment it would actually work.

## How it works
1. You press jump while the player **can't** act (mid-air, or not yet touching an orb).
2. The press is stored for the **Buffer Window** (1–240 frames).
3. If the player lands or touches an orb within that window, and you've already let go, the press is replayed for one physics tick.
4. If the window runs out first, the press is dropped.

Ship, UFO, wave and swing always respond to a press immediately, so they are never buffered. If you're still *holding* jump when you land, GD's own hold-to-jump takes over and nothing extra is sent.

## Settings
- **Enabled**: on or off.
- **Buffer Window**: 1–240 frames (1 physics tick ≈ 4.17 ms, so 240 ticks = 1 second).
- **Window Unit**: physics ticks (240 per second, the same on every PC) or rendered frames (depends on your FPS).
- **Buffer Ground Jumps** / **Buffer Orb Presses**: choose what gets buffered.
- **Toggle Hotkey**: default **F8**, works during a level.
