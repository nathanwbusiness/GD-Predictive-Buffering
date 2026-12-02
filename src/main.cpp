// Predictive Input Buffering
// ---------------------------------------------------------------------------
// The rule: every physics tick while you hold jump, a hidden copy of your
// player is run ahead through the game's own movement and collision code with
// "hold for this one tick, then let go". If that dies within the lookahead,
// and doing the same thing one tick later would live longer, the game does not
// see your button on this tick. This stops you jumping too early and holding
// too long.
//
// The mod never presses for you: the game only ever sees the button down on
// ticks where you are really holding it.
//
// Hook overview (GD 2.2091, Geode v6.1.0):
//   GJBaseGameLayer::handleButton          real jump input
//   GJBaseGameLayer::processCommands       once per physics tick; decides whether the
//                                          game sees the button on this tick
//   GJBaseGameLayer::collisionCheckObjects filters objects the hidden player may touch
//   EnhancedGameObject activation hooks    orbs/pads the hidden player uses stay unused
//   PlayLayer::destroyPlayer               the hidden player "dies" here instead
//   PlayerObject::update                   records the physics step size the game uses
//   PlayLayer::resetLevel / onQuit         clears state
// ---------------------------------------------------------------------------

#include <Geode/Geode.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/modify/PlayerObject.hpp>
#include <Geode/modify/EnhancedGameObject.hpp>

#include <climits>
#include <cmath>

using namespace geode::prelude;

namespace {
    constexpr int kJumpButton = 1;     // PlayerButton::Jump (2/3 are platformer left/right)
    constexpr int kSurvived = INT_MAX; // "lived through the whole lookahead"

    struct PlayerBuffer {
        bool realHeld = false;     // the player's real jump button state
        bool gdHeld = false;       // the jump state the game has been told about
        int lastDecision = -1;     // for debug logging: 1 allow, 0 block
    };

    PlayerBuffer g_buf[2];
    GJBaseGameLayer* g_layer = nullptr;
    bool g_injecting = false; // true while we forward input from our own hooks

    // ---- settings (read live so changes apply immediately) ------------------
    template <class T> T setting(char const* key) { return Mod::get()->getSettingValue<T>(key); }

    bool enabled()         { return setting<bool>("enabled"); }
    int  lookaheadFrames() { return static_cast<int>(setting<int64_t>("lookahead-frames")); }
    bool countRendered()   { return setting<std::string>("frame-unit") == "Rendered frames"; }
    bool debugLog()        { return setting<bool>("debug-log"); }

    // The lookahead converted to physics ticks (240 per second).
    int lookaheadTicks() {
        int frames = lookaheadFrames();
        if (!countRendered()) return frames;
        double interval = CCDirector::get()->getAnimationInterval();
        return std::max(1, static_cast<int>(std::lround(frames * interval * 240.0)));
    }

    void clearDecisions() {
        for (auto& b : g_buf) b.lastDecision = -1;
    }

    // ---- game modes ---------------------------------------------------------
    char const* modeKey(PlayerObject* p) {
        if (p->m_isShip)   return "mode-ship";
        if (p->m_isBird)   return "mode-ufo";
        if (p->m_isBall)   return "mode-ball";
        if (p->m_isDart)   return "mode-wave";
        if (p->m_isRobot)  return "mode-robot";
        if (p->m_isSpider) return "mode-spider";
        if (p->m_isSwing)  return "mode-swing";
        return "mode-cube";
    }

    bool applies(PlayerObject* p) {
        return enabled() && p && !p->m_isDead && !p->m_isPlatformer && setting<bool>(modeKey(p));
    }
}

// ---- hidden player simulation -------------------------------------------------
namespace sim {
    PlayerObject* player = nullptr;
    CCLayer* holder = nullptr;      // parent for the hidden player; never on screen
    GJBaseGameLayer* owner = nullptr;
    bool running = false;
    bool died = false;
    bool unknown = false;           // touched something we don't simulate (portal, coin...)
    float stepDt = 0.25f;           // overwritten with the game's real step size
    int stepsUsed = 0;

