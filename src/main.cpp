// Predictive Input Buffering
// ---------------------------------------------------------------------------
// Two features work together:
//
// 1. Early-press buffer (cube/ball/robot/spider + orbs)
//    A jump press made while the player can't act (mid-air, before an orb) is
//    remembered. If the player becomes able to act within the buffer window and
//    the button has already been released, the press is replayed for one tick.
//
// 2. Survival lookahead (every game mode)
//    When the jump button changes state, a hidden copy of the player is run
//    ahead through the game's own movement and collision code. If acting right
//    now would kill the player sooner than acting a little later, the input is
//    held back and released on the best tick inside the buffer window (latest,
//    middle or earliest of the safe ticks, per the settings). If acting at any
//    point in the window is worse than never acting (e.g. an orb that sends
//    you into spikes), the press is dropped.
//
// Hook overview (GD 2.2091, Geode v6.1.0):
//   GJBaseGameLayer::handleButton          all jump input enters here
//   GJBaseGameLayer::checkCollisions       ground/orb contact snapshot for real players
//   GJBaseGameLayer::collisionCheckObjects filters objects the hidden player may touch
//   GJBaseGameLayer::processCommands       once per physics tick; fires held-back
//                                          inputs and replays buffered presses
//   GJBaseGameLayer::update                once per rendered frame (rendered-frame unit)
//   PlayLayer::destroyPlayer               the hidden player "dies" here instead
//   PlayerObject::update                   records the physics step size the game uses
//   PlayLayer::resetLevel / onQuit         clears state
// ---------------------------------------------------------------------------

#include <Geode/Geode.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/modify/PlayerObject.hpp>
#include <Geode/modify/GameObject.hpp>
#include <Geode/modify/EffectGameObject.hpp>
#include <Geode/modify/RingObject.hpp>

#include <climits>
#include <cmath>

using namespace geode::prelude;

namespace {
    constexpr int kJumpButton = 1; // PlayerButton::Jump (2/3 are platformer left/right)
    constexpr int kNoSwitch = INT_MAX / 4;
    constexpr int kSurvived = INT_MAX;   // "lived through the whole lookahead"
    constexpr int kStepBudget = 40000;   // max simulated steps per decision

    struct PlayerBuffer {
        // early-press buffer
        bool pending = false;      // an early press is waiting to be replayed
        int age = 0;               // how long it has waited, in the chosen unit
        bool realHeld = false;     // the player's real jump button state
        bool gdHeld = false;       // the jump state the game has been told about
        bool injectedDown = false; // we sent a 1-tick press; release it next tick
        bool canAct = false;       // snapshot taken after the last collision check
        bool onGround = false;
        bool onOrb = false;
        // survival lookahead
        bool laPending = false;    // an input is being held back
        bool laTarget = false;     // true = press is waiting, false = release is waiting
        int laWait = 0;            // ticks left before it fires
        bool laTap = false;        // button was let go again while a press waited
    };

    PlayerBuffer g_buf[2];
    GJBaseGameLayer* g_layer = nullptr;
    bool g_injecting = false; // true while we send our own fake input

    // ---- settings (read live so changes apply immediately) ------------------
    template <class T> T setting(char const* key) { return Mod::get()->getSettingValue<T>(key); }

    bool enabled()         { return setting<bool>("enabled"); }
    int  windowSize()      { return static_cast<int>(setting<int64_t>("buffer-frames")); }
    bool countRendered()   { return setting<std::string>("frame-unit") == "Rendered frames"; }
    bool bufferGround()    { return setting<bool>("buffer-ground"); }
    bool bufferOrbs()      { return setting<bool>("buffer-orbs"); }
    bool lookaheadOn()     { return setting<bool>("lookahead"); }
    int  lookaheadTicks()  { return static_cast<int>(setting<int64_t>("lookahead-ticks")); }
    bool lookaheadRelease(){ return setting<bool>("lookahead-releases"); }
    bool dropDeadly()      { return setting<bool>("drop-deadly-presses"); }
    bool debugLog()        { return setting<bool>("debug-log"); }

    enum class Timing { Latest, Middle, Earliest };
    Timing timing() {
        auto t = setting<std::string>("lookahead-timing");
        if (t == "Middle of safe window") return Timing::Middle;
        if (t == "Earliest safe tick") return Timing::Earliest;
        return Timing::Latest;
    }

    // The buffer window converted to physics ticks (240 per second).
    int windowTicks() {
        int frames = windowSize();
        if (!countRendered()) return frames;
        double interval = CCDirector::get()->getAnimationInterval();
        return std::max(1, static_cast<int>(std::lround(frames * interval * 240.0)));
    }

