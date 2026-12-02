# Predictive Input Buffering

A [Geode](https://geode-sdk.org) mod for **Geometry Dash 2.2091 (Windows and macOS)** that blocks the frames of your jump hold that would kill you, so you can't jump too early or hold too long. It never presses for you.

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
| `GJBaseGameLayer::handleButton` | on every input | Records the real button; a new press only reaches the game if the rule allows it |
| `GJBaseGameLayer::processCommands` | each physics tick (240/s) | While the button is held, runs the rule and tells the game pressed/released for this tick |
| `GJBaseGameLayer::collisionCheckObjects` | during lookahead | Lets the hidden player touch only blocks, hazards, orbs and pads; portals/coins end the lookahead |
| `EnhancedGameObject::activatedByPlayer` / `hasBeenActivatedByPlayer` | during lookahead | Orbs/pads used by the hidden player stay unused for the real one |
| `PlayLayer::destroyPlayer` | on death | The hidden player's death is recorded instead of killing you |
| `PlayerObject::update` | each tick | Records the physics step size for the hidden player |

The rule: the game sees the held button on this tick unless "hold this tick, then let go" dies within the lookahead **and** "let go this tick, hold the next, then let go" survives longer.

## Notes and limitations
- On Mac keyboards F8 is a media key by default, so press **fn+F8**, or rebind the hotkey in the mod settings.
- **Not compiled or tested in-game yet.** Function signatures were checked against the Geode v6.1.0 headers and the 2.2091 bindings, but run the CI build and test on a few levels first.
- The mod changes when your inputs reach the game. Treat it as a practice and learning tool, and turn it off for runs you plan to submit or show as legit.