    // Orbs/pads the hidden player used. They are tracked here instead of on
    // the objects, so the real player can still use them.
    PlayerObject* source = nullptr; // the real player being simulated
    std::vector<GameObject*> used;

    void destroy() {
        if (player) { player->removeFromParent(); player->release(); }
        if (holder) holder->release();
        player = nullptr; holder = nullptr; owner = nullptr;
        running = false;
    }

    bool ensure(GJBaseGameLayer* gl) {
        if (player && owner == gl) return true;
        destroy();
        holder = CCLayer::create();
        holder->retain();
        player = PlayerObject::create(1, 1, gl, holder, true);
        if (!player) { holder->release(); holder = nullptr; return false; }
        player->retain();
        holder->addChild(player);
        player->setVisible(false);
        owner = gl;
        return true;
    }

    bool isSim(PlayerObject* p) { return running && p && p == player; }
    bool wasUsed(GameObject* o) {
        return std::find(used.begin(), used.end(), o) != used.end();
    }

    void copyState(PlayerObject* real) {
        player->copyAttributes(real);
        player->m_isDead = false;
        player->setPosition(real->getPosition());
        player->m_position = real->m_position;
        player->m_yVelocity = real->m_yVelocity;
        player->m_isOnGround = real->m_isOnGround;
        player->m_isUpsideDown = real->m_isUpsideDown;
        player->m_vehicleSize = real->m_vehicleSize;
        player->m_playerSpeed = real->m_playerSpeed;
        player->m_isShip = real->m_isShip;
        player->m_isBird = real->m_isBird;
        player->m_isBall = real->m_isBall;
        player->m_isDart = real->m_isDart;
        player->m_isRobot = real->m_isRobot;
        player->m_isSpider = real->m_isSpider;
        player->m_isSwing = real->m_isSwing;
        player->m_isPlatformer = real->m_isPlatformer;
    }

    struct Plan {
        bool startHeld;     // button state the game currently sees
        int pressAt;        // the one tick the button is held (released otherwise)
    };

    // Ticks survived (0 = dies on the first tick), or kSurvived.
    int run(GJBaseGameLayer* gl, PlayerObject* real, Plan const& plan, int horizon) {
        if (!real || !ensure(gl)) return kSurvived;
        copyState(real);

        running = true; died = false; unknown = false;
        source = real;
        used.clear();

        bool held = false;
        if (plan.startHeld) { player->pushButton(PlayerButton::Jump); held = true; }
        if (player->m_touchingRings) {
            player->m_touchingRings->removeAllObjects();
            if (real->m_touchingRings) player->m_touchingRings->addObjectsFromArray(real->m_touchingRings);
        }

        int result = kSurvived;
        for (int t = 0; t < horizon; ++t) {
            bool want = t == plan.pressAt;
            if (want != held) {
                if (want) player->pushButton(PlayerButton::Jump);
                else player->releaseButton(PlayerButton::Jump);
                held = want;
            }
            player->update(stepDt);
            gl->checkCollisions(player, stepDt, false);
            ++stepsUsed;
            if (died) { result = t; break; }
            if (unknown) break; // can't see past this: count it as surviving
        }
        if (held) player->releaseButton(PlayerButton::Jump);

        used.clear();
        source = nullptr;
        running = false;
        return result;
    }

    enum class Kind { Ignore, Keep, Stop };

