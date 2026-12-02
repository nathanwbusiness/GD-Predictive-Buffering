# Predictive Input Buffering

A [Geode](https://geode-sdk.org) mod for **Geometry Dash 2.2091 (Windows and macOS)** that remembers jump presses made a few frames too early and replays them as soon as they would work.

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
| `GJBaseGameLayer::handleButton` | on every input | If jump is pressed while the player can't act, mark it *pending* |
| `GJBaseGameLayer::checkCollisions` | each tick, per player | Record whether the player is now on the ground or touching an orb |
| `GJBaseGameLayer::processCommands` | each physics tick (240/s) | Age pending presses; when the player can act and the button is released, send a 1-tick press |
| `GJBaseGameLayer::collisionCheckObjects` | during lookahead | Lets the hidden player touch only blocks, hazards, orbs and pads; portals/coins end the lookahead |
| `PlayLayer::destroyPlayer` | on death | The hidden player's death is recorded instead of killing you |
| `PlayerObject::update` | each tick | Records the physics step size for the hidden player |
| `GJBaseGameLayer::update` | each rendered frame | Age pending presses when the unit is "Rendered frames" |
| `PlayLayer::resetLevel` / `onQuit` | on death, restart or exit | Clear the buffer |

Replayed presses go back through `handleButton` with a guard flag, so the game processes them exactly like real input.

## Notes and limitations
- On Mac keyboards F8 is a media key by default, so press **fn+F8**, or rebind the hotkey in the mod settings.
- **Not compiled or tested in-game yet.** Function signatures were checked against the Geode v6.1.0 headers and the 2.2091 bindings, but run the CI build and test on a few levels first.
- If you're holding jump when you land, the mod sends nothing: GD's built-in hold-to-jump handles it. If ball or spider hold behavior feels off, that's the place to adjust.
- Orb contact is read from `PlayerObject::m_touchingRings` right after collisions, so a replay fires one tick (about 4 ms) after contact begins.
- The mod inserts inputs you didn't press at that exact moment. Treat it as a practice and learning tool, and turn it off for runs you plan to submit or show as legit.
