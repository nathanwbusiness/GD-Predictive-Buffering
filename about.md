# Predictive Input Buffering

You stay in control. The mod runs a hidden copy of your player ahead through the game's own physics and only steps in when an input would get you killed or was clearly early.

## Cube, ball, UFO, spider, swing
A press goes straight through if you can still be saved after it, by a later click at any timing or an orb you can hit. If you can't, the press is held until the first tick where you can be. If no tick in the **Buffer Window** works, it goes through as normal.

If you let go before a held press was sent, it still lands as a tap on that tick. Releases always go straight through, so the mod never holds longer than you.

**Orbs:** a click a little before an orb waits until you reach the orb. If you keep holding, nothing changes. If it was a quick tap, it still hits the orb instead of being lost on the way.

## Wave
Your click goes through when you make it, unless moving it makes your *next* click easier:

- **Hardly any next click could save you**: it waits for the first tick that leaves you enough time for the next one.
- **You're a few ticks early for a gap**: it waits until the click gets past the edge it would hit now.
- **Anything else is yours.** Spamming, open space, curves and gentle slopes go through as you play them. If you have a steady rhythm and the click lasts past your next one, the mod leaves it alone.

Presses and releases follow the same rules.

## Robot and ship
Presses work like cube. A release waits only if letting go now would kill you, and in robot also if you're a few ticks early for a tight gap.

## Dash orbs
Letting go of a dash waits if it would drop you into a crash right now. A press onto a dash orb works like cube.

The mod never presses or lets go for you, unless you turn on Let Go for You, Wave Spam or Ship Straight Fly (all off by default). Otherwise it only moves an input you made, and only later.

## Settings
- **Enabled**, and **Toggle Hotkey** (F8) to switch it on or off during a level.
- **Buffer Window**: how far an input may be moved, in physics ticks (240 per second, the same on every PC). The time it covers is shown under the name. Default 16 ticks (about 67 ms), up to 120 ticks (half a second).
- **Let Go for You** (off by default): when you hold in wave and that would crash, the mod lets go on the last tick that still gets you away. Press again to go on.
- **Wave Spam** and **Ship Straight Fly** (off by default): while you spam in wave, or tap to keep the ship level, the mod takes over at the last moment when your own clicks would crash. It hands back on your next click and stops when you stop.
- **Longest Wave Wait** (8 ticks): how long a wave click or release waits at most. Higher saves very early clicks for one long hold, but spoils good clicks more often.
- **Shift Fast Spam** (off by default) and **Unsure Delay**.
- **Debug Graph**: dots along your upcoming path, one per tick in the window. Green: hold from there and you live. Orange: you live only with more clicks. Red: dead whatever you do. Yellow: the click changes nothing. The white ring is where the mod would send a click you make now.
- **Don't Touch**: the settled ones, closed at first. One of them is **Remember Your Clicks**: the mod uses where you clicked in earlier tries to tell an early click from a good one. It never copies a click.

The look-ahead goes through mode, gravity, size, speed and teleport portals. It stops at dual portals.

Platformer levels, and dual mode where one button moves both players, are left alone.
