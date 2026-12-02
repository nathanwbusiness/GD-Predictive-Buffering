# v1.3.1
- Fix a jump sometimes getting through one tick too early: the rule now compares against holding up to 12 ticks (50 ms) later, not just the next tick.

# v1.3.0
- New core rule: every tick you hold jump, the mod checks whether "hold this tick, then let go" would kill you. If it would, and waiting a tick would help, the game does not see your button on that tick. This stops jumping too early and holding too long, in every game mode.
- The mod never presses for you: the early-press replay and held-back presses are gone.
- One "Lookahead Frames" setting (1–480, default 120) replaces the buffer window and lookahead distance; the hotkey overlay shows it with milliseconds.

# v1.2.0
- Survival lookahead: a hidden copy of the player is run ahead through the game's physics. Presses and releases that would kill you sooner than acting a little later are held back to the best tick in the buffer window (latest, middle or earliest safe tick). Works in every game mode, including wave.
- Presses that would kill you no matter when they happen (e.g. a deadly orb) are dropped.
- Per-game-mode on/off settings.
- Debug log option for lookahead decisions.

# v1.1.0
- Toggle hotkey now shows a brief top-left overlay: "PIB", Enabled/Disabled, the window size and its length in milliseconds.
- Buffer window range widened from 2–32 to 1–240 (up to 1 second in physics ticks).

# v1.0.0
- Initial release: early-press buffering for ground jumps and orbs, 2–32 frame window, physics-tick or rendered-frame timing, F8 toggle hotkey.
