#pragma once
// The hidden look-ahead player and the engine that runs it ahead of you.
//
// sim::     the hidden PlayerObject itself: created off screen, a copy of
//           your player, stepped through the game's own movement and
//           collision code. Its touches never change the level (see the
//           hooks in main.cpp).
// look::    Engine: one decision's look-ahead. It saves the hidden player on
//           every tick (practice-checkpoint style snapshots) so any input
//           timing can start from its own tick, merges paths that reach the
//           same state, and answers three questions:
//             room(d)      how long you last if the input lands on tick d and
//                          you do nothing else
//             savable(d)   can a later click (any timing, or an orb) still
//                          save you if the input lands on tick d?
//             trace(d)     the path itself, for comparing routes

#include <Geode/Geode.hpp>

#include <algorithm>
#include <chrono>
#include <climits>
#include <cmath>
#include <cstring>
#include <unordered_map>
#include <unordered_set>
#include <vector>

using namespace geode::prelude;

#if defined(_MSC_VER)
#include <intrin.h>
#endif

// Cheap cycle counters for the look-ahead (v2.1.30): where does a decision's
// time go? Always on; each scope costs two rdtsc reads (~10 ns).
namespace prof {
    enum Cat { Step, Save, Load, Key, Maps, StepUpd, StepCol, LdCp, LdExtra, LdRest, SvCp, SvExtra, kCats };
    inline char const* const names[kCats] = {"step", "save", "load", "hash", "maps", "  of step: update", "  of step: checkCollisions", "  of load: loadFromCheckpoint", "  of load: extras put", "  of load: logs+rings", "  of save: saveToCheckpoint", "  of save: extras grab"};
    inline unsigned long long cyc[kCats] = {}, cnt[kCats] = {};
    inline unsigned long long rd() {
#if defined(_MSC_VER)
        return __rdtsc();
#else
        return std::chrono::steady_clock::now().time_since_epoch().count();
#endif
    }
    struct Scope {
        Cat c; unsigned long long t0;
        explicit Scope(Cat c) : c(c), t0(rd()) {}
        ~Scope() { cyc[c] += rd() - t0; ++cnt[c]; }
    };
    // Which part of the look-ahead the physics steps were spent in.
    enum Phase { PhOther, PhBase, PhTrace, PhNoEffect, PhOrbFire, PhRoom, PhProbe, PhSearch, PhDp, PhSlack, PhReach, PhFollow, kPhases };
    inline char const* const phaseNames[kPhases] = {"other", "base path", "trace", "changes-nothing check", "orb fire", "room", "probe", "search walk", "dp", "slack", "reach", "follow"};
    inline unsigned long long phaseSteps[kPhases] = {};
    inline int phase = PhOther;
    inline bool inDecision = false; // phase counts only cover steps spent deciding an input
    struct PhaseGuard {
        int old;
        explicit PhaseGuard(Phase p) : old(phase) { phase = p; }
        ~PhaseGuard() { phase = old; }
    };
    inline void reset() { for (int i = 0; i < kCats; ++i) cyc[i] = cnt[i] = 0; for (auto& v : phaseSteps) v = 0; }
}

namespace sim {
    inline constexpr int kSurvived = INT_MAX;

    inline PlayerObject* player = nullptr;
    inline CCLayer* holder = nullptr;  // parent for the hidden player; never on screen
    inline GJBaseGameLayer* owner = nullptr;
    inline bool running = false;
    inline bool died = false;
    inline bool unknown = false;       // touched something we don't simulate (portal, coin...)
    inline float stepDt = 0.25f;       // overwritten with the game's real step size
    inline PlayerObject* source = nullptr; // the real player being simulated
    inline std::vector<GameObject*> used;  // orbs/pads the hidden player used
    inline int curTick = 0;
    // What killed the hidden player last (for the debug log).
    inline GameObject* killer = nullptr;
    inline CCPoint deathPos{};
    inline std::vector<int> ringUses;  // ticks the hidden player jumped off an orb
    // How the hidden player died (debug log).
    inline char const* deathHow = "";
    inline int wallDeaths = 0;             // debug stats

    // While tracing a route: solids and hazards near the hidden player.
    inline bool collect = false;
    inline std::unordered_set<GameObject*> seen;

    // ---- time limit -------------------------------------------------------
    using Clock = std::chrono::steady_clock;
    inline Clock::time_point softDeadline, hardDeadline, clockStart;
    inline bool timedOut = false;
    inline int steps = 0;
    inline constexpr int kStepCap = 40000;

    // softUs: no new runs start after this. hardUs: a run is abandoned.
    inline void startClock(long long softUs, long long hardUs) {
        auto now = Clock::now();
        clockStart = now;
        softDeadline = now + std::chrono::microseconds(softUs);
        hardDeadline = now + std::chrono::microseconds(hardUs);
        timedOut = false;
        steps = 0;
    }
    inline long long elapsedUs() {
        return std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - clockStart).count();
    }
    inline bool overBudget() {
        return timedOut || steps >= kStepCap || Clock::now() > softDeadline;
    }

    inline void destroy() {
        if (player) { player->removeFromParent(); player->release(); }
        if (holder) holder->release();
        player = nullptr; holder = nullptr; owner = nullptr;
        running = false;
    }

    inline bool ensure(GJBaseGameLayer* gl) {
        if (player && owner == gl) return true;
        destroy();
        holder = CCLayer::create();
        holder->retain();
        // The last argument ("in a PlayLayer") must be false: true counts the
        // hidden player's jumps through PlayLayer, which crashes in the editor
        // and inflates the level's jump stats.
        player = PlayerObject::create(1, 1, gl, holder, false);
        if (!player) { holder->release(); holder = nullptr; return false; }
        player->retain();
        holder->addChild(player);
        player->setVisible(false);
        owner = gl;
        return true;
    }

    inline bool isSim(PlayerObject* p) { return running && p && p == player; }
    inline bool wasUsed(GameObject* o) { return std::find(used.begin(), used.end(), o) != used.end(); }

    // Player fields that a practice checkpoint doesn't keep but that decide
    // what the next ticks do: press state, orbs used, dash, slopes, the
    // last-collision memory, timers (block-hit forgiveness after a flip) and
    // the game's state counters. v2.1.25 and earlier lost these on every
    // snapshot load and never copied them from your player, so the hidden
    // player could dash forever, forget a slope, or start a tick with a
    // collision memory you don't have.
