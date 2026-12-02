// Predictive Input Buffering
// ---------------------------------------------------------------------------
// The problem: in Geometry Dash a jump press only does something if the player
// can act at that exact moment (standing on the ground, or touching an orb).
// Press a few milliseconds early, release before you land or reach the orb, and
// the press does nothing.
//
// The fix: when a jump press arrives while the player *can't* act, remember it.
// Every step, check again. If the player becomes able to act within the buffer
// window, and you've already let go of the button, replay the press for one
// physics tick (press now, release next tick).
//
// If you're still holding the button when you land, nothing is replayed,
// because GD already handles held jumps itself.
//
// Hook overview (GD 2.2091, Geode v6.1.0):
//   GJBaseGameLayer::handleButton    all jump input enters here; we spot early presses
//   GJBaseGameLayer::checkCollisions afterwards, ground and orb contact are up to date;
//                                    we record "can this player act?"
//   GJBaseGameLayer::processCommands runs once per physics tick, before queued inputs
//                                    are handled; we age the buffer and replay presses
//   GJBaseGameLayer::update          runs once per rendered frame; ages the buffer when
//                                    the unit is "Rendered frames"
//   PlayLayer::resetLevel            clears the buffer on death or restart
// ---------------------------------------------------------------------------

#include <Geode/Geode.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>
#include <Geode/modify/PlayLayer.hpp>

using namespace geode::prelude;

namespace {
    constexpr int kJumpButton = 1; // PlayerButton::Jump (2/3 are platformer left/right)

    struct PlayerBuffer {
        bool pending = false;      // an early press is waiting to be replayed
        int age = 0;               // how long it has waited, in the chosen unit
        bool realHeld = false;     // the player's real jump button state
        bool injectedDown = false; // we replayed a press; release it next tick
        bool canAct = false;       // snapshot taken after the last collision check
        bool onGround = false;
        bool onOrb = false;
    };

    PlayerBuffer g_buf[2];
    GJBaseGameLayer* g_layer = nullptr;
    bool g_injecting = false; // true while we send our own fake input

    // ---- settings (read live so changes apply immediately) ------------------
    bool enabled()        { return Mod::get()->getSettingValue<bool>("enabled"); }
    int  windowSize()     { return static_cast<int>(Mod::get()->getSettingValue<int64_t>("buffer-frames")); }
    bool countRendered()  { return Mod::get()->getSettingValue<std::string>("frame-unit") == "Rendered frames"; }
    bool bufferGround()   { return Mod::get()->getSettingValue<bool>("buffer-ground"); }
    bool bufferOrbs()     { return Mod::get()->getSettingValue<bool>("buffer-orbs"); }

    void clearAll() {
        for (auto& b : g_buf) b = PlayerBuffer{};
    }

    // Modes where a press always does something right away, so no buffering
    // is needed: ship, UFO, wave and swing (PlayerObject::isFlying in GD).
    bool alwaysActs(PlayerObject* p) {
        return p->m_isShip || p->m_isBird || p->m_isDart || p->m_isSwing;
    }

    bool touchingOrb(PlayerObject* p) {
        return p->m_touchingRings && p->m_touchingRings->count() > 0;
    }

    // Would a press right now do something?
    bool canActNow(PlayerObject* p, PlayerBuffer const& b) {
        if (!p || p->m_isDead) return false;
        if (alwaysActs(p)) return true;
        return b.onGround || b.onOrb;
    }

    // Should a press made right now be buffered for this player?
    bool worthBuffering(PlayerObject* p, PlayerBuffer const& b) {
        if (!p || p->m_isDead || alwaysActs(p)) return false;
        if (canActNow(p, b)) return false;            // press works already
        return bufferGround() || bufferOrbs();        // at least one target enabled
    }

    // Does the current contact count as a valid moment to replay?
    bool validReplayMoment(PlayerBuffer const& b) {
        return (b.onGround && bufferGround()) || (b.onOrb && bufferOrbs());
    }
}

class $modify(PIBGameLayer, GJBaseGameLayer) {
    PlayerObject* playerFor(int idx) {
        return idx == 0 ? m_player1 : m_player2;
    }

    void sendFake(bool down, int idx) {
        g_injecting = true;
        GJBaseGameLayer::handleButton(down, kJumpButton, idx == 0);
        g_injecting = false;
    }

    // ---- 1. catch real input ------------------------------------------------
    void handleButton(bool down, int button, bool isPlayer1) {
        if (g_injecting || button != kJumpButton) {
            return GJBaseGameLayer::handleButton(down, button, isPlayer1);
        }
        if (g_layer != this) { clearAll(); g_layer = this; }

        // Outside dual mode, only player 1 exists, so treat all input as P1's.
        int idx = (isPlayer1 || !m_gameState.m_isDualMode) ? 0 : 1;
        auto& b = g_buf[idx];
        b.realHeld = down;

        if (down) {
            // A real press replaces any older buffered one.
            b.pending = enabled() && worthBuffering(playerFor(idx), b);
            b.age = 0;
        }
        GJBaseGameLayer::handleButton(down, button, isPlayer1);
    }

