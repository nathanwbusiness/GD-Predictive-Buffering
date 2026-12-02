# Predictive Input Buffering

A [Geode](https://geode-sdk.org) mod for **Geometry Dash 2.2091 (Windows and macOS)** that keeps you in control: a hidden copy of your player runs ahead, and the mod only steps in when an input would get you killed or was clearly early.

See [about.md](about.md) for what it does from a player's point of view.

## Build with GitHub Actions (recommended)
1. Create a GitHub repo and push this folder to it.
2. The **Build Geode Mod** workflow (`.github/workflows/build.yml`) runs on every push.
3. Open the run under **Actions** and download the **Build Output** artifact. It contains one combined `nathan.predictive-input-buffer.geode` that works on both Windows and macOS (Intel and Apple Silicon).
4. Copy that file into your Geode mods folder and restart the game:
   - Windows: `Geometry Dash/geode/mods/`
   - macOS: `~/Library/Application Support/GeometryDash/geode/mods/`

## Build locally
Windows: Visual Studio 2022 (C++ workload). macOS: Xcode command-line tools. Both need CMake 3.21 or newer and the [Geode CLI](https://docs.geode-sdk.org/getting-started/geode-cli).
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

The rule: when the button changes, every tick in the buffer window is simulated with the change sent on that tick (and kept) to measure the room it leaves. The change is sent on the earliest tick where no later tick gives more than `(ticks waited + Reaction Time)` extra room and a follow-up search (another input at least Reaction Time later, or a press on any orb-contact tick) survives the whole survival check. Sending now is always checked first: a later tick is only used if it is proven to survive too, and if no tick qualifies the change is sent now (unless sending now is sure to kill you; then the longest-surviving tick is used). This is the wave rule (and ship/spam with the room comparison skipped).

Cube, ball, UFO, robot, spider and swing only check "now": a tap, then holding, then follow-up inputs on any later tick. If none survives, the change is checked again on each following tick and sent once one survives, once waiting stops helping (you'd die sooner than before), or when the buffer window ends. These re-checks share Max Look-ahead Time per frame.

With Fast Look-ahead on (the default), the hidden player is saved with `PlayerObject::saveToCheckpoint` on every simulated tick and restored with `loadFromCheckpoint`, so candidates and follow-ups start from their own tick. Each state (tick, position, y velocity, mode, ground/buffer flags, button, orbs used) is hashed; a path that reaches a state already searched reuses its result instead of simulating on. Follow-ups that die no later are dropped, the rest are searched best first with backtracking until one survives or time runs out. Debug Log replays each fast result without snapshots and warns on a mismatch.

## Notes and limitations
- On Mac keyboards F8 is a media key by default, so press **fn+F8**, or rebind the hotkey in the mod settings.
- **Not compiled or tested in-game yet.** Function signatures were checked against the Geode v6.1.0 headers and the 2.2091 bindings, but run the CI build and test on a few levels first.
- The mod changes when your inputs reach the game. Treat it as a practice and learning tool, and turn it off for runs you plan to submit or show as legit.