#define PIB_EXTRA_FIELDS(X) \
    X(m_jumpBuffered) X(m_stateRingJump) X(m_wasJumpBuffered) X(m_wasRobotJump) \
    X(m_stateJumpBuffered) X(m_statePreJump) X(m_touchedRing) X(m_touchedCustomRing) \
    X(m_touchedGravityPortal) X(m_brokeBlockSincePress) X(m_touchedPad) \
    X(m_ringJumpedSincePress) X(m_usedRingThisStep) X(m_usedRings) X(m_touchedRings) \
    X(m_isDashing) X(m_dashX) X(m_dashY) X(m_dashAngle) X(m_dashStartTime) X(m_dashRing) \
    X(m_lastCollisionBottom) X(m_lastCollisionTop) X(m_lastCollisionLeft) X(m_lastCollisionRight) \
    X(m_prevCollisionBottom) X(m_prevCollisionTop) X(m_wasCollidingTopOrBottom) \
    X(m_touchingGround) X(m_wasTouchingGround) X(m_isRising) X(m_hasStartedFalling) \
    X(m_landedSinceFlip) X(m_lastGroundObject) X(m_preLastGroundObject) X(m_lastLandTime) \
    X(m_lastJumpTime) X(m_lastFlipTime) X(m_lastSpiderFlipTime) X(m_totalTime) \
    X(m_isCollidingWithSlope) X(m_noPotentialSlope) X(m_currentPotentialSlope) \
    X(m_currentSlope) X(m_currentSlope2) X(m_slopeCenterOffset) X(m_collidingWithSlopeId) \
    X(m_slopeIsDownhill) X(m_slopeAngleRadians) X(m_slopeAngle) X(m_isOnSlope) X(m_wasOnSlope) \
    X(m_slopeVelocity) X(m_slopeSlidingMaybeRotated) X(m_slopeStartTime) \
    X(m_yVelocityBeforeSlope) X(m_slopeRotation) X(m_currentSlopeYVelocity) \
    X(m_lastSlopeSnapY) X(m_lastSlopeSnapOffset) X(m_lastSlopeSnapAtFarEdge) \
    X(m_lastSlopeSnapAtNearEdge) X(m_isCurrentSlopeTop) X(m_slopeSpeedBonus) X(m_slopeEndTime) \
    X(m_stateOnGround) X(m_stateBoostY) X(m_stateBoostX) X(m_stateNoWallPush) X(m_stateScale) \
    X(m_stateNoAutoJump) X(m_stateDartSlide) X(m_stateHitHead) X(m_stateFlipGravity) \
    X(m_gravityMod) X(m_stateForce) X(m_stateForceVector) \
    X(m_gameModeChangedTime) X(m_lastGroundXDeltaTime) X(m_scaleXRelated2) X(m_scaleXRelated3) \
    X(m_scaleXRelated4) X(m_collidingBetweenSteps) X(m_groundYVelocity) X(m_yVelocityRelated) \
    X(m_maybeLastGroundObject) X(m_fallSpeed) X(m_decelerationRamp) X(m_collidingWithLeft) \
    X(m_collidingWithRight) X(m_lastGroundedPos) X(m_slopeResnapped) X(m_wasTeleported) \
    X(m_slopeJumpCount) X(m_slopeJumpResetTime) X(m_changedDirectionsTime) X(m_forcedSlopeSlide) \
    X(m_isSliding) X(m_isOnIce) X(m_isMoving) X(m_forcedSlideLeft) X(m_forcedSlideRight) \
    X(m_lastSlideLeft) X(m_slideSlopeAngle) X(m_lastRotation) X(m_platformerXVelocity) \
    X(m_holdingRight) X(m_holdingLeft) X(m_leftPressedFirst) X(m_platformXMove) \
    X(m_hasPlatformMomentum) X(m_platformMomentum) X(m_platformRideTime)

    struct Extras {
#define PIB_X_DECL(f) decltype(PlayerObject::f) f{};
        PIB_EXTRA_FIELDS(PIB_X_DECL)
#undef PIB_X_DECL
        float rotation = 0.f;

        void grab(PlayerObject* p) {
#define PIB_X_GRAB(f) f = p->f;
            PIB_EXTRA_FIELDS(PIB_X_GRAB)
#undef PIB_X_GRAB
            rotation = p->getRotation();
        }
        void put(PlayerObject* p) const {
#define PIB_X_PUT(f) p->f = f;
            PIB_EXTRA_FIELDS(PIB_X_PUT)
#undef PIB_X_PUT
            if (p->getRotation() != rotation) p->setRotation(rotation);
        }
    };

    inline void clearLogs(PlayerObject* p) {
        for (auto* d : {p->m_collisionLogTop, p->m_collisionLogBottom, p->m_collisionLogLeft, p->m_collisionLogRight})
            if (d) d->removeAllObjects();
    }

    // What the game does to every player at the start of each tick, after
    // your input and before moving it (GJBaseGameLayer::update): orbs not
    // touched lately are forgotten, the per-tick collision memory is wiped
    // and the last tick's top/bottom hits become "previous". The hidden
    // player never did this (v2.1.25 and earlier): once a block was in both
    // its top and bottom memory, every tick after counted as a squeeze, and
    // 80 of 200 logged inputs had it "crash" on the spot while you lived.
    inline void beginTick(PlayerObject* p) {
        p->resetTouchedRings(false);
        clearLogs(p);
        p->m_prevCollisionBottom = p->m_lastCollisionBottom;
        p->m_prevCollisionTop = p->m_lastCollisionTop;
        p->m_lastCollisionBottom = -1;
        p->m_lastCollisionTop = -1;
        p->m_lastCollisionLeft = -1;
        p->m_lastCollisionRight = -1;
        p->m_totalTime += stepDt / 60.0; // seconds; stepDt is in 1/60 s units
    }

    inline void copyState(PlayerObject* real) {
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
        // Level settings the game puts on your player at the start (2.2
        // physics changes, squeeze, impulse fix). Checkpoints don't keep them
        // and the hidden player was created without them, so it crashed on
        // the spot in ship, UFO and cube parts where you don't (v2.1.9).
        player->m_disablePlayerSqueeze = real->m_disablePlayerSqueeze;
        player->m_enable22Changes = real->m_enable22Changes;
        player->m_enableImpulseFix = real->m_enableImpulseFix;
        Extras e;
        e.grab(real);
        e.put(player);
        clearLogs(player);
    }

    enum class Kind { Ignore, Keep, Stop };

    inline Kind classify(GameObject* o) {
        switch (o->m_objectType) {
            case GameObjectType::Solid:
            case GameObjectType::Hazard:
            case GameObjectType::AnimatedHazard:
            case GameObjectType::Slope:
            case GameObjectType::Breakable:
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

    // Objects that can block a route (for telling routes apart).
    inline bool isObstacle(GameObject* o) {
        switch (o->m_objectType) {
            case GameObjectType::Solid:
            case GameObjectType::Hazard:
            case GameObjectType::AnimatedHazard:
            case GameObjectType::Slope:
                return true;
            default:
                return false;
        }
    }
}

namespace look {
    using sim::kSurvived;

    enum class Res { No, Yes, Unknown };

    // Ticks after an input that count as "survived". Each engine is given
    // one per game mode (see horizonFor in main.cpp).
    inline constexpr int kHorizon = 120;
    inline constexpr int kMaxFollowUps = 8;  // later clicks a rescue may need
    // How many ticks before a death a follow-up click is tried.
    inline constexpr int kNoEffectTicks = 30;  // an input that changes nothing for this long is "yellow"
    inline constexpr int kDenseTicks = 60;     // wave: every tick this close to a crash is tried
    inline constexpr int kWaveFollowUps = 16;  // wave needs more clicks over its longer look-ahead
    inline constexpr int kOffsets[] = {1, 2, 3, 5, 7, 10, 14, 19, 25, 32, 40, 50, 62, 76, 92};
    inline constexpr int kPerOrb = 12;        // press timings tried per stretch of orb contact
    inline constexpr int kOrbTries = 24;

    struct Snap {
        PlayerCheckpoint* cp = nullptr;
        bool held = false;
        sim::Extras ex; // what the checkpoint doesn't keep
        size_t used = 0, rings = 0;
        std::vector<CCObject*> touching;
    };

    enum class St { Alive, Died, Unknown, Timeout };

    inline bool heldNow = false;
    inline std::vector<std::vector<Snap>> levels; // snapshot buffers, one per search depth (0 = base path)

    inline Snap& snapAt(int level, int i) {
        if (static_cast<int>(levels.size()) <= level) levels.resize(level + 1);
        auto& v = levels[level];
        if (static_cast<int>(v.size()) <= i) v.resize(i + 1);
        return v[i];
    }

    // Frontier buffers for the exact wave search (Engine::dp).
    inline std::vector<Snap> dpCur, dpNxt, dpPool;
    inline std::vector<unsigned> dpMaskCur, dpMaskPool;

    inline void releaseSnaps() {
        for (auto& v : levels) for (auto& s : v) if (s.cp) s.cp->release();
        levels.clear();
        for (auto* v : {&dpCur, &dpNxt, &dpPool}) {
            for (auto& s : *v) if (s.cp) s.cp->release();
            v->clear();
        }
    }

    inline void save(Snap& s) {
        prof::Scope _p(prof::Save);
        if (!s.cp) {
            s.cp = new PlayerCheckpoint(); // starts with one reference, ours
            if (!s.cp->init()) { s.cp->release(); s.cp = nullptr; return; }
        }
        auto* p = sim::player;
        { prof::Scope _a(prof::SvCp); p->saveToCheckpoint(s.cp); }
        s.held = heldNow;
        { prof::Scope _b(prof::SvExtra); s.ex.grab(p); }
        s.used = sim::used.size();
        s.rings = sim::ringUses.size();
        s.touching.clear();
        if (auto* arr = sim::player->m_touchingRings)
            for (unsigned i = 0; i < arr->count(); ++i) s.touching.push_back(arr->objectAtIndex(i));
    }

    inline void load(Snap const& s) {
        prof::Scope _p(prof::Load);
        auto* p = sim::player;
        // In the editor the game has no PlayLayer, and loading a checkpoint
        // in any mode but cube reads it (crash, v2.1.7). Lend it the editor
        // for this call: it only uses the shared game-layer parts.
        auto* gm = GameManager::get();
        bool lend = gm && !gm->m_playLayer && sim::owner;
        if (lend) gm->m_playLayer = reinterpret_cast<PlayLayer*>(sim::owner);
        { prof::Scope _a(prof::LdCp); p->loadFromCheckpoint(s.cp); }
        if (lend) gm->m_playLayer = nullptr;
        p->m_maybeIsColliding = false;
        p->m_isDead = false;
        // A checkpoint doesn't keep that the button is held, nor the press
        // state, dash, slope and timers: put them back as they were. (v2.1.4
        // to v2.1.25 pressed the button again instead, which could fire an
        // orb or jump that you never did.)
        p->m_holdingButtons[static_cast<int>(PlayerButton::Jump)] = s.held;
        heldNow = s.held;
        { prof::Scope _b(prof::LdExtra); s.ex.put(p); }
        prof::Scope _c(prof::LdRest);
        sim::clearLogs(p);
        sim::used.resize(s.used);
        sim::ringUses.resize(s.rings);
        if (auto* arr = p->m_touchingRings) {
            arr->removeAllObjects();
            for (auto* o : s.touching) arr->addObject(o);
        }
        sim::died = false;
        sim::unknown = false;
    }

    inline void setButton(bool want) {
        if (want == heldNow) return;
        if (want) sim::player->pushButton(PlayerButton::Jump);
        else sim::player->releaseButton(PlayerButton::Jump);
        heldNow = want;
    }

    inline St step(bool want, int t) {
        sim::curTick = t;
        setButton(want);
        sim::beginTick(sim::player);
        sim::player->m_maybeIsColliding = false;
        {
            prof::Scope _p(prof::Step);
            { prof::Scope _u(prof::StepUpd); sim::player->update(sim::stepDt); }
            { prof::Scope _c(prof::StepCol); sim::owner->checkCollisions(sim::player, sim::stepDt, false); }
        }
        // The hidden player isn't a PlayLayer player, so when it hits a wall,
        // a block's side or gets squeezed, the game doesn't destroy it: it
        // only sets this flag (the editor's "took damage" flash). v2.1.6 and
        // earlier never read it, so the hidden player flew through walls.
        if (!sim::died && sim::player->m_maybeIsColliding) {
            sim::died = true;
            sim::killer = sim::player->m_collidedObject;
            sim::deathHow = "wall, block side or squeeze";
            sim::deathPos = sim::player->getPosition();
            ++sim::wallDeaths;
        }
        ++sim::steps;
        if (prof::inDecision) ++prof::phaseSteps[prof::phase];
        if ((sim::steps & 7) == 0 && sim::Clock::now() > sim::hardDeadline) {
            sim::timedOut = true;
            return St::Timeout;
        }
        if (sim::died) return St::Died;
        if (sim::unknown) return St::Unknown;
        return St::Alive;
    }

    inline bool touchingOrb() {
        return sim::player->m_touchingRings && sim::player->m_touchingRings->count() > 0;
    }

    template <class T> uint64_t bitsOf(T v) {
        uint64_t out = 0;
        std::memcpy(&out, &v, sizeof(T) < sizeof(out) ? sizeof(T) : sizeof(out));
        return out;
    }

    // Everything that decides the hidden player's future on tick t.
    inline uint64_t stateKey(int t) {
        prof::Scope _p(prof::Key);
        auto* p = sim::player;
        uint64_t h = 0xcbf29ce484222325ull;
        auto mix = [&](uint64_t v) { h ^= v + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2); };
        mix(static_cast<uint64_t>(t));
        // getPosition(), not m_position: the game only writes m_position
        // once per frame, so in the hidden player it never moves. Keyed on
        // it, every path with the same speed on the same tick counted as the
        // same state, and one path's crash was copied onto all the others
        // (v2.1.26 and earlier: wave test 1 only worked when the right tick
        // happened to be the one that got simulated).
        auto pos = p->getPosition();
        mix(bitsOf(pos.x));
        mix(bitsOf(pos.y));
        mix(bitsOf(p->m_yVelocity));
        mix(bitsOf(p->m_vehicleSize));
        mix(bitsOf(p->m_playerSpeed));
        uint64_t f = 0;
        int i = 0;
        for (bool b : {heldNow, p->m_isOnGround, p->m_isUpsideDown, p->m_isShip, p->m_isBird, p->m_isBall,
                       p->m_isDart, p->m_isRobot, p->m_isSpider, p->m_isSwing, p->m_isDashing,
                       p->m_jumpBuffered, p->m_touchingGround, p->m_isOnSlope, p->m_ringJumpedSincePress,
                       p->m_statePreJump})
            f |= static_cast<uint64_t>(b) << i++;
        f |= static_cast<uint64_t>(p->m_stateJumpBuffered) << 20;
        mix(f);
        mix(p->m_touchingRings ? p->m_touchingRings->count() : 0);
        mix(p->m_usedRings.size());
        for (auto* o : sim::used) mix(reinterpret_cast<uintptr_t>(o));
        return h;
    }

    // Like stateKey, but positions are rounded to 1/8 unit, so paths that end
    // up in the same place by different routes (wave: the same number of ups
    // and downs, in another order) merge despite float rounding.
    inline uint64_t dpKey(int t) {
        prof::Scope _p(prof::Key);
        auto* p = sim::player;
        uint64_t h = 0xcbf29ce484222325ull;
        auto mix = [&](uint64_t v) { h ^= v + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2); };
        auto q = [](double v) { return static_cast<uint64_t>(static_cast<int64_t>(std::llround(v * 8.0))); };
        mix(static_cast<uint64_t>(t));
        auto pos = p->getPosition();
        mix(q(pos.x));
        mix(q(pos.y));
        mix(q(p->m_yVelocity));
        uint64_t f = 0;
        int i = 0;
        for (bool b : {heldNow, p->m_isOnGround, p->m_isUpsideDown, p->m_isOnSlope, p->m_isDashing, p->m_touchingGround})
            f |= static_cast<uint64_t>(b) << i++;
        mix(f);
        return h;
    }

    // Press timings on orbs strictly between lo and hi.
    inline std::vector<int> orbCandidates(std::vector<int> orbs, int lo, int hi) {
        std::sort(orbs.begin(), orbs.end());
        orbs.erase(std::unique(orbs.begin(), orbs.end()), orbs.end());
        std::vector<int> out;
        for (size_t i = 0; i < orbs.size() && static_cast<int>(out.size()) < kOrbTries;) {
            size_t j = i;
            while (j + 1 < orbs.size() && orbs[j + 1] == orbs[j] + 1) ++j;
            int a = std::max(orbs[i], lo + 1), z = std::min(orbs[j], hi - 1);
            for (int m = 0; a <= z && m < kPerOrb; ++m) {
                int k = a + (z - a) * m / (kPerOrb - 1);
                if (out.empty() || out.back() != k) out.push_back(k);
            }
            i = j + 1;
        }
        if (static_cast<int>(out.size()) > kOrbTries) out.resize(kOrbTries);
        return out;
    }

    struct Trace {
        std::vector<CCPoint> pos;  // position before each tick, from tick 0
        std::vector<CCPoint> phys; // the same (kept for callers; m_position isn't updated per tick)
        int death = kSurvived;
    };

    // `reach` is the horizon a result was worked out for: a survival holds
    // for any shorter horizon, a failure for any longer one.
    struct Known { int best; int death; int depth; int reach; };
    struct RunEnd { int death; int reach; };

    // One decision's look-ahead. Holds the hidden player from construction
    // to destruction. The base path is "you don't change anything": the
    // button stays as the game has it now.
    struct Engine {
        bool ok = false;
        bool startHeld = false;
        int baseEnd = -1;          // last tick with a base snapshot
        int baseDeath = kSurvived; // the base path dies here
        std::vector<CCPoint> basePos;
        std::vector<CCPoint> basePhys;
        int horizon = kHorizon;    // ticks after an input that count as surviving
        int end = 0;               // ticks past this count as surviving (current question)
        bool cut = false;          // the last answer was cut short by the time limit
        std::unordered_map<uint64_t, RunEnd> runEnd; // state -> how its no-change run ends
        std::unordered_map<uint64_t, Known> memo; // state -> best result of a full search
        // v2.1.32: the debug graph's engines share these two tables between
        // frames (keys use the absolute tick, stored ticks are absolute), so
        // each frame only searches what is new. Display only: decisions
        // never use them.
        std::unordered_map<uint64_t, RunEnd>* runEndP = &runEnd;
        std::unordered_map<uint64_t, Known>* memoP = &memo;
        int base = 0;
        void useShared(int tickBase) {
            runEndP = &sharedRunEnd();
            memoP = &sharedMemo();
            base = tickBase;
        }
        static std::unordered_map<uint64_t, RunEnd>& sharedRunEnd() { static std::unordered_map<uint64_t, RunEnd> m; return m; }
        static std::unordered_map<uint64_t, Known>& sharedMemo() { static std::unordered_map<uint64_t, Known> m; return m; }
        static void clearShared() { sharedRunEnd().clear(); sharedMemo().clear(); }
        static void trimShared() {
            if (sharedRunEnd().size() > 300000 || sharedMemo().size() > 300000) clearShared();
        }
        int toRel(int x) const { return (x == kSurvived || x < 0) ? x : x - base; }
        int toAbs(int x) const { return (x == kSurvived || x < 0) ? x : x + base; }
        uint64_t sk(int u) { return stateKey(u + base); }
        bool runGet(uint64_t k, RunEnd& out) {
            prof::Scope _m(prof::Maps);
            auto it = runEndP->find(k);
            if (it == runEndP->end()) return false;
            out = {toRel(it->second.death), toRel(it->second.reach)};
            return true;
        }
        void runPut(uint64_t k, int death, int reachEnd) {
            prof::Scope _m(prof::Maps);
            (*runEndP)[k] = {toAbs(death), toAbs(reachEnd)};
        }
        bool memoGet(uint64_t k, Known& out) {
            prof::Scope _m(prof::Maps);
            auto it = memoP->find(k);
            if (it == memoP->end()) return false;
            auto& v = it->second;
            out = {toRel(v.best), toRel(v.death), v.depth, toRel(v.reach)};
            return true;
        }
        void memoPut(uint64_t k, int best, int death, int depth, int reachEnd) {
            (*memoP)[k] = {toAbs(best), toAbs(death), depth, toAbs(reachEnd)};
        }
        bool recording = false;                   // plan(): note the follow-ups that work
        std::vector<std::pair<int, int>> chain;   // (tick, action) of the follow-ups found

        // repress (diagnostics, the v2.1.25 way): start a held button by
        // pressing it again instead of copying your press state as it is.
        Engine(GJBaseGameLayer* gl, PlayerObject* p, bool held, int window, int h = kHorizon, bool repress = false)
            : startHeld(held), horizon(h) {
            if (!p || !sim::ensure(gl)) return;
            sim::copyState(p);
            sim::running = true;
            sim::died = false;
            sim::unknown = false;
            sim::source = p;
            sim::used.clear();
            sim::ringUses.clear();
            heldNow = false;
            sim::player->m_holdingButtons[static_cast<int>(PlayerButton::Jump)] = false;
            // Your button is already held: copy that as it is (copyState
            // brought the press state along). Pressing it again could fire an
            // orb you already used, jump, or make a spider teleport again.
            if (held && repress && !p->m_isSpider) {
                setButton(true);
            } else if (held) {
                sim::player->m_holdingButtons[static_cast<int>(PlayerButton::Jump)] = true;
                heldNow = true;
            }
            if (auto* arr = sim::player->m_touchingRings) {
                arr->removeAllObjects();
                if (p->m_touchingRings) arr->addObjectsFromArray(p->m_touchingRings);
            }
            ok = true;
            end = window + horizon;
            prof::PhaseGuard _ph(prof::PhBase);
            for (int u = 0; u <= window; ++u) {
                save(snapAt(0, u));
                basePos.push_back(sim::player->getPosition());
                basePhys.push_back(sim::player->getPosition());
                baseEnd = u;
                St st = step(held, u);
                if (st == St::Died) { baseDeath = u; break; }
                if (st != St::Alive) break;
            }
        }
        ~Engine() {
            if (!ok) return;
            setButton(false);
            sim::used.clear();
            sim::source = nullptr;
            sim::collect = false;
            sim::running = false;
        }
        Engine(Engine const&) = delete;
        Engine& operator=(Engine const&) = delete;

        uint64_t memoKey(uint64_t k, int last, int u) {
            int cooldown = std::max(0, last + 1 - u);
            return k ^ (static_cast<uint64_t>(cooldown) * 0x9e3779b97f4a7c15ull);
        }

        // Puts the hidden player on tick d with the input applied. With
        // `tap`, the button is pressed for one tick and let go. Returns the
        // tick the next step starts on, or -1 if it died during the tap.
        int startAt(int d, bool target, bool tap) {
            load(levels[0][d]);
            setButton(target);
            if (!tap) return d;
            St st = step(true, d);
            if (st == St::Died) return -1;
            if (st == St::Timeout) { cut = true; return -1; }
            setButton(false);
            return d + 1;
        }

        // A follow-up from a snapshot buffer: restores tick k and sets the
        // button. act: 0 let go, 1 press, 2 holding into an orb (let go a
        // tick, press it fresh).
        bool apply(int level, int t0, int k, int act) {
            if (act == 2) {
                if (k - 1 < t0) return false;
                load(levels[level][k - 1 - t0]);
                if (step(false, k - 1) != St::Alive) return false;
                setButton(true);
                return true;
            }
            load(levels[level][k - t0]);
            setButton(act == 1);
            return true;
        }

        // The no-change run from here (tick t): the tick it dies, or kSurvived.
        // -1 if cut off by the time limit.
        int probe(int t) {
            prof::PhaseGuard _ph(prof::PhProbe);
            std::vector<uint64_t> keys;
            int death = kSurvived;
            bool held = heldNow;
            for (int u = t; u < end; ++u) {
                uint64_t k = sk(u);
                RunEnd re;
                if (runGet(k, re)) {
                    int dd = re.death;
                    if (dd != kSurvived) { death = dd < end ? dd : kSurvived; break; }
                    if (re.reach >= end) { death = kSurvived; break; }
                }
                keys.push_back(k);
                St st = step(held, u);
                if (st == St::Died) { death = u; break; }
                if (st == St::Timeout) { cut = true; return -1; }
                if (st == St::Unknown) break;
            }
            for (auto k : keys) runPut(k, death, end);
            return death;
        }

        // Full search from the current state (tick t0, last input on `last`).
        // Returns kSurvived or the latest death reached.
        int search(int level, int t0, int last, int depthLeft) {
            prof::PhaseGuard _ph(prof::PhSearch);
            bool held = heldNow;
            int n = 0, s = kSurvived, tail = -1, mergeAt = INT_MAX;
            std::vector<int> orbs;
            std::vector<uint64_t> keys, plain;
            for (int u = t0; u < end; ++u) {
                uint64_t k = sk(u);
                uint64_t mk = memoKey(k, last, u);
                Known kn;
                bool valid = memoGet(mk, kn) && (kn.best == kSurvived
                    ? kn.reach >= end
                    : (kn.depth >= depthLeft && kn.reach <= end));
                if (valid) {
                    mergeAt = u; tail = kn.best; s = kn.death;
                    break;
                }
                save(snapAt(level, n++));
                keys.push_back(mk);
                plain.push_back(k);
                St st = step(held, u);
                if (st == St::Died) { s = u; break; }
                if (st == St::Timeout) { cut = true; s = u; break; }
                if (st == St::Unknown) break;
                if (touchingOrb()) orbs.push_back(u);
            }
            if (!cut) for (auto k : plain) runPut(k, s, end);
            if (tail == kSurvived || (tail < 0 && s == kSurvived)) {
                for (auto mk : keys) memoPut(mk, kSurvived, kSurvived, depthLeft, end);
                return kSurvived;
            }
            int best = std::max(s, tail);
            std::vector<std::pair<int, int>> results; // tick, best from that follow-up

            int stop = std::min(s, mergeAt); // candidates before this have snapshots
            if (depthLeft > 0 && !sim::overBudget()) {
                struct Cand { int k; int act; int death; };
                std::vector<Cand> cands;
                auto add = [&](int k, int act) {
                    if (k < t0 || k >= stop) return;
                    if (act == 2 && k - 1 <= last) return;
                    for (auto& c : cands) if (c.k == k && c.act == act) return;
                    cands.push_back({k, act, 0});
                };
                int lo = last + 1;
                // Wave gaps often need one exact tick: try every tick in the
                // last stretch before the crash, closest first, then spaced out.
                if (sim::player->m_isDart) {
                    for (int k = s - 1; k >= lo && k >= s - kDenseTicks; --k) add(k, held ? 0 : 1);
                }
                for (int off : kOffsets) {
                    int k = s - off;
                    if (k < lo) break;
                    add(k, held ? 0 : 1);
                }
                add(lo, held ? 0 : 1);
                for (int k : orbCandidates(orbs, last, stop)) {
                    bool heldThen = levels[level][k - t0].held;
                    add(k, heldThen ? 2 : 1);
                }
                // Plain runs first, then search the ones that live longer, best first.
                for (auto& c : cands) {
                    if (sim::overBudget()) { cut = true; break; }
                    if (!apply(level, t0, c.k, c.act)) { c.death = -1; continue; }
                    c.death = probe(c.k);
                    if (c.death == kSurvived) {
                        if (recording) chain.push_back({c.k, c.act});
                        for (auto mk : keys) memoPut(mk, kSurvived, kSurvived, depthLeft, end);
                        return kSurvived;
                    }
                }
                std::sort(cands.begin(), cands.end(), [](Cand const& a, Cand const& b) { return a.death > b.death; });
                // A follow-up that crashes sooner on its own can still be the
                // way out with another click after it (let go, then press
                // again), so every candidate is searched, longest-lived first.
                for (auto& c : cands) {
                    if (c.death < 0) continue;
                    if (sim::overBudget()) { cut = true; break; }
                    if (!apply(level, t0, c.k, c.act)) continue;
                    if (recording) chain.push_back({c.k, c.act});
                    int r = search(level + 1, c.k, c.k, depthLeft - 1);
                    results.push_back({c.k, r});
                    if (r == kSurvived) {
                        for (auto mk : keys) memoPut(mk, kSurvived, kSurvived, depthLeft, end);
                        return kSurvived;
                    }
                    if (recording) chain.pop_back();
                    best = std::max(best, r);
                }
            } else if (depthLeft > 0) {
                cut = true;
            }
            if (!cut) {
                // A search from a later tick on this path only has the follow-ups after it.
                std::sort(results.begin(), results.end());
                int suffix = std::max(s, tail);
                size_t j = results.size();
                for (int i = static_cast<int>(keys.size()) - 1; i >= 0; --i) {
                    int u = t0 + i;
                    while (j > 0 && results[j - 1].first >= u) suffix = std::max(suffix, results[--j].second);
                    memoPut(keys[i], suffix, s, depthLeft, end);
                }
            }
            return best;
        }

        // Exact search for wave (v2.1.19). From the input on tick d, every
        // tick the button may be held or let go (all of them, not a few
        // chosen timings), paths that end up in the same spot merge, and the
        // answer is whether any path lives `H` more ticks. Yes is always
        // sound. No is only given when no path was ever thrown away, so it's
        // exact too; otherwise (too many different paths, as in open space,
        // or out of time) the answer is Unknown, and the caller must not act
        // on it. With abortOnPrune it gives up as soon as it would have to
        // throw paths away.
        Res dp(int d, bool target, int H, size_t cap, bool abortOnPrune) {
            prof::PhaseGuard _ph(prof::PhDp);
            if (!has(d)) return Res::No;
            cut = false;
            if (sim::overBudget()) return Res::Unknown;
            int t0 = startAt(d, target, false);
            if (t0 < 0) return cut ? Res::Unknown : Res::No;
            if (dpCur.size() < cap) dpCur.resize(cap);
            if (dpNxt.size() < cap) dpNxt.resize(cap);
            if (dpPool.size() < cap * 2) dpPool.resize(cap * 2);
            save(dpCur[0]);
            if (!dpCur[0].cp) return Res::Unknown;
            size_t n = 1;
            bool pruned = false;
            std::vector<uint64_t> seen;
            std::vector<std::pair<double, size_t>> ys;
            for (int k = 0; k < H; ++k) {
                int u = t0 + k;
                size_t m = 0;
                seen.clear();
                ys.clear();
                for (size_t i = 0; i < n; ++i) {
                    for (int w = 0; w < 2; ++w) {
                        if (sim::overBudget()) return Res::Unknown;
                        load(dpCur[i]);
                        St st = step(w != 0, u);
                        if (st == St::Timeout) return Res::Unknown;
                        if (st == St::Unknown) return Res::Yes; // reached something we don't simulate
                        if (st == St::Died) continue;
                        uint64_t key = dpKey(u + 1);
                        if (std::find(seen.begin(), seen.end(), key) != seen.end()) continue;
                        save(dpPool[m]);
                        if (!dpPool[m].cp) return Res::Unknown;
                        seen.push_back(key);
                        ys.push_back({sim::player->getPosition().y, m});
                        ++m;
                    }
                }
                if (m == 0) return pruned ? Res::Unknown : Res::No;
                if (m > cap) {
                    pruned = true;
                    if (abortOnPrune) return Res::Unknown;
                    // keep a spread of heights, extremes included
                    std::sort(ys.begin(), ys.end());
                    for (size_t j = 0; j < cap; ++j) {
                        size_t pick = cap > 1 ? j * (m - 1) / (cap - 1) : 0;
                        std::swap(dpNxt[j], dpPool[ys[pick].second]);
                    }
                    n = cap;
                } else {
                    for (size_t j = 0; j < m; ++j) std::swap(dpNxt[j], dpPool[j]);
                    n = m;
                }
                std::swap(dpCur, dpNxt);
            }
            return Res::Yes;
        }

        // Slack (v2.1.20): how much room you have left if the input lands on
        // tick d, for every d in 0..W at once. One search for all of them:
        // the no-input path spawns an "input here" path on each tick, every
        // path then may hold or let go on every tick, paths that end up in
        // the same spot merge and remember which d's reach them. After W + H
        // ticks, out[d] is the number of different spots still alive that
        // input d can reach: a wide corridor has many, a frame-perfect one
        // has one or two, none means it's lost. Returns false when it can't
        // tell (too many different paths, as in open space, or out of time).
        bool slack(bool target, int W, int H, size_t cap, std::vector<int>& out) {
            prof::PhaseGuard _ph(prof::PhSlack);
            W = std::min({W, baseEnd, 30});
            if (W < 0) return false;
            out.assign(W + 1, 0);
            cut = false;
            if (sim::overBudget()) return false;
            if (dpCur.size() < cap + 1) dpCur.resize(cap + 1);
            if (dpPool.size() < cap * 2 + 2) dpPool.resize(cap * 2 + 2);
            dpMaskCur.assign(cap + 1, 0);
            dpMaskPool.assign(cap * 2 + 2, 0);
            size_t n = 0;
            int T = W + H;
            std::vector<std::pair<uint64_t, size_t>> seen;
            for (int t = 0; t < T; ++t) {
                size_t m = 0;
                seen.clear();
                bool full = false;
                auto add = [&](unsigned mask) {
                    uint64_t key = dpKey(t + 1);
                    for (auto& pr : seen) {
                        if (pr.first == key) { dpMaskPool[pr.second] |= mask; return true; }
                    }
                    if (m >= cap * 2 + 1) { full = true; return false; }
                    save(dpPool[m]);
                    if (!dpPool[m].cp) return false;
                    dpMaskPool[m] = mask;
                    seen.push_back({key, m});
                    ++m;
                    return true;
                };
                for (size_t i = 0; i < n; ++i) {
                    for (int w = 0; w < 2; ++w) {
                        if (sim::overBudget()) return false;
                        load(dpCur[i]);
                        St st = step(w != 0, t);
                        if (st == St::Timeout || st == St::Unknown) return false;
                        if (st == St::Died) continue;
                        if (!add(dpMaskCur[i])) return false;
                    }
                }
                if (t <= W && has(t)) {
                    if (sim::overBudget()) return false;
                    load(levels[0][t]);
                    St st = step(target, t);
                    if (st == St::Timeout || st == St::Unknown) return false;
                    if (st == St::Alive && !add(1u << t)) return false;
                }
                if (full) return false;
                if (m == 0) return true; // nothing lives: every d is lost
                if (m > cap) return false; // too many different paths: open space
                for (size_t j = 0; j < m; ++j) {
                    std::swap(dpCur[j], dpPool[j]);
                    dpMaskCur[j] = dpMaskPool[j];
                }
                n = m;
            }
            for (size_t j = 0; j < n; ++j)
                for (int d = 0; d <= W; ++d)
                    if ((dpMaskCur[j] >> d) & 1u) ++out[d];
            return true;
        }

        // Reach (v2.1.28): for every tick d in 0..W at once, is there ANY
        // way to stay alive (holding or letting go on every tick after the
        // input) until tick W + H? Like slack(), all timings share one
        // search and paths that end up in the same spot merge. H is long
        // (0.4 s), so a timing that survives the next gap but leads into a
        // dead end at the one after it counts as lost, not "fine with more
        // clicks" (Nathan, Dénouement: only one release timing reaches the
        // next clicks). When the paths are too many to keep, a spread of
        // heights is kept and the timings that only lived on in the dropped
        // paths become Unknown, never No. With needZero, it gives up as soon
        // as tick 0's answer can no longer be a sound No.
        struct Bits {
            uint64_t w[2] = {0, 0};
            void set(int d) { w[d >> 6] |= 1ull << (d & 63); }
            bool test(int d) const { return (w[d >> 6] >> (d & 63)) & 1ull; }
            Bits& operator|=(Bits const& o) { w[0] |= o.w[0]; w[1] |= o.w[1]; return *this; }
            bool any() const { return w[0] || w[1]; }
        };
        std::vector<Bits> reachCur, reachPool;

        bool reach(bool target, int W, int H, size_t cap, bool needZero, std::vector<Res>& out, int* deadBy = nullptr) {
            prof::PhaseGuard _ph(prof::PhReach);
            W = std::min({W, baseEnd, 127});
            out.clear();
            if (W < 0) return false;
            cut = false;
            if (sim::overBudget()) return false;
            size_t poolN = cap * 2 + 2;
            if (dpCur.size() < cap + 1) dpCur.resize(cap + 1);
            if (dpPool.size() < poolN) dpPool.resize(poolN);
            reachCur.assign(cap + 1, Bits{});
            reachPool.assign(poolN, Bits{});
            Bits lost, escaped, alive;
            size_t n = 0;
            int T = W + H;
            std::vector<std::pair<uint64_t, size_t>> seen;
            std::vector<std::pair<double, size_t>> ys;
            for (int t = 0; t < T; ++t) {
                size_t m = 0;
                seen.clear();
                ys.clear();
                auto add = [&](Bits const& mask) {
                    uint64_t key = dpKey(t + 1);
                    for (auto& pr : seen) {
                        if (pr.first == key) { reachPool[pr.second] |= mask; return true; }
                    }
                    if (m >= poolN) return false;
                    save(dpPool[m]);
                    if (!dpPool[m].cp) return false;
                    reachPool[m] = mask;
                    seen.push_back({key, m});
                    ys.push_back({sim::player->getPosition().y, m});
                    ++m;
                    return true;
                };
                for (size_t i = 0; i < n; ++i) {
                    for (int w = 0; w < 2; ++w) {
                        if (sim::overBudget()) return false;
                        load(dpCur[i]);
                        St st = step(w != 0, t);
                        if (st == St::Timeout) return false;
                        if (st == St::Unknown) { escaped |= reachCur[i]; continue; } // reached something we don't simulate
                        if (st == St::Died) continue;
                        if (!add(reachCur[i])) return false;
                    }
                }
                if (t <= W && has(t)) {
                    if (sim::overBudget()) return false;
                    load(levels[0][t]);
                    St st = step(target, t);
                    Bits one; one.set(t);
                    if (st == St::Timeout) return false;
                    if (st == St::Unknown) escaped |= one;
                    else if (st == St::Alive && !add(one)) return false;
                }
                if (m > cap) {
                    // keep a spread of heights, extremes included
                    std::sort(ys.begin(), ys.end());
                    std::vector<char> keep(m, 0);
                    for (size_t j = 0; j < cap; ++j) keep[ys[cap > 1 ? j * (m - 1) / (cap - 1) : 0].second] = 1;
                    size_t k = 0;
                    for (size_t j = 0; j < m; ++j) {
                        if (!keep[j]) { lost |= reachPool[j]; continue; }
                        std::swap(dpCur[k], dpPool[j]);
                        reachCur[k] = reachPool[j];
                        ++k;
                    }
                    n = k;
                    if (needZero && lost.test(0)) return false;
                } else {
                    for (size_t j = 0; j < m; ++j) {
                        std::swap(dpCur[j], dpPool[j]);
                        reachCur[j] = reachPool[j];
                    }
                    n = m;
                }
                if (deadBy) {
                    Bits now = escaped;
                    for (size_t j = 0; j < n; ++j) now |= reachCur[j];
                    if (!now.test(0) && *deadBy < 0 && t >= 0) *deadBy = t;
                }
                if (n == 0 && t >= W) break; // nothing alive and no more inputs to add
            }
            alive = escaped;
            for (size_t j = 0; j < n; ++j) alive |= reachCur[j];
            out.assign(W + 1, Res::No);
            for (int d = 0; d <= W; ++d) {
                if (alive.test(d)) out[d] = Res::Yes;
                else if (lost.test(d) || !has(d)) out[d] = Res::Unknown;
            }
            return true;
        }

        bool has(int d) const { return ok && d >= 0 && d <= baseEnd; }

        // How long you last (ticks after d) if the input lands on tick d and
        // nothing else happens. kSurvived = the whole horizon after d.
        // -1 = unknown (time limit).
        int room(int d, bool target, bool tap = false) {
            prof::PhaseGuard _ph(prof::PhRoom);
            if (!has(d)) return -1;
            cut = false;
            end = d + horizon;
            int t = startAt(d, target, tap);
            if (t < 0) return cut ? -1 : 0;
            int death = probe(t);
            if (death < 0) return -1;
            return death == kSurvived ? kSurvived : death - d;
        }

        // v2.1.29 (Nathan, green orb): a press you keep holding fires the
        // first orb it reaches (cube, ball, robot, spider fire a held press
        // on overlap). Returns the tick that happens on, holding from tick
        // d for up to `len` ticks, or -1 (no orb, or a crash first).
        // savable(d, ..., last = this) then only allows clicks after it:
        // you can't take back an orb you were holding into.
        int orbFireTick(int d, int len) {
            prof::PhaseGuard _ph(prof::PhOrbFire);
            if (!has(d)) return -1;
            load(levels[0][d]);
            size_t before = sim::ringUses.size();
            sim::curTick = d;
            setButton(true);
            if (sim::ringUses.size() > before) return sim::ringUses[before];
            for (int u = d; u < d + len; ++u) {
                St st = step(true, u);
                if (sim::ringUses.size() > before) return sim::ringUses[before];
                if (st != St::Alive) break;
            }
            return -1;
        }

        // Can you still be saved (by later clicks at any timing, or orbs)
        // if the input lands on tick d? With `last`, the earliest follow-up
        // is last + 1 (defaults to the tick after the input).
        Res savable(int d, bool target, bool tap = false, int last = INT_MIN) {
            if (!has(d)) return Res::No;
            cut = false;
            if (sim::overBudget()) return Res::Unknown;
            end = d + horizon;
            int t = startAt(d, target, tap);
            if (t < 0) return cut ? Res::Unknown : Res::No;
            int followUps = sim::player->m_isDart ? kWaveFollowUps : kMaxFollowUps;
            int r = search(1, t, last == INT_MIN ? t : last, followUps);
            if (r == kSurvived) return Res::Yes;
            return cut ? Res::Unknown : Res::No;
        }

        // Like savable(), but also returns the follow-ups (tick, action) of a
        // way out, so the whole route can be traced. Starts a fresh memo so
        // the route found is complete.
        Res plan(int d, bool target, std::vector<std::pair<int, int>>& acts) {
            memo.clear();
            chain.clear();
            recording = true;
            Res r = savable(d, target);
            recording = false;
            acts = r == Res::Yes ? chain : std::vector<std::pair<int, int>>{};
            chain.clear();
            return r;
        }

        // Position before each tick (index = tick) of the input on tick d
        // followed by `acts`, up to `len` ticks or a crash.
        std::vector<CCPoint> follow(int d, bool target, std::vector<std::pair<int, int>> const& acts, int len) {
            prof::PhaseGuard _ph(prof::PhFollow);
            std::vector<CCPoint> out;
            if (!has(d)) return out;
            for (int u = 0; u < d; ++u) out.push_back(basePos[u]);
            load(levels[0][d]);
            bool want = target;
            size_t i = 0;
            for (int u = d; u < len; ++u) {
                while (i < acts.size() && acts[i].first <= u) {
                    want = acts[i].second != 0;
                    ++i;
                }
                // a re-press (action 2) lets go on the tick before
                bool w = want;
                if (i < acts.size() && acts[i].second == 2 && acts[i].first == u + 1) w = false;
                out.push_back(sim::player->getPosition());
                if (step(w, u) != St::Alive) break;
            }
            return out;
        }

        // Would the input on tick d leave the path exactly as it is for
        // `len` ticks ("yellow": e.g. a click in the air with no orb)? With
        // `tap`, the button goes back after one tick. `base` is the path with
        // no input, position before each tick from tick 0.
        bool inputChangesNothing(int d, bool target, bool tap, std::vector<CCPoint> const& base, int len) {
            prof::PhaseGuard _ph(prof::PhNoEffect);
            if (!has(d) || sim::overBudget()) return false;
            load(levels[0][d]);
            bool before = heldNow;
            if (before == target) return false;
            for (int u = d; u < d + len; ++u) {
                // Your path without the input ends (a crash) before we've
                // compared enough: that's not "changes nothing", it's red.
                if (u + 1 >= static_cast<int>(base.size())) return false;
                St st = step((u == d || !tap) ? target : before, u);
                if (st != St::Alive) return false;
                if (ccpDistance(sim::player->getPosition(), base[u + 1]) > 0.01f) return false;
            }
            return true;
        }

        // The path with the input on tick d and nothing else, `len` ticks
        // long, collecting the obstacles it passes near.
        Trace trace(int d, bool target, int len) {
            prof::PhaseGuard _ph(prof::PhTrace);
            Trace tr;
            if (!has(d)) return tr;
            for (int u = 0; u < d; ++u) { tr.pos.push_back(basePos[u]); tr.phys.push_back(basePhys[u]); }
            load(levels[0][d]);
            setButton(target);
            sim::collect = true;
            sim::killer = nullptr;
            sim::deathHow = "";
            for (int u = d; u < len; ++u) {
                tr.pos.push_back(sim::player->getPosition());
                tr.phys.push_back(sim::player->getPosition());
                St st = step(target, u);
                if (st == St::Died) { tr.death = u; break; }
                if (st != St::Alive) break;
            }
            sim::collect = false;
            return tr;
        }
    };
}