    Kind classify(GameObject* o) {
        switch (o->m_objectType) {
            case GameObjectType::Solid:
            case GameObjectType::Hazard:
            case GameObjectType::AnimatedHazard:
            case GameObjectType::Slope:
            case GameObjectType::Breakable:
                return Kind::Keep;

            case GameObjectType::YellowJumpPad:
            case GameObjectType::PinkJumpPad:
            case GameObjectType::GravityPad:
            case GameObjectType::RedJumpPad:
            case GameObjectType::SpiderPad:
            case GameObjectType::YellowJumpRing:
            case GameObjectType::PinkJumpRing:
            case GameObjectType::GravityRing:
            case GameObjectType::GreenRing:
            case GameObjectType::DropRing:
            case GameObjectType::RedJumpRing:
            case GameObjectType::CustomRing:
            case GameObjectType::DashRing:
            case GameObjectType::GravityDashRing:
            case GameObjectType::SpiderOrb:
                return Kind::Keep;

            case GameObjectType::InverseGravityPortal:
            case GameObjectType::NormalGravityPortal:
            case GameObjectType::GravityTogglePortal:
            case GameObjectType::ShipPortal:
            case GameObjectType::CubePortal:
            case GameObjectType::BallPortal:
            case GameObjectType::UfoPortal:
            case GameObjectType::WavePortal:
            case GameObjectType::RobotPortal:
            case GameObjectType::SpiderPortal:
            case GameObjectType::SwingPortal:
            case GameObjectType::InverseMirrorPortal:
            case GameObjectType::NormalMirrorPortal:
            case GameObjectType::RegularSizePortal:
            case GameObjectType::MiniSizePortal:
            case GameObjectType::DualPortal:
            case GameObjectType::SoloPortal:
            case GameObjectType::TeleportPortal:
            case GameObjectType::TeleportOrb:
            case GameObjectType::SecretCoin:
            case GameObjectType::UserCoin:
            case GameObjectType::Collectible:
                return Kind::Stop;

            default:
                return Kind::Ignore;
        }
    }
}

namespace {
    std::string fmtSurv(int s) { return s == kSurvived ? std::string("all") : std::to_string(s); }

    // How many later ticks the rule compares against before letting a press
    // through (12 ticks = 50 ms).
    constexpr int kMaxDelay = 12;

    // The core rule. While the button is down, the game sees it on this tick
    // unless "hold this tick, then let go" dies within the lookahead AND doing
    // the same thing a few ticks later (up to kMaxDelay) would live longer.
    //
    // Comparing only against the very next tick let a jump through one tick
    // early when jumping now and one tick later both hit the same spike at
    // the same moment, even though two ticks later would clear it.
    bool allowHold(GJBaseGameLayer* gl, PlayerObject* p, PlayerBuffer& b) {
        int horizon = lookaheadTicks();
        sim::stepsUsed = 0;
        int now = sim::run(gl, p, {b.gdHeld, 0}, horizon);
        bool allow = true;
        int better = -1, betterAt = -1;
        if (now != kSurvived) {
            for (int d = 1; d <= kMaxDelay; ++d) {
                int later = sim::run(gl, p, {b.gdHeld, d}, horizon);
                if (later < d) break;           // dies while waiting: later ticks can't help
                if (later > now) { allow = false; better = later; betterAt = d; break; }
            }
        }
        if (debugLog() && b.lastDecision != (allow ? 1 : 0)) {
            if (allow) {
                log::info("PIB: allow (hold now then let go: dies at {})", fmtSurv(now));
            } else {
                log::info("PIB: block (hold now then let go: dies at {}; {} tick(s) later: {})",
                    fmtSurv(now), betterAt, fmtSurv(better));
            }
        }
        b.lastDecision = allow ? 1 : 0;
        return allow;
    }
}

// ---- orbs/pads used by the hidden player don't count for the real one ---------
#define PIB_ACTIVATION_HOOKS(Class)                                              \
    void activatedByPlayer(PlayerObject* p) {                                    \
        if (sim::isSim(p)) {                                                     \
            if (!sim::wasUsed(this)) sim::used.push_back(this);                  \
            return;                                                              \
        }                                                                        \
        Class::activatedByPlayer(p);                                             \
    }                                                                            \
    bool hasBeenActivatedByPlayer(PlayerObject* p) {                             \
        if (sim::isSim(p)) {                                                     \
            return sim::wasUsed(this) ||                                         \
                (sim::source && Class::hasBeenActivatedByPlayer(sim::source));   \
        }                                                                        \
        return Class::hasBeenActivatedByPlayer(p);                               \
    }

// EnhancedGameObject is the base of orbs and pads (RingObject/EffectGameObject)
// and holds their per-player "used" state.
class $modify(PIBEnhancedObject, EnhancedGameObject) { PIB_ACTIVATION_HOOKS(EnhancedGameObject) };