    // ---- 2. after collisions, record whether the player can act -------------
    int checkCollisions(PlayerObject* player, float dt, bool ignoreDamage) {
        int ret = GJBaseGameLayer::checkCollisions(player, dt, ignoreDamage);
        int idx = player == m_player1 ? 0 : (player == m_player2 ? 1 : -1);
        if (idx >= 0) {
            auto& b = g_buf[idx];
            b.onGround = player->m_isOnGround;
            b.onOrb = touchingOrb(player);
            b.canAct = canActNow(player, b);
        }
        return ret;
    }

    // ---- 3. once per physics tick: age the buffer and replay presses --------
    void processCommands(float dt, bool isHalfTick, bool isLastTick) {
        if (g_layer != this) { clearAll(); g_layer = this; }
        bool rendered = countRendered();
        int window = windowSize();

        for (int idx = 0; idx < 2; ++idx) {
            auto& b = g_buf[idx];
            auto* p = playerFor(idx);

            // Release last tick's replayed press, unless the real button
            // has been pressed since (then the player is holding it).
            if (b.injectedDown) {
                b.injectedDown = false;
                if (!b.realHeld) sendFake(false, idx);
            }

            if (!b.pending) continue;
            if (!enabled() || !p || p->m_isDead) { b.pending = false; continue; }

            if (!rendered) ++b.age;
            if (b.age > window) { b.pending = false; continue; }

            // Switched to ship/UFO/wave/swing: presses act instantly, so drop it.
            if (alwaysActs(p)) { b.pending = false; continue; }

            // Wait for contact the user enabled (e.g. if orb buffering is off,
            // touching an orb keeps the press waiting for the landing).
            if (validReplayMoment(b)) {
                b.pending = false;
                // Still holding: GD handles held jumps itself, don't double it.
                if (b.realHeld) continue;
                // Replay: press now, processed by the original call below;
                // release at the start of next tick.
                sendFake(true, idx);
                b.injectedDown = true;
                log::debug("PIB: replayed buffered press for P{} after {} {}",
                    idx + 1, b.age, rendered ? "frame(s)" : "tick(s)");
            }
        }

        GJBaseGameLayer::processCommands(dt, isHalfTick, isLastTick);
    }

    // ---- 4. once per rendered frame (used when unit = Rendered frames) ------
    void update(float dt) {
        if (countRendered()) {
            for (auto& b : g_buf) if (b.pending) ++b.age;
        }
        GJBaseGameLayer::update(dt);
    }
};

class $modify(PIBPlayLayer, PlayLayer) {
    void resetLevel() {
        clearAll();
        PlayLayer::resetLevel();
    }

    void onQuit() {
        clearAll();
        g_layer = nullptr;
        PlayLayer::onQuit();
    }
};

// ---- toggle overlay ---------------------------------------------------------
// Short top-left text, e.g. "PIB: Enabled | 6 ticks (25.0 ms)".
// Physics ticks are GD's fixed 240 Hz simulation steps, so 1 tick = 4.17 ms.
// Rendered frames depend on the FPS cap, so they use the game's frame interval.
namespace {
    constexpr int kOverlayTag = 0x50494200; // "PIB"
    constexpr double kTickMs = 1000.0 / 240.0;

    void showToggleOverlay(bool on) {
        auto* scene = CCDirector::get()->getRunningScene();
        if (!scene) return;
        if (auto* old = scene->getChildByTag(kOverlayTag)) old->removeFromParent();

        int frames = windowSize();
        bool rendered = countRendered();
        double perFrameMs = rendered
            ? CCDirector::get()->getAnimationInterval() * 1000.0
            : kTickMs;
        double ms = frames * perFrameMs;

        auto text = fmt::format("PIB: {} | {} {} ({}{:.1f} ms)",
            on ? "Enabled" : "Disabled",
            frames,
            rendered ? (frames == 1 ? "frame" : "frames") : (frames == 1 ? "tick" : "ticks"),
            rendered ? "~" : "",
            ms);

        auto* label = CCLabelBMFont::create(text.c_str(), "bigFont.fnt");
        label->setScale(0.45f);
        label->setAnchorPoint({0.f, 1.f});
        auto win = CCDirector::get()->getWinSize();
        label->setPosition({6.f, win.height - 6.f});
        label->setColor(on ? ccColor3B{120, 255, 120} : ccColor3B{255, 110, 110});
        label->setTag(kOverlayTag);
        label->setZOrder(10000);
        scene->addChild(label);

        label->runAction(CCSequence::create(
            CCDelayTime::create(1.2f),
            CCFadeOut::create(0.4f),
            CCRemoveSelf::create(),
            nullptr
        ));
    }
}

// ---- hotkey -----------------------------------------------------------------
$on_mod(Loaded) {
    listenForKeybindSettingPresses("toggle-key", [](Keybind const&, bool down, bool repeat, double) {
        if (!down || repeat) return false;
        if (!PlayLayer::get()) return false; // only toggle while in a level

        bool now = !enabled();
        Mod::get()->setSettingValue<bool>("enabled", now);
        if (!now) clearAll();

        if (Mod::get()->getSettingValue<bool>("toggle-notification")) {
            showToggleOverlay(now);
        }
        return true; // consume the key
    });
}