    // Forget pending work, but keep track of what the button is doing.
    void clearAll() {
        for (auto& b : g_buf) {
            bool real = b.realHeld, gd = b.gdHeld;
            b = PlayerBuffer{};
            b.realHeld = real;
            b.gdHeld = gd;
        }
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
    bool modeEnabled(PlayerObject* p) { return p && setting<bool>(modeKey(p)); }

    // Modes where a press always does something right away (ship, UFO, wave,
    // swing), so the early-press buffer has nothing to do there.
    bool alwaysActs(PlayerObject* p) {
        return p->m_isShip || p->m_isBird || p->m_isDart || p->m_isSwing;
    }

    bool touchingOrb(PlayerObject* p) {
        return p->m_touchingRings && p->m_touchingRings->count() > 0;
    }

    bool canActNow(PlayerObject* p, PlayerBuffer const& b) {
        if (!p || p->m_isDead) return false;
        if (alwaysActs(p)) return true;
        return b.onGround || b.onOrb;
    }

    bool worthBuffering(PlayerObject* p, PlayerBuffer const& b) {
        if (!p || p->m_isDead || alwaysActs(p)) return false;
        if (canActNow(p, b)) return false;
        return bufferGround() || bufferOrbs();
    }

    bool validReplayMoment(PlayerBuffer const& b) {
        return (b.onGround && bufferGround()) || (b.onOrb && bufferOrbs());
    }

    bool lookaheadApplies(PlayerObject* p) {
        return enabled() && lookaheadOn() && p && !p->m_isDead && !p->m_isPlatformer && modeEnabled(p);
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
        int switchAt;       // tick at which the button flips to `target`
        bool target;
        int releaseAfter;   // >= 0: flip back this many ticks after switching (a tap)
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
            bool want = plan.startHeld;
            if (t >= plan.switchAt) {
                want = plan.target;
                if (plan.releaseAfter >= 0 && t >= plan.switchAt + plan.releaseAfter) want = !plan.target;
            }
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
    // Survival if the button flips to `target` after `delay` ticks.
    int survivalIf(GJBaseGameLayer* gl, PlayerObject* p, PlayerBuffer const& b,
                   bool target, int delay, bool tap) {
        int cap = delay + lookaheadTicks();
        int r = sim::run(gl, p, {b.gdHeld, delay, target, tap ? 1 : -1}, cap);
        return r;
    }

    int survivalNever(GJBaseGameLayer* gl, PlayerObject* p, PlayerBuffer const& b) {
        return sim::run(gl, p, {b.gdHeld, kNoSwitch, b.gdHeld, -1}, lookaheadTicks() + windowTicks());
    }

    std::string fmtSurv(int s) { return s == kSurvived ? std::string("all") : std::to_string(s); }

    struct Choice {
        int delay = 0;      // ticks to hold the input back
        bool drop = false;  // never send it
    };

    // Try every delay in the buffer window and pick the best tick to act.
    Choice choose(GJBaseGameLayer* gl, PlayerObject* p, PlayerBuffer const& b, bool target, bool tap) {
        Choice c;
        sim::stepsUsed = 0;

        int now = survivalIf(gl, p, b, target, 0, tap);
        if (now == kSurvived) return c; // acting now is already safe

        int window = windowTicks();
        int best = now, blockStart = 0, blockEnd = 0;
        for (int d = 1; d <= window && sim::stepsUsed < kStepBudget; ++d) {
            int s = survivalIf(gl, p, b, target, d, tap);
            if (s < d) break; // dies while waiting: no later delay can help
            if (s > best) { best = s; blockStart = blockEnd = d; }
            else if (s == best && blockEnd == d - 1) blockEnd = d;
        }

        if (target && dropDeadly()) {
            int never = survivalNever(gl, p, b);
            if (best < never) {
                c.drop = true;
                if (debugLog()) log::info("PIB lookahead: drop press (best {} < no-press {})", fmtSurv(best), fmtSurv(never));
                return c;
            }
        }

        if (blockStart == 0) return c; // acting now is as good as anything later

        switch (timing()) {
            case Timing::Latest:   c.delay = blockEnd; break;
            case Timing::Middle:   c.delay = (blockStart + blockEnd) / 2; break;
            case Timing::Earliest: c.delay = blockStart; break;
        }
        if (debugLog()) {
            log::info("PIB lookahead: hold {} {} tick(s) (now {}, best {} on ticks {}-{}, {} steps)",
                target ? "press" : "release", c.delay, fmtSurv(now), fmtSurv(best),
                blockStart, blockEnd, sim::stepsUsed);
        }
        return c;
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

class $modify(PIBGameObject, GameObject) { PIB_ACTIVATION_HOOKS(GameObject) };
class $modify(PIBEffectObject, EffectGameObject) { PIB_ACTIVATION_HOOKS(EffectGameObject) };
class $modify(PIBRingObject, RingObject) { PIB_ACTIVATION_HOOKS(RingObject) };

class $modify(PIBGameLayer, GJBaseGameLayer) {
    PlayerObject* playerFor(int idx) {
        return idx == 0 ? m_player1 : m_player2;
    }

    void forward(bool down, int idx) {
        GJBaseGameLayer::handleButton(down, kJumpButton, idx == 0);
        g_buf[idx].gdHeld = down;
    }

    void sendFake(bool down, int idx) {
        g_injecting = true;
        forward(down, idx);
        g_injecting = false;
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

        if (lookaheadApplies(p)) {
            if (b.laPending) {
                if (b.laTarget) {
                    // A press is waiting. Letting go turns it into a tap;
                    // pressing again keeps it a hold.
                    b.laTap = !down;
                    return;
                }
                // A release is waiting and the button went down again:
                // the game still sees it held, so just cancel the release.
                if (down) { b.laPending = false; return; }
                return;
            }

            if (down != b.gdHeld && (down || lookaheadRelease())) {
                auto c = choose(this, p, b, down, false);
                if (c.drop) { b.pending = false; return; }
                if (c.delay > 0) {
                    b.laPending = true;
                    b.laTarget = down;
                    b.laWait = c.delay - 1;
                    b.laTap = false;
                    b.pending = false;
                    return;
                }
            }
        }

        if (down) {
            // A real press replaces any older buffered one.
            b.pending = enabled() && modeEnabled(p) && worthBuffering(p, b);
            b.age = 0;
        }
        b.laPending = false;
        forward(down, idx);
    }

    // ---- 2. after collisions, record whether the player can act -------------
    int checkCollisions(PlayerObject* player, float dt, bool ignoreDamage) {
        int ret = GJBaseGameLayer::checkCollisions(player, dt, ignoreDamage);
        if (sim::running && player == sim::player) return ret;
        int idx = player == m_player1 ? 0 : (player == m_player2 ? 1 : -1);
        if (idx >= 0) {
            auto& b = g_buf[idx];
            b.onGround = player->m_isOnGround;
            b.onOrb = touchingOrb(player);
            b.canAct = canActNow(player, b);
        }
        return ret;
    }

    // ---- 3. the hidden player only touches what we can simulate --------------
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

    // ---- 4. once per physics tick ------------------------------------------
    void processCommands(float dt, bool isHalfTick, bool isLastTick) {
        syncLayer();
        bool rendered = countRendered();
        int window = windowSize();

        for (int idx = 0; idx < 2; ++idx) {
            auto& b = g_buf[idx];
            auto* p = playerFor(idx);

            // Release last tick's 1-tick press, unless the real button
            // has been pressed since (then the player is holding it).
            if (b.injectedDown) {
                b.injectedDown = false;
                if (!b.realHeld && !b.laPending) sendFake(false, idx);
            }

            // Survival lookahead: fire held-back input when its tick comes.
            if (b.laPending) {
                bool alive = p && !p->m_isDead && enabled();
                if (!alive) { b.laPending = false; }
                else if (b.laWait > 0) { --b.laWait; }
                else {
                    b.laPending = false;
                    if (b.laTarget) {
                        sendFake(true, idx);
                        if (b.laTap || !b.realHeld) b.injectedDown = true;
                    } else if (!b.realHeld) {
                        sendFake(false, idx);
                    }
                }
            }

            if (!b.pending) continue;
            if (!enabled() || !p || p->m_isDead || !modeEnabled(p)) { b.pending = false; continue; }

            if (!rendered) ++b.age;
            if (b.age > window) { b.pending = false; continue; }

            if (alwaysActs(p)) { b.pending = false; continue; }

            if (validReplayMoment(b)) {
                // Still holding: GD handles held jumps itself, don't double it.
                if (b.realHeld) { b.pending = false; continue; }

                // Don't replay into something deadly (e.g. an orb that throws
                // you into spikes); keep waiting for a better moment instead.
                if (lookaheadApplies(p) && dropDeadly()) {
                    sim::stepsUsed = 0;
                    int tap = survivalIf(this, p, b, true, 0, true);
                    int never = survivalNever(this, p, b);
                    if (tap < never) {
                        if (debugLog()) log::info("PIB: skip replay (tap {} < no-press {})", fmtSurv(tap), fmtSurv(never));
                        continue;
                    }
                }

                b.pending = false;
                sendFake(true, idx);
                b.injectedDown = true;
                log::debug("PIB: replayed buffered press for P{} after {} {}",
                    idx + 1, b.age, rendered ? "frame(s)" : "tick(s)");
            }
        }

        GJBaseGameLayer::processCommands(dt, isHalfTick, isLastTick);
    }

    // ---- 5. once per rendered frame (used when unit = Rendered frames) ------
    void update(float dt) {
        if (countRendered()) {
            for (auto& b : g_buf) if (b.pending) ++b.age;
        }
        GJBaseGameLayer::update(dt);
    }
};

class $modify(PIBPlayer, PlayerObject) {
    void update(float dt) {
        // Learn the step size the game really uses, for the hidden player.
        if (!sim::running && this != sim::player && dt > 0.f && m_gameLayer && this == m_gameLayer->m_player1) {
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
        clearAll();
        PlayLayer::resetLevel();
    }

    void onQuit() {
        clearAll();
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
