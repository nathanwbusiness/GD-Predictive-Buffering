# Predictive Input Buffering

Lets your inputs be early. Press or let go a little before you need to, and the mod lands it on the tick that keeps you alive.

## How it works
When you press or let go of jump, the game doesn't see the change right away. The mod runs a hidden copy of your player ahead through the game's own physics for every tick in the **Buffer Window** and sends your input on the earliest tick that is **clear**:

1. **No later tick gives you clearly more room.** "Room" is how long you'd last after the input if you did nothing else except press the orbs you pass (at any timing, including a fresh press on a black orb right after a yellow one). If waiting a few ticks gives you much more room than the time spent waiting, it waits. "Much more" means more than the **Reaction Time** setting.
2. **You can still be saved after it.** Some follow-up input at least Reaction Time later, or a press on an orb at any point in its timing, keeps you alive.

**Orbs are different**: a press that uses an orb can't be taken back, so it only goes through on the orb's best timing. An early click on an orb that needs a late hit waits for the late timing, and a click on an orb you should skip waits for the next orb if that's within the window.

If no tick in the window is clear, it uses the tick that survives longest.

**Spamming and ship**: when you're spamming (your last few presses and releases came fast), and in ship by default, you're correcting all the time, so the mod stays out of the way. Releases go through right away and are never held longer than you, and a press only waits if it would kill you before you could react.

- **Early click into a tight gap**: clicking now would put you into the wall a few ticks later, while the right tick threads the gap with lots of room, so it waits for that tick.
- **Open space**: waiting only buys room one tick at a time, so your click goes through right away. Spamming the wave isn't pushed to the edges.
- **Near spikes**: an input that would hit something before you could react waits until it's safe.
- **Let go early**: your hold is extended the same way.

## Game modes
The same timing applies to every mode, and each can be turned off on its own:
- **Wave**: both when you start holding and when you let go matter, so both are timed.
- **Ship**: by default only steps in near death: releases go straight through, presses wait only if they'd kill you before you could react.
- **Cube, ball, UFO, robot, spider, swing**: your input goes through right away unless it would kill you no matter what you did afterwards; only then does it wait for a tick that can survive. Letting go always goes through right away in cube, ball, UFO, spider and swing, so holding never adds an extra jump, flip or teleport.
- **Robot**: the release can also wait, which picks a jump height that survives, but only if letting go now would kill you no matter what.
- **Orbs and pads**: covered in every mode; a press that would use an orb into spikes waits until it's safe, and an orb you could still press to escape counts as a way out.
- **Dual mode**: when one button moves both players, it keeps both alive. Platformer levels are left alone.

It never cuts your hold short, never makes up a press you didn't make, and can only move inputs later, never earlier.

## Settings
- **Enabled** and **Toggle Hotkey** (default **F8**). The hotkey shows "PIB", Enabled/Disabled and the buffer window in frames and milliseconds in the top-left corner.
- **Buffer Window**: 1–240 (default 16). How early an input may be. 1 physics tick ≈ 4.17 ms, so 240 ticks = 1 second.
- **Window Unit**: physics ticks (240 per second, the same on every PC) or rendered frames (depends on your FPS).
- **Fast Look-ahead**: on by default. Saves the hidden player every tick and merges identical paths, so the mod looks much further ahead for the same lag. Turn off to use the v1.6 look-ahead.
- **Max Look-ahead Time**: 1–50 ms (default 4). The most time the mod may spend per press or release, and per frame while a cube-like input is held back. Running out never holds back an input that works right away.
- **Survival Check**: 30–480 ticks (default 120). How far past each candidate tick it checks for death; needs about 100 to see the landing of a cube jump.
- **Reaction Time**: 1–120 ticks (default 16 ≈ 67 ms). How much extra room makes waiting worth it, and how soon after an input you're expected to act again. Higher waits more often (safer in tight gaps); lower lets clicks through sooner (fast wave spam).
- **Spam Detection** (on by default) and **Spam Speed** (default 110 ms): you count as spamming when your last 4 presses/releases averaged less than Spam Speed apart.
- **Ship Timing**: "Only near death" (default) or "Full timing".
- **Game Modes**: turn the mod on or off for cube, ship, ball, UFO, wave, robot, spider and swing separately.
- **Debug Log**: writes each delayed press or release to the Geode log.

## Limits
- The hidden player stops looking ahead at portals, coins and triggers, so it can't see past them.
- A bigger buffer window or survival check costs more CPU on each press and release. Max Look-ahead Time caps it, at the cost of less help in busy levels.
