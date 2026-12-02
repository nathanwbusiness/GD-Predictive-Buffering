# Predictive Input Buffering

Lets your inputs be early. Press or let go a little before you need to, and the mod lands it on the tick that keeps you alive.

## How it works
When you press or let go of jump, the game doesn't see the change right away. The mod runs a hidden copy of your player ahead through the game's own physics for every tick in the **Buffer Window**, and sends your input on the tick that keeps you alive the longest. If several ticks are equally good, it picks the earliest, so nothing feels delayed when you're not in danger.

- **Press early** (a frame-perfect triple spike, a tight wave gap): the hold starts on the best tick, not the moment you pressed.
- **Let go early**: your hold is extended until the best release tick.
- **Orbs**: a press that would send you into spikes from an orb waits until it's safe.

## Game modes
The same timing applies to every mode, and each can be turned off on its own:
- **Wave, ship, swing**: both when you start holding and when you let go matter, so both are timed.
- **Cube, ball, UFO, spider**: the press is what counts and gets timed. Letting go early can still be extended if staying held (e.g. an auto-jump on landing) keeps you alive longer.
- **Robot**: the press is timed, and the release too, which effectively picks the jump height that survives.
- **Orbs and pads**: covered in every mode; a press that would use an orb into spikes waits until it's safe.
- **Dual mode**: when one button moves both players, it keeps both alive. Platformer levels are left alone.

It never cuts your hold short, never makes up a press you didn't make, and can only move inputs later, never earlier.

## Settings
- **Enabled** and **Toggle Hotkey** (default **F8**). The hotkey shows "PIB", Enabled/Disabled and the buffer window in frames and milliseconds in the top-left corner.
- **Buffer Window**: 1–240 (default 16). How early an input may be. 1 physics tick ≈ 4.17 ms, so 240 ticks = 1 second.
- **Window Unit**: physics ticks (240 per second, the same on every PC) or rendered frames (depends on your FPS).
- **Survival Check**: 30–480 ticks (default 120). How far past each candidate tick it checks for death; needs about 100 to see the landing of a cube jump.
- **Game Modes**: turn the mod on or off for cube, ship, ball, UFO, wave, robot, spider and swing separately.
- **Debug Log**: writes each delayed press or release to the Geode log.

## Limits
- The hidden player stops looking ahead at portals, coins and triggers, so it can't see past them.
- A bigger buffer window or survival check costs more CPU on each press and release.