class $modify(PIBGameLayer, GJBaseGameLayer) {
    PlayerObject* playerFor(int idx) {
        return idx == 0 ? m_player1 : m_player2;
    }

    void setGame(bool down, int idx) {
        g_injecting = true;
        GJBaseGameLayer::handleButton(down, kJumpButton, idx == 0);
        g_injecting = false;
        g_buf[idx].gdHeld = down;
    }

    void syncLayer() {
        if (g_layer != this) {
            for (auto& b : g_buf) b = PlayerBuffer{};
            sim::destroy();
            g_layer = this;
        }
    }

    // ---- 1. real input -------------------------------------------------------
    void handleButton(bool down, int button, bool isPlayer1) {
        if (g_injecting || button != kJumpButton) {
            return GJBaseGameLayer::handleButton(down, button, isPlayer1);
        }
        syncLayer();

        // Outside dual mode, only player 1 exists, so treat all input as P1's.
        int idx = (isPlayer1 || !m_gameState.m_isDualMode) ? 0 : 1;
        auto& b = g_buf[idx];
        auto* p = playerFor(idx);
        b.realHeld = down;

        if (down && applies(p) && !b.gdHeld && !allowHold(this, p, b)) {
            return; // the game doesn't see this press on this tick
        }
        if (down != b.gdHeld) setGame(down, idx);
    }

    // ---- 2. the hidden player only touches what we can simulate --------------
    void collisionCheckObjects(PlayerObject* player, std::vector<GameObject*>* objects, int count, float dt) {
        if (!sim::running || player != sim::player || !objects) {
            return GJBaseGameLayer::collisionCheckObjects(player, objects, count, dt);
        }
        std::vector<GameObject*> keep;
        auto rect = player->getObjectRect();
        int n = std::min<int>(count, static_cast<int>(objects->size()));
        for (int i = 0; i < n; ++i) {
            auto* o = (*objects)[i];
            if (!o) continue;
            switch (sim::classify(o)) {
                case sim::Kind::Keep: keep.push_back(o); break;
                case sim::Kind::Stop:
                    if (rect.intersectsRect(o->getObjectRect())) sim::unknown = true;
                    break;
                case sim::Kind::Ignore: break;
            }
        }
        GJBaseGameLayer::collisionCheckObjects(player, &keep, static_cast<int>(keep.size()), dt);
    }

    // ---- 3. once per physics tick: does the game see the button? -----------
    void processCommands(float dt, bool isHalfTick, bool isLastTick) {
        syncLayer();
        for (int idx = 0; idx < 2; ++idx) {
            auto& b = g_buf[idx];
            auto* p = playerFor(idx);
            bool want = b.realHeld;
            if (want && applies(p)) want = allowHold(this, p, b);
            if (want != b.gdHeld) setGame(want, idx);
        }
        GJBaseGameLayer::processCommands(dt, isHalfTick, isLastTick);
    }
};

class $modify(PIBPlayer, PlayerObject) {
    void update(float dt) {
        // Learn the step size the game really uses, for the hidden player.
        if (!sim::running && this != sim::player && dt > 0.f && m_gameLayer && this == m_gameLayer->m_player1) {
            if (debugLog() && std::fabs(dt - sim::stepDt) > 1e-6f) {
                log::info("PIB: physics step size {:.6f}", dt);
            }
            sim::stepDt = dt;
        }
        PlayerObject::update(dt);
    }
};

class $modify(PIBPlayLayer, PlayLayer) {
    void destroyPlayer(PlayerObject* player, GameObject* object) {
        if (sim::running && player == sim::player) {
            sim::died = true;
            return;
        }
        PlayLayer::destroyPlayer(player, object);
    }

    void resetLevel() {
        clearDecisions();
        PlayLayer::resetLevel();
    }

    void onQuit() {
        for (auto& b : g_buf) b = PlayerBuffer{};
        sim::destroy();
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

        int frames = lookaheadFrames();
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
        clearDecisions();

        if (Mod::get()->getSettingValue<bool>("toggle-notification")) {
            showToggleOverlay(now);
        }
        return true; // consume the key
    });
}
