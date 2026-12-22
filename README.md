# Predictive Input Buffering

A [Geode](https://geode-sdk.org) mod for **Geometry Dash 2.2091 (Windows)** that keeps you in control: a hidden copy of your player runs ahead, and the mod only steps in when an input would get you killed or was clearly early.

See [about.md](about.md) for what it does from a player's point of view.

## Build with GitHub Actions (recommended)
1. Create a GitHub repo and push this folder to it.
2. The **Build Geode Mod** workflow (`.github/workflows/build.yml`) runs on every push.
3. Open the run under **Actions** and download the **Build Output** artifact. It contains `nathan.predictive-input-buffer.geode` for Windows.
4. Copy that file into your Geode mods folder and restart the game:
   `Geometry Dash/geode/mods/`

## Build locally
Visual Studio 2022 (C++ workload), CMake 3.21 or newer and the [Geode CLI](https://docs.geode-sdk.org/getting-started/geode-cli).
```sh
geode sdk install
geode sdk install-binaries
geode build
```

## How the code works (`src/main.cpp`)
| Hook | Runs | Purpose |
|---|---|---|
| `GJBaseGameLayer::handleButton` | on every input | Records the real button; picks the tick the press/release reaches the game |
| `GJBaseGameLayer::processCommands` | each physics tick (240/s) | Sends held-back presses/releases when their tick comes |
| `GJBaseGameLayer::collisionCheckObjects` | during lookahead | Lets the hidden player touch only blocks, hazards, orbs and pads; portals/coins end the lookahead |
| `EnhancedGameObject::activatedByPlayer` / `hasBeenActivatedByPlayer` | during lookahead | Orbs/pads used by the hidden player stay unused for the real one |
| `EnhancedGameObject::powerOnObject` / `powerOffObject`, `RingObject::powerOnObject` / `spawnCircle`, `PlayerObject::spawnCircle` / `playSpiderDashEffect` / `playBumpEffect` / `spawnPortalCircle` / `spawnScaleCircle` / `spawnDualCircle` | during lookahead | The hidden player's touches and moves don't draw effects in the level |
| `PlayLayer::destroyPlayer` | on death | The hidden player's death is recorded instead of killing you |
| `LevelEditorLayer::playerTookDamage` / `onStopPlaytest` | editor playtests | The hidden player's hazard hit counts as its death; stopping the playtest clears state |
| `PlayerObject::update` | each tick | Records the physics step size for the hidden player |

The rules are described in `src/main.cpp`: `pickWave` (wave), `decideCube` (presses everywhere else), `decideRelease` (letting go in ship and robot) and `decideDashRelease`. `src/sim.hpp` runs the hidden player: it is saved with `PlayerObject::saveToCheckpoint` on every simulated tick and restored with `loadFromCheckpoint`, and paths that reach the same state (tick, position, speed, mode, button, orbs used) are searched once.

## Offline tests
`tests/play.cpp` compiles the real `src/main.cpp` against a small stand-in for GD (`tests/stub`) and plays made-up wave, cube and ship levels with a made-up player who clicks a bit off and reacts late. It prints how often the player gets through with the mod off and on, and how much the mod stepped in.
```sh
g++ -O2 -std=c++23 -fno-access-control -DPIB_OFFLINE -Itests/stub -Isrc tests/play.cpp -o play
./play 100 24        # 100 attempts per level, Buffer Window 24
```
It is for comparing rules with each other.

`tests/check.cpp` tests whether the mod does the right thing: every mode, portal, orb, pad, dash orb and slope, taps, holds, spam, respawns and running out of look-ahead time. What is right comes from the game and the design rules, not from the mod. Whoever writes the mod's code does not change these tests.
```sh
g++ -O2 -w -std=c++23 -fno-access-control -DPIB_OFFLINE -Itests/stub -Isrc tests/check.cpp -o check
./check                                    # all of them, about 8 minutes
./check "ship: " -v                        # the ones with that in their name, every failure printed
./check "ball: teleport" -log "press 94"   # what the mod notes in those runs
```
The stand-in's physics was decoded from GD 2.2091 and compared with 13,703 logged moves. Collisions and spider jumps have not been compared with the real game, and moving objects are not tested.

## Notes and limitations
- The mod changes when your inputs reach the game. Treat it as a practice and learning tool, and turn it off for runs you plan to submit or show as legit.
