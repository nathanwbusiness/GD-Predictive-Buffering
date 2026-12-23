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
#include <utility>
#include <memory>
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
    enum Phase { PhOther, PhBase, PhTrace, PhNoEffect, PhOrbFire, PhRoom, PhProbe, PhSearch, PhDp, PhReach, PhFollow, PhNext, kPhases };
    inline char const* const phaseNames[kPhases] = {"other", "base path", "trace", "changes-nothing check", "orb fire", "room", "probe", "search walk", "dp", "reach", "follow", "next click"};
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
    // > 0 only while the hidden player itself is being stepped or pressed.
    // (v2.1.33 used `running` for the toggle-orb filter, but your own click
    // is sent while the look-ahead is still alive, so it dropped your orb.)
    inline int hiddenBusy = 0;
    struct HiddenScope { HiddenScope() { ++hiddenBusy; } ~HiddenScope() { --hiddenBusy; } };
    inline bool died = false;
    inline bool unknown = false;       // touched something we don't simulate (dual portal, random teleport)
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

    // ---- time limit -------------------------------------------------------
#ifdef PIB_OFFLINE
    // tests/: time is counted in physics steps, so runs repeat exactly.
    struct Clock {
        using duration = std::chrono::nanoseconds;
        using time_point = std::chrono::time_point<std::chrono::steady_clock, duration>;
        static time_point now() { return time_point(duration(testgame::fakeNs)); }
    };
#else
    using Clock = std::chrono::steady_clock;
#endif
    inline Clock::time_point softDeadline, hardDeadline, clockStart;
    inline bool timedOut = false;
    inline int steps = 0;
    inline constexpr int kStepCap = 2000000;

    // softUs: no new runs start after this. hardUs: a run is abandoned.
    inline void startClock(long long softUs, long long hardUs) {
        auto now = Clock::now();
        clockStart = now;
        softDeadline = now + std::chrono::microseconds(softUs);
        hardDeadline = now + std::chrono::microseconds(hardUs);
        timedOut = false;
        steps = 0;
    }
    inline long long budgetUs() {
        return std::chrono::duration_cast<std::chrono::microseconds>(softDeadline - clockStart).count();
    }
    inline long long elapsedUs() {
        return std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - clockStart).count();
    }
    // Reading the clock costs as much as a fast tick, so not every time.
    inline int clockedAt = INT_MIN / 2;
    inline Clock::time_point clockedFor;
    inline bool wasOver = false;
    inline bool overBudget() {
        if (timedOut) return true;
        if (steps - clockedAt >= 4 || steps < clockedAt || clockedFor != softDeadline) {
            clockedAt = steps;
            clockedFor = softDeadline;
            wasOver = steps >= kStepCap || Clock::now() > softDeadline;
        }
        return wasOver;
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
    // The icon's turning (see endTick). The test game has none yet: it defines
    // PIB_STUB_ROTATION once it does.
#if !defined(PIB_OFFLINE) || defined(PIB_STUB_ROTATION)
#define PIB_HAS_ROTATION 1
#define PIB_TURN_FIELDS(X) \
    X(m_lastPlayerPos) X(m_rotationSpeed) X(m_rotateSpeed) X(m_isRotating) X(m_isBallRotating) X(m_ballSpinning)
#else
#define PIB_TURN_FIELDS(X)
#endif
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
    X(m_hasPlatformMomentum) X(m_platformMomentum) X(m_platformRideTime) \
    X(m_isOutOfBounds) X(m_fallStartY) X(m_isAccelerating) X(m_accelerationOrSpeed) X(m_lastPortalPos) X(m_lastActivatedPortal) \
    PIB_TURN_FIELDS(X)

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

    // What the game does to every player after each tick's collisions: it turns
    // the icon. That isn't only looks: anything turned by an angle that isn't a
    // multiple of 90 (portals, spikes, blocks) is tested against the player's
    // own turned box. A wave box on its corner reaches 2 units further than a
    // flat one, and the icon needs some 20 ticks to swing round after a click.
    // v2.3.3 and earlier left the hidden player's box at the angle you had when
    // you clicked, so at a turned gravity portal the tick it picked could be
    // one or two off (Nathan, Ashley Wave Trials).
    inline void endTick([[maybe_unused]] PlayerObject* p) {
#ifdef PIB_HAS_ROTATION
        p->m_lastRotation = p->getRotation();
        p->updateRotation(stepDt);
        p->m_lastPlayerPos = p->getPosition();
#endif
    }

    // ---- the level's side of a portal ---------------------------------------
    // In ship, ball, UFO, wave, spider and swing the game keeps you between a
    // floor and a ceiling. It works them out from three numbers it stores when
    // you enter the mode. The hidden player has its own copy: they are lent to
    // the game while the hidden player moves and put back right after.
    struct World {
        float height = 0.f;   // distance from floor to ceiling
        float centerY = 0.f;  // halfway between them
        bool free = false;    // free mode: no floor or ceiling
        bool operator==(World const&) const = default;
    };
    inline World world;
    struct WorldScope {
        World real;
        WorldScope() { real = swapIn(world); }
        ~WorldScope() { swapIn(real); }
        WorldScope(WorldScope const&) = delete;
        WorldScope& operator=(WorldScope const&) = delete;
        static World read() {
            auto& g = owner->m_gameState;
            return {g.m_lastModeHeight, g.m_flyCameraTargetY, g.m_isFreeMode};
        }
        static World swapIn(World const& w) {
            World old = read();
            auto& g = owner->m_gameState;
            g.m_lastModeHeight = w.height;
            g.m_flyCameraTargetY = w.centerY;
            g.m_isFreeMode = w.free;
            return old;
        }
    };

    inline float pendingSpeed = 0.f;   // a speed portal counts from the next tick on
    inline bool enteredWave = false;   // some path went through a wave portal

    // Portals that can be used again and again fire once per touch: again
    // only after a tick without contact.
    struct Contact { int id; int tick; };
    inline std::vector<Contact> contacts;

    // ---- game modes ---------------------------------------------------------
    inline GameObjectType modeOf(PlayerObject* p) {
        return p->m_isShip ? GameObjectType::ShipPortal : p->m_isBird ? GameObjectType::UfoPortal
             : p->m_isBall ? GameObjectType::BallPortal : p->m_isDart ? GameObjectType::WavePortal
             : p->m_isRobot ? GameObjectType::RobotPortal : p->m_isSpider ? GameObjectType::SpiderPortal
             : p->m_isSwing ? GameObjectType::SwingPortal : GameObjectType::CubePortal;
    }
    // The game's own mode switch (box size, speed halved, flags), no effects.
    inline void setMode(PlayerObject* p, GameObjectType mode) {
        p->switchedToMode(mode); // turns the other modes off
        switch (mode) {
            case GameObjectType::ShipPortal:   p->toggleFlyMode(true, true); break;
            case GameObjectType::UfoPortal:    p->toggleBirdMode(true, true); break;
            case GameObjectType::BallPortal:   p->toggleRollMode(true, true); break;
            case GameObjectType::WavePortal:   p->toggleDartMode(true, true); break;
            case GameObjectType::RobotPortal:  p->toggleRobotMode(true, true); break;
            case GameObjectType::SpiderPortal: p->toggleSpiderMode(true, true); break;
            case GameObjectType::SwingPortal:  p->toggleSwingMode(true, true); break;
            default: break;
        }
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

    enum class Kind { Ignore, Keep };

    // The speed a speed portal sets, or 0 if it isn't one.
    inline float speedOf(GameObject* o) {
        switch (o->m_objectID) {
            case 200: return 0.7f;
            case 201: return 0.9f;
            case 202: return 1.1f;
            case 203: return 1.3f;
            case 1334: return 1.6f;
            default: return 0.f;
        }
    }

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
            case GameObjectType::TeleportOrb:
            // Portals: the game finds the overlap, usePortal() does the rest.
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
            case GameObjectType::RegularSizePortal:
            case GameObjectType::MiniSizePortal:
            case GameObjectType::DualPortal:
            case GameObjectType::SoloPortal:
            case GameObjectType::TeleportPortal:
                return Kind::Keep;

            // Speed portals are triggers to the game. Everything else that
            // sits there (other triggers, mirror portals, coins) changes
            // nothing about how you move.
            case GameObjectType::Modifier:
                return speedOf(o) > 0.f ? Kind::Keep : Kind::Ignore;

            // The letter blocks: D lets the wave slide along blocks, H lets you
            // hit your head, J stops automatic jumps, S ends a dash, and one
            // turns gravity on landing. The game only sets a note on the
            // player that touches them. The force block (F) isn't simulated.
            case GameObjectType::Special:
                switch (o->m_objectID) {
                    case 1755: case 1813: case 1829: case 1859: case 2866: return Kind::Keep;
                    default: return Kind::Ignore;
                }

            default:
                return Kind::Ignore;
        }
    }

    // Would the game let the hidden player use this now? (canBeActivatedByPlayer,
    // without its note in the real level state.)
    inline bool canActivate(EnhancedGameObject* o) {
        if (!o->canMultiActivate(player->m_isPlatformer)) return !o->hasBeenActivatedByPlayer(player);
        for (auto& c : contacts) {
            if (c.id != o->m_uniqueID) continue;
            bool still = c.tick >= curTick - 1;
            c.tick = curTick;
            return !still;
        }
        contacts.push_back({o->m_uniqueID, curTick});
        return true;
    }

    // Floor and ceiling of the mode a portal puts you in.
    inline void enterMode(EffectGameObject* portal, GameObjectType mode) {
        world.free = portal->m_cameraIsFreeMode;
        float height = 0.f;
        switch (mode) {
            case GameObjectType::ShipPortal:
            case GameObjectType::UfoPortal:
            case GameObjectType::WavePortal:
            case GameObjectType::SwingPortal:  height = 300.f; break;
            case GameObjectType::BallPortal:   height = 240.f; break;
            case GameObjectType::SpiderPortal: height = 270.f; break;
            default: return; // cube and robot have no ceiling
        }
        if (world.free) return;
        float low = portal->getStartPos().y - height * 0.5f;
        if (!portal->m_cameraDisableGridSnap) low = std::floor(low / 30.f) * 30.f;
        world.height = height;
        world.centerY = std::max(90.f, low) + height * 0.5f;
    }

    // Teleport portals and orbs.
    inline void teleport(TeleportPortalObject* o) {
        auto* p = player;
        p->m_wasTeleported = true;
        GameObject* to = o->m_orangePortal;
        float yOffset = o->m_orangePortal ? o->m_orangePortal->getStartPos().y - o->getStartPos().y : o->m_teleportYOffset;
        if (!to && o->m_targetGroupID > 0) {
            auto* group = owner->getGroup(o->m_targetGroupID);
            int n = group ? static_cast<int>(group->count()) : 0;
            if (n > 1) { unknown = true; return; } // the game picks one at random
            if (n == 1) to = static_cast<GameObject*>(group->objectAtIndex(0));
        }
        if (to) {
            CCPoint from = p->getPosition(), pos;
            p->m_fallStartY = 0.f;
            if (o->m_objectID == 747) pos = CCPoint(from.x, o->getRealPosition().y + yOffset);
            else pos = to->getRealPosition();
            if (o->m_saveOffset) pos = pos + (from - o->getRealPosition());
            if (o->m_ignoreX) pos.x = from.x;
            if (o->m_ignoreY) pos.y = from.y;
            p->setPosition(pos);
        }
        if (o->m_gravityMode == 1) p->flipGravity(false, true);
        else if (o->m_gravityMode == 2) p->flipGravity(true, true);
        else if (o->m_gravityMode == 3) p->flipGravity(!p->m_isUpsideDown, true);

        // Which way the exit faces, for the speed it gives you.
        GameObject* face = to ? to : o;
        float angle = 0.f;
        if (to) {
            int id = to->m_objectID;
            angle = id == 38 || id == 747 || id == 749 || id == 2064 || id == 2902 ? 180.f : 90.f;
        }
        angle += (face->isFlipX() ? 180.f : 0.f) - face->getRotation();
        if (to) {
            p->m_lastPortalPos = to->getPosition();
            p->m_lastActivatedPortal = to;
            p->m_touchingGround = false;
            p->m_lastGroundedPos = CCPoint(0.f, 0.f);
        }
        if (o->m_redirectForceEnabled) {
            p->redirectPlayerForce(angle, o->m_redirectForceMod, o->m_redirectForceMin, o->m_redirectForceMax);
        } else if (o->m_staticForceEnabled) {
            if (o->m_staticForce == 0.f && !o->m_staticForceAdditive) {
                p->m_isAccelerating = false;
                p->m_yVelocity = 0.0;
            } else {
                float rad = angle * 0.0174532925f;
                double y = (p->m_isSideways ? std::cos(rad) : std::sin(rad)) * o->m_staticForce;
                p->m_isAccelerating = true;
                p->m_yVelocity = o->m_staticForceAdditive ? p->m_yVelocity + y : y;
            }
        }
        if (o->m_snapGround) p->m_lastGroundedPos = p->getPosition();
        if (o->m_redirectDash && p->m_isDashing) unknown = true; // a turned dash isn't followed
    }

    inline bool isPortal(GameObject* o) {
        switch (o->m_objectType) {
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
            case GameObjectType::RegularSizePortal:
            case GameObjectType::MiniSizePortal:
            case GameObjectType::DualPortal:
            case GameObjectType::SoloPortal:
            case GameObjectType::TeleportPortal:
                return true;
            default:
                return false;
        }
    }

    // The hidden player goes through a portal. The same player functions the
    // game calls, without its effects, sounds, camera and level changes.
    // Some levels use portals as traps: rings of green cube portals around
    // saws that a wave has to steer between (Ashley Wave Trials 2 at 79%).
    // You can go on living as a cube there, but you can't steer anymore. A
    // portal you're meant to take isn't followed by another one to the same
    // mode a few blocks on, unless a portal to some other mode lies between.
    struct ModePortal { float x; GameObjectType type; };
    inline std::vector<ModePortal> modePortals; // the level's, from left to right
    inline GJBaseGameLayer* portalsOf = nullptr;
    inline unsigned portalsAt = 0;              // how many objects the level had
    inline constexpr float kTrapNear = 90.f, kTrapFar = 360.f;

    inline bool isModePortal(GameObjectType t) {
        switch (t) {
            case GameObjectType::ShipPortal: case GameObjectType::CubePortal: case GameObjectType::BallPortal: case GameObjectType::UfoPortal:
            case GameObjectType::WavePortal: case GameObjectType::RobotPortal: case GameObjectType::SpiderPortal: case GameObjectType::SwingPortal: return true;
            default: return false;
        }
    }

    // What a portal out of the wave means for the look-ahead: getting through,
    // a crash if it looks like a trap, or always a crash (see pickWave).
    enum class Leaving { Fine, NotIntoTraps, Never };
    inline Leaving leaving = Leaving::NotIntoTraps;
    inline bool leftWave = false, leftIntoTrap = false; // some path took one, one that looks like a trap

    inline void findModePortals() {
        unsigned const n = owner->m_objects ? owner->m_objects->count() : 0;
        if (portalsOf == owner && portalsAt == n) return;
        portalsOf = owner;
        portalsAt = n;
        modePortals.clear();
        for (unsigned i = 0; i < n; ++i) {
            auto* o = static_cast<GameObject*>(owner->m_objects->objectAtIndex(i));
            if (o && isModePortal(o->m_objectType)) modePortals.push_back({o->getStartPos().x, o->m_objectType});
        }
        std::sort(modePortals.begin(), modePortals.end(), [](auto& a, auto& b) { return a.x < b.x; });
    }

    inline bool isTrap(EffectGameObject* o) {
        findModePortals();
        float const x = o->getStartPos().x;
        auto const here = std::lower_bound(modePortals.begin(), modePortals.end(), x, [](auto& a, float v) { return a.x < v; }) - modePortals.begin();
        auto another = [&](std::ptrdiff_t i, int step) {
            for (; i >= 0 && i < std::ssize(modePortals); i += step) {
                float const away = std::abs(modePortals[i].x - x);
                if (away > kTrapFar || modePortals[i].type != o->m_objectType) return false;
                if (away >= kTrapNear) return true;
            }
            return false;
        };
        return another(here, 1) || another(here - 1, -1);
    }

    // The hidden wave flies into a portal to another mode: is that a crash?
    inline bool noWayOut(EffectGameObject* o) {
        bool const trap = isTrap(o);
        leftWave = true;
        leftIntoTrap |= trap;
        return leaving == Leaving::Never || (trap && leaving == Leaving::NotIntoTraps);
    }

    inline void usePortal(EffectGameObject* o) {
        auto* p = player;
        bool dual = owner->m_gameState.m_isDualMode;
        auto type = static_cast<GameObjectType>(o->m_objectType);
        switch (type) {
            case GameObjectType::InverseGravityPortal:
            case GameObjectType::NormalGravityPortal:
            case GameObjectType::GravityTogglePortal:
            case GameObjectType::RegularSizePortal:
            case GameObjectType::MiniSizePortal:
                p->m_lastPortalPos = o->getPosition();
                p->m_lastActivatedPortal = o;
                if (type == GameObjectType::RegularSizePortal) p->togglePlayerScale(false, true);
                else if (type == GameObjectType::MiniSizePortal) p->togglePlayerScale(true, true);
                else p->flipGravity(type == GameObjectType::InverseGravityPortal ||
                    (type == GameObjectType::GravityTogglePortal && !p->m_isUpsideDown), true);
                break;
            case GameObjectType::TeleportPortal:
                if (auto* t = typeinfo_cast<TeleportPortalObject*>(o)) teleport(t);
                break;
            case GameObjectType::DualPortal:
                unknown = true; // a second player appears: not followed
                break;
            case GameObjectType::SoloPortal:
                if (dual) unknown = true;
                break;
            default:
                // In dual the floor and ceiling depend on both players.
                if (dual) { unknown = true; break; }
                if (p->m_isDart && type != GameObjectType::WavePortal && noWayOut(o)) {
                    if (!died) { killer = o; deathPos = p->getPosition(); deathHow = "a trap portal"; }
                    died = true;
                    break;
                }
                if (type == GameObjectType::WavePortal) enteredWave = true;
                enterMode(o, type);
                p->m_lastPortalPos = o->getPosition();
                p->m_lastActivatedPortal = o;
                setMode(p, type);
                break;
        }
        if (!o->canMultiActivate(p->m_isPlatformer) && !wasUsed(o)) used.push_back(o);
    }
}

#include "fast.hpp"

namespace look {
    using sim::kSurvived;
    using fast::cur;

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

    // The hidden player as a full tick left it.
    struct Heavy {
        PlayerCheckpoint* cp = nullptr;
        sim::Extras ex; // what the checkpoint doesn't keep
        std::vector<GameObject*> used; // orbs, pads, portals and blocks used up by then
        std::vector<int> rings;
        std::vector<CCObject*> touching;
        // What portals change.
        uint8_t mode = fast::Cube;
        float size = 1.f, speed = 0.9f;
        sim::World world;
        std::vector<sim::Contact> contacts;
        int users = 0;
    };

    // Snapshots (v2.4.0). A fast tick changes only the small struct `cur`, so
    // a snapshot is that struct plus the number of the last Heavy it builds
    // on. The hidden player itself is only brought up to date (`bringUp`)
    // when the game's own code has to run.
    inline std::vector<Heavy*> heavies;
    inline std::vector<int> freeHeavies;
    inline constexpr int kUnsaved = -1; // a full tick's result, only in the player itself
    inline int curBase = kUnsaved;      // what `cur` builds on
    inline int inPlayer = kUnsaved;     // what the player's heavy state is (-2: nothing useful)
    inline bool upToDate = true;        // the player is exactly `cur`

    inline void useHeavy(int i) { if (i >= 0) ++heavies[i]->users; }
    inline void dropHeavy(int i) { if (i >= 0 && --heavies[i]->users == 0) freeHeavies.push_back(i); }
    inline void setBase(int i) {
        if (i == curBase) return;
        useHeavy(i);
        dropHeavy(curBase);
        curBase = i;
        fast::spent = i >= 0 ? &heavies[i]->used : &sim::used;
    }

    struct Snap {
        fast::Lite l;
        int base = kUnsaved;
        Snap() = default;
        Snap(Snap const&) = delete;
        Snap& operator=(Snap const&) = delete;
        Snap(Snap&& o) noexcept : l(o.l), base(std::exchange(o.base, kUnsaved)) {}
        Snap& operator=(Snap&& o) noexcept { l = o.l; std::swap(base, o.base); return *this; }
        ~Snap() { dropHeavy(base); }
    };

    enum class St { Alive, Died, Unknown, Timeout };
    inline CCPoint here() { return CCPoint(cur.x, cur.y); }
#ifdef PIB_OFFLINE
    // tests/ count time in physics steps; what isn't one is charged here
    // (measured, rounded up).
    inline constexpr int kTickNs = 200, kLiteNs = 30;
#endif

    inline std::vector<std::vector<Snap>> levels; // snapshot buffers, one per search depth (0 = base path)

    inline Snap& snapAt(int level, int i) {
        if (static_cast<int>(levels.size()) <= level) levels.resize(level + 1);
        auto& v = levels[level];
        if (static_cast<int>(v.size()) <= i) v.resize(i + 1);
        return v[i];
    }

    // Frontier buffers for the exact wave search (Engine::dp).
    inline std::vector<Snap> dpCur, dpNxt, dpPool;

    inline void releaseSnaps() {
        levels.clear();
        dpCur.clear(); dpNxt.clear(); dpPool.clear();
        setBase(kUnsaved);
        for (auto* h : heavies) { if (h->cp) h->cp->release(); delete h; }
        heavies.clear();
        freeHeavies.clear();
        inPlayer = -2;
    }

    // The player's state as a full tick left it -> a Heavy.
    inline int saveHeavy() {
        prof::Scope _p(prof::Save);
        int i;
        if (freeHeavies.empty()) { i = static_cast<int>(heavies.size()); heavies.push_back(new Heavy()); }
        else { i = freeHeavies.back(); freeHeavies.pop_back(); }
        if (inPlayer == i) inPlayer = -2;
        auto& s = *heavies[i];
        if (!s.cp) {
            s.cp = new PlayerCheckpoint(); // starts with one reference, ours
            if (!s.cp->init()) { s.cp->release(); s.cp = nullptr; }
        }
        auto* p = sim::player;
        if (s.cp) { prof::Scope _a(prof::SvCp); p->saveToCheckpoint(s.cp); }
        { prof::Scope _b(prof::SvExtra); s.ex.grab(p); }
        s.used = sim::used;
        s.rings = sim::ringUses;
        s.mode = fast::modeOf(p);
        s.size = p->m_vehicleSize;
        s.speed = p->m_playerSpeed;
        s.world = sim::world;
        s.contacts = sim::contacts;
        s.touching.clear();
        if (auto* arr = sim::player->m_touchingRings)
            for (unsigned k = 0; k < arr->count(); ++k) s.touching.push_back(arr->objectAtIndex(k));
        return i;
    }

    inline void loadHeavy(Heavy const& s) {
        prof::Scope _p(prof::Load);
        auto* p = sim::player;
        sim::HiddenScope _hs;
        // Back through any portals first, without effects. A checkpoint can't
        // do it: loading a cube one leaves a ship a ship, and a size or speed
        // that changes flashes the screen.
        if (p->m_vehicleSize != s.size) p->togglePlayerScale(s.size != 1.f, true);
        if (p->m_playerSpeed != s.speed) p->updateTimeMod(s.speed, true);
        if (fast::modeOf(p) != s.mode) sim::setMode(p, fast::typeOf(s.mode));
        sim::world = s.world;
        sim::contacts = s.contacts;
        sim::pendingSpeed = 0.f;
        auto* lastPortal = sim::owner->m_gameState.m_lastActivatedPortal1; // the load may overwrite it
        // In the editor the game has no PlayLayer, and loading a checkpoint
        // in any mode but cube reads it (crash, v2.1.7). Lend it the editor
        // for this call: it only uses the shared game-layer parts.
        auto* gm = GameManager::get();
        bool lend = gm && !gm->m_playLayer && sim::owner;
        if (lend) gm->m_playLayer = reinterpret_cast<PlayLayer*>(sim::owner);
        if (s.cp) { prof::Scope _a(prof::LdCp); p->loadFromCheckpoint(s.cp); }
        if (lend) gm->m_playLayer = nullptr;
        sim::owner->m_gameState.m_lastActivatedPortal1 = lastPortal;
        // A checkpoint doesn't keep the press state, dash, slope and timers:
        // put them back as they were. (v2.1.4 to v2.1.25 pressed the button
        // again instead, which could fire an orb or jump that you never did.)
        { prof::Scope _b(prof::LdExtra); s.ex.put(p); }
        prof::Scope _c(prof::LdRest);
        sim::clearLogs(p);
        sim::used = s.used;
        sim::ringUses = s.rings;
        if (auto* arr = p->m_touchingRings) {
            arr->removeAllObjects();
            for (auto* o : s.touching) arr->addObject(o);
        }
    }

    inline void save(Snap& s) {
        if (curBase == kUnsaved) {
            int i = saveHeavy();
            setBase(i);
            inPlayer = i;
        }
        if (s.base != curBase) { useHeavy(curBase); dropHeavy(s.base); s.base = curBase; }
        s.l = cur;
#ifdef PIB_OFFLINE
        testgame::fakeNs += kLiteNs;
#endif
    }

    inline void load(Snap const& s) {
        setBase(s.base);
        cur = s.l;
        upToDate = false;
        sim::died = false;
        sim::unknown = false;
#ifdef PIB_OFFLINE
        testgame::fakeNs += kLiteNs;
#endif
    }

    // Makes the hidden player match `cur`, for the game's own code.
    inline void bringUp() {
        if (upToDate) return;
        sim::HiddenScope _hs;
        if (inPlayer != curBase) { loadHeavy(*heavies[curBase]); inPlayer = curBase; }
        auto* p = sim::player;
        fast::write(p);
        p->m_maybeIsColliding = false;
        p->m_isDead = false;
        upToDate = true;
    }
    // The game's code changed the player: read it back.
    inline void readBack(bool held, int since) {
        setBase(kUnsaved);
        inPlayer = kUnsaved;
        upToDate = true;
        fast::read(sim::player, held, since);
    }

    inline void setButton(bool want) {
        if (want == cur.held) return;
        if (!fast::off[cur.mode] && fast::button(cur, want)) { upToDate = false; return; }
        bringUp();
        {
            sim::HiddenScope _hs;
            sim::WorldScope _ws;
            if (want) sim::player->pushButton(PlayerButton::Jump);
            else sim::player->releaseButton(PlayerButton::Jump);
            readBack(want, sim::curTick - 1);
        }
    }

    // One tick by the game's own code.
    inline void fullTick(int t) {
        bringUp();
        fast::Lite was = cur;
        {
            sim::HiddenScope _hs;
            sim::WorldScope _ws;
            sim::beginTick(sim::player);
            sim::player->m_maybeIsColliding = false;
            {
                prof::Scope _p(prof::Step);
                { prof::Scope _u(prof::StepUpd); sim::player->update(sim::stepDt); }
                { prof::Scope _c(prof::StepCol); sim::owner->checkCollisions(sim::player, sim::stepDt, false); }
            }
            if (!sim::died) sim::endTick(sim::player);
            // The game applies a speed portal at the start of the next tick,
            // before your input: the same as at the end of this one.
            if (sim::pendingSpeed > 0.f) {
                sim::player->updateTimeMod(sim::pendingSpeed, true);
                sim::pendingSpeed = 0.f;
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
            readBack(cur.held, t);
        }
        if (!sim::died && !sim::unknown) fast::findRoll(was);
        ++fast::fullTicks;
    }

    inline int sinceClock = 0; // work since the clock was last read

    inline St step(bool want, int t) {
        sim::curTick = t;
        setButton(want);
        ++sim::steps;
        if (prof::inDecision) ++prof::phaseSteps[prof::phase];
        bool quick = false;
        if (!sim::died && !fast::off[cur.mode] && fast::ready(cur)) { // (a spider can die in its jump)
            fast::Lite mine = cur;
            auto did = fast::tick(mine, sim::stepDt, sim::stepDt / 60.0); // stepDt is in 1/60 s units
            if (did != fast::Did::Not) {
                bool dies = did == fast::Did::Died;
                if (fast::due(mine.mode, fast::wayOf(cur, mine, did))) { // self-check: both ways, and the game's result counts
                    fast::Lite was = cur;
                    fullTick(t);
                    if (!sim::unknown) fast::judge(was, mine, !sim::died, dies);
                    sinceClock += 16;
                    if (sim::died) return St::Died;
                    return sim::unknown ? St::Unknown : St::Alive;
                }
                quick = true;
                cur = mine;
                if (dies) {
                    sim::died = true;
                    sim::killer = fast::killer;
                    sim::deathPos = CCPoint(cur.x, cur.y);
                    sim::deathHow = "";
                }
            }
        }
        if (quick) {
            upToDate = false;
            ++fast::quickTicks;
#ifdef PIB_OFFLINE
            testgame::fakeNs += kTickNs;
#endif
        } else {
            fullTick(t);
        }
        sinceClock += quick ? 1 : 16;
        if (sinceClock >= 128) {
            sinceClock = 0;
            if (sim::Clock::now() > sim::hardDeadline) { sim::timedOut = true; return St::Timeout; }
        }
        if (sim::died) return St::Died;
        if (sim::unknown) return St::Unknown;
        return St::Alive;
    }

    inline bool touchingOrb() { return cur.rings > 0; }

    template <class T> uint64_t bitsOf(T v) {
        uint64_t out = 0;
        std::memcpy(&out, &v, sizeof(T) < sizeof(out) ? sizeof(T) : sizeof(out));
        return out;
    }

    // What the hidden player did lately that still changes what it can do: a
    // flip or mode change a moment ago (the game forgives block hits after
    // one), a robot's jump, orbs and pads since the press. Paths that meet in
    // the same place but differ in these don't go on the same. The rest
    // (portals touched, orbs spent, a dash, a slope) is in cur.hk.
    template <class F> void mixRecent(F const& mix) {
        auto& l = cur;
        uint64_t f = l.pad | l.wasPad << 1 | (l.ring && l.jump) << 2;
        // Rising and boosted mean nothing in wave, where they'd only keep
        // equal paths apart.
        if (l.mode != fast::Dart) f |= l.rising << 3 | l.accel << 4 | l.fallen << 5 | l.flipLanded << 6;
        mix(f);
        auto lately = [&](double when, double secs) { return when > 0.0 && l.time - when < secs ? bitsOf(when) : 0; };
        uint64_t const flip = lately(l.flipT, 0.25), mode = lately(l.modeT, 0.25), spid = lately(l.spidT, 0.1);
        if (flip | mode | spid) { mix(flip); mix(mode); mix(spid); }
        if (l.mode == fast::Robot) mix(bitsOf(l.boost));
        mix(l.hk);
    }

    // Everything that decides the hidden player's future on tick t.
    inline uint64_t stateKey(int t) {
#ifdef PIB_OFFLINE
        testgame::fakeNs += kLiteNs;
#endif
        auto& l = cur;
        uint64_t h = 0xcbf29ce484222325ull;
        auto mix = [&](uint64_t v) { h ^= v + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2); };
        mix(static_cast<uint64_t>(t));
        mix(bitsOf(l.x) << 32 | bitsOf(l.y));
        mix(bitsOf(l.yv));
        mix(static_cast<uint64_t>(l.held | l.ground << 1 | l.up << 2 | l.jump << 3 | l.touching << 4 | l.pressRing << 5 | l.stRing << 6 | l.stJump << 7));
        mixRecent(mix);
        return h;
    }

    // Like stateKey, but positions are rounded to 1/8 unit, so paths that end
    // up in the same place by different routes (wave: the same number of ups
    // and downs, in another order) merge despite float rounding.
    inline uint64_t dpKey(int t) {
#ifdef PIB_OFFLINE
        testgame::fakeNs += kLiteNs;
#endif
        auto& l = cur;
        uint64_t h = 0xcbf29ce484222325ull;
        auto mix = [&](uint64_t v) { h ^= v + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2); };
        auto q = [](double v) { return static_cast<uint64_t>(static_cast<int64_t>(std::llround(v * 8.0))); };
        mix(static_cast<uint64_t>(t));
        mix(q(l.x));
        mix(q(l.y));
        mix(q(l.yv));
        uint64_t f = l.held | l.ground << 1 | l.up << 2 | l.touching << 3;
        // Other modes than wave (past a portal): the press itself matters.
        if (l.mode != fast::Dart) f |= l.jump << 4 | l.pressRing << 5 | l.stRing << 6 | l.stJump << 7;
        mix(f);
        mixRecent(mix);
        return h;
    }

    // Press timings on orbs strictly between lo and hi.
    inline std::vector<int> orbCandidates(std::vector<int> orbs, int lo, int hi) {
        if (orbs.empty()) return {};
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

    // A list lent from one search to the next, so that it's only allocated once.
    template <class T> struct Lent {
        static inline std::vector<std::vector<T>> spare;
        std::vector<T> v;
        Lent() { if (!spare.empty()) { v = std::move(spare.back()); spare.pop_back(); } }
        ~Lent() { v.clear(); spare.push_back(std::move(v)); }
        Lent(Lent const&) = delete;
        Lent& operator=(Lent const&) = delete;
    };

    // State -> what's known about it. A plain table that's emptied by counting
    // up a number and lent from one look-ahead to the next: the standard map
    // made a little allocation for every state and cost more than the ticks
    // themselves.
    template <class T> class StateMap {
        struct Slot { uint64_t key; uint32_t gen; T value; };
        struct Table { std::vector<Slot> slots; uint32_t gen = 0; };
        static inline std::vector<std::unique_ptr<Table>> spare;
        std::unique_ptr<Table> t;
        size_t used = 0;

        static size_t place(uint64_t k, size_t mask) { return static_cast<size_t>((k * 0x9e3779b97f4a7c15ull) >> 32) & mask; }
        // The slot of this key, or the empty one where it goes.
        Slot& slot(uint64_t k) {
            size_t const mask = t->slots.size() - 1;
            size_t i = place(k, mask);
            while (t->slots[i].gen == t->gen && t->slots[i].key != k) i = (i + 1) & mask;
            return t->slots[i];
        }
        void refill(size_t size, auto&& keep) {
            std::vector<Slot> old = std::move(t->slots);
            uint32_t const was = t->gen;
            t->slots.assign(size, Slot{0, 0, T{}});
            t->gen = 1;
            used = 0;
            for (auto& o : old) if (o.gen == was && keep(o.value)) { slot(o.key) = Slot{o.key, 1, o.value}; ++used; }
        }

    public:
        StateMap() {
            if (spare.empty()) { t = std::make_unique<Table>(); t->slots.assign(4096, Slot{0, 0, T{}}); }
            else { t = std::move(spare.back()); spare.pop_back(); }
            clear();
        }
        ~StateMap() { spare.push_back(std::move(t)); }
        StateMap(StateMap const&) = delete;
        StateMap& operator=(StateMap const&) = delete;

        void clear() {
            used = 0;
            if (++t->gen == 0) { for (auto& s : t->slots) s.gen = 0; t->gen = 1; }
        }
        T const* find(uint64_t k) { auto& s = slot(k); return s.gen == t->gen ? &s.value : nullptr; }
        void set(uint64_t k, T const& v) {
            if ((used + 1) * 2 > t->slots.size()) refill(t->slots.size() * 2, [](T const&) { return true; });
            auto& s = slot(k);
            if (s.gen != t->gen) { s.gen = t->gen; s.key = k; ++used; }
            s.value = v;
        }
        void keepOnly(auto&& keep) { refill(t->slots.size(), keep); }
    };

    // One decision's look-ahead. Holds the hidden player from construction
    // to destruction. The base path is "you don't change anything": the
    // button stays as the game has it now.
    // Holding a ship level: is the button down on this tick? It aims to be at
    // height `y` in kSteerTicks ticks.
    inline constexpr double kSteerTicks = 12, kSteerFastest = 3; // the second: speed towards it, at most
    inline constexpr int kSteerRest = 2; // ticks between two changes, at least
    inline bool steer(double y, double at, double speed, bool upsideDown) {
        double const want = std::clamp((y - at) / (0.225 * kSteerTicks), -kSteerFastest, kSteerFastest);
        return (speed < want) != upsideDown;
    }

    // Shortest click counted on in wave (ticks), and whether that goes for
    // every mode. From the settings.
    inline int defaultGap = 8;
    inline bool defaultLimitAll = false;

    struct Engine {
        bool ok = false;
        bool startHeld = false;
        bool startWave = false;    // you're in wave now
        int baseEnd = -1;          // last tick with a base snapshot
        int baseDeath = kSurvived; // the base path dies here
        std::vector<CCPoint> basePos;
        std::vector<CCPoint> basePhys;
        int horizon = kHorizon;    // ticks after an input that count as surviving
        int end = 0;               // ticks past this count as surviving (current question)
        bool cut = false;          // the last answer was cut short by the time limit
        StateMap<RunEnd> runEnd; // state -> how its no-change run ends
        StateMap<Known> memo; // state -> best result of a full search
        bool recording = false;                   // plan(): note the follow-ups that work
        std::vector<std::pair<int, int>> chain;   // (tick, action) of the follow-ups found

        Engine(GJBaseGameLayer* gl, PlayerObject* p, bool held, int window, int h = kHorizon)
            : startHeld(held), horizon(h) {
            if (!p || !sim::ensure(gl)) return;
            sim::running = true;
            sim::died = false;
            sim::unknown = false;
            sim::source = p;
            sim::used.clear();
            sim::ringUses.clear();
            sim::curTick = 0;
            sim::world = sim::WorldScope::read();
            sim::pendingSpeed = 0.f;
            // Portals you're touching right now don't fire again.
            sim::contacts.clear();
            for (auto const& [who, when] : gl->m_gameState.m_activatedObjectIDs)
                if (who.second == p->m_uniqueID && when + 2 >= static_cast<int>(gl->m_gameState.m_commandIndex))
                    sim::contacts.push_back({who.first, -1});
            {
                sim::HiddenScope _hs;
                sim::copyState(p);
                if (float v = gl->m_gameState.m_timeModRelated; v > 0.f) sim::player->updateTimeMod(v, true);
            }
            bool heldNow = false;
            sim::player->m_holdingButtons[static_cast<int>(PlayerButton::Jump)] = false;
            // Your button is already held: copy that as it is (copyState
            // brought the press state along). Pressing it again could fire an
            // orb you already used, jump, or make a spider teleport again.
            if (held) {
                sim::player->m_holdingButtons[static_cast<int>(PlayerButton::Jump)] = true;
                heldNow = true;
            }
            if (auto* arr = sim::player->m_touchingRings) {
                arr->removeAllObjects();
                if (p->m_touchingRings) arr->addObjectsFromArray(p->m_touchingRings);
            }
            {
                sim::WorldScope _ws;
                fast::limits.set = false;
                fast::shape.mode = 255;
                readBack(heldNow, -1);
                fast::startIndex(cur.x);
                fast::lookForTurned(cur.x);
            }
            startWave = p->m_isDart;
            ok = true;
            end = window + horizon;
            prof::PhaseGuard _ph(prof::PhBase);
            for (int u = 0; u <= window; ++u) {
                save(snapAt(0, u));
                basePos.push_back(here());
                basePhys.push_back(here());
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
            sim::contacts.clear();
            sim::source = nullptr;
            sim::running = false;
        }
        Engine(Engine const&) = delete;
        Engine& operator=(Engine const&) = delete;

        // Wave: a way out that needs a micro click doesn't count (Nathan's
        // interview, v2.7.0): every press and every let-go in it lasts at
        // least `waveGap` ticks. In the other modes any click counts.
        static constexpr int kAnyGap = 1;
        static constexpr int kLongAgo = -100000; // `last` when it doesn't matter
        int waveGap = defaultGap;
        bool limitAll = defaultLimitAll; // in the other modes too
        bool gapUsed = false; // did that limit come into play?

        // From here on, micro clicks count too.
        void allowQuickClicks() {
            waveGap = kAnyGap;
            memo.clear();
            runEnd.clear(); // it has what clicks past a portal can do
        }

        // The first tick the button may change on after the input on `last`.
        // Call it where the search starts.
        int soonest(int last) {
            if (cur.mode != fast::Dart && !limitAll) return last + kAnyGap;
            gapUsed = true;
            return last + waveGap;
        }

        // Look at it all again with another rule for portals out of the wave.
        void setLeaving(sim::Leaving how) {
            sim::leaving = how;
            memo.clear();
            runEnd.clear();
        }

        // How many ticks the button can wait with the player still a wave.
        int waveUntil() {
            for (int d = 0; d <= baseEnd; ++d)
                if (levels[0][d].l.mode != fast::Dart) return d - 1;
            return baseEnd;
        }

        uint64_t memoKey(uint64_t k, int lo, int u) {
            int cooldown = std::max(0, lo - u);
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

        // Past a portal that ends wave mode, "the button stays as it is" says
        // nothing about you any more: holding on in a ship or cube isn't what
        // you'd do. What counts there is whether any clicks get you through
        // to tick `until`. Returns kSurvived, the latest crash, or -1 (out of
        // time). The hidden player is on tick t, just through the portal.
        static constexpr int kAfterPortal = 72;   // ticks looked at past the portal, at least
        static constexpr int kPortalLevel = 24;   // snapshot buffers of its own
        bool inAfter = false;
        static int last(int t, int need) { return t + std::max(need, kAfterPortal); }
        int afterPortal(int t, int until) {
            int oldEnd = end;
            bool oldRec = recording;
            end = until;
            inAfter = true;
            recording = false;
            int r = search(kPortalLevel, t, kLongAgo, kMaxFollowUps);
            recording = oldRec;
            inAfter = false;
            end = oldEnd;
            if (r != kSurvived && cut) return -1;
            return r;
        }

        // The no-change run from here (tick t): the tick it dies, or kSurvived.
        // -1 if cut off by the time limit.
        int probe(int t) {
            prof::PhaseGuard _ph(prof::PhProbe);
            Lent<uint64_t> lent;
            auto& keys = lent.v;
            int death = kSurvived;
            bool held = cur.held;
            bool wave = startWave && !inAfter && (cur.mode == fast::Dart);
            for (int u = t; u < end; ++u) {
                uint64_t k = stateKey(u);
                RunEnd const* known = runEnd.find(k);
                if (known) {
                    int dd = known->death;
                    if (dd != kSurvived) { death = dd < end ? dd : kSurvived; break; }
                    if (known->reach >= end) { death = kSurvived; break; }
                }
                keys.push_back(k);
                St st = step(held, u);
                if (st == St::Died) { death = u; break; }
                if (st == St::Timeout) { cut = true; return -1; }
                if (st == St::Unknown) break;
                if (wave && cur.mode != fast::Dart) {
                    if (u + 1 < end) death = afterPortal(u + 1, end);
                    if (death < 0) return -1;
                    break;
                }
            }
            for (auto k : keys) runEnd.set(k, {death, end});
            return death;
        }

        // Full search from the current state (tick t0, last input on `last`).
        // Returns kSurvived or the latest death reached.
        // The tries before a crash are spaced out further back (kOffsets).
        // Above 0: also try every this many ticks all along the path.
        int every = 0;
        static constexpr int kRobotJump[] = {4, 8, 12, 17, 24, 34, 46, 60}; // ticks into a robot jump; it can rise for 60
        static constexpr int kLookAgainEvery = 2;
        struct Cand { int k; int act; int death; };

        int search(int level, int t0, int last, int depthLeft) {
            prof::PhaseGuard _ph(prof::PhSearch);
            bool held = cur.held;
            int const lo = std::max(t0, soonest(last));
            int n = 0, s = kSurvived, tail = -1, mergeAt = INT_MAX;
            Lent<int> lentOrbs;
            Lent<uint64_t> lentKeys, lentPlain;
            auto& orbs = lentOrbs.v;
            auto& keys = lentKeys.v;
            auto& plain = lentPlain.v;
            for (int u = t0; u < end; ++u) {
                uint64_t k = stateKey(u);
                uint64_t mk = memoKey(k, lo, u);
                Known const* known = memo.find(mk);
                bool valid = known && (known->best == kSurvived
                    ? known->reach >= end
                    : (known->depth >= depthLeft && known->reach <= end));
                if (valid) {
                    mergeAt = u; tail = known->best; s = known->death;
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
            if (!cut) for (auto k : plain) runEnd.set(k, {s, end});
            if (tail == kSurvived || (tail < 0 && s == kSurvived)) {
                for (auto mk : keys) memo.set(mk, {kSurvived, kSurvived, depthLeft, end});
                return kSurvived;
            }
            int best = std::max(s, tail);
            Lent<std::pair<int, int>> lentResults;
            auto& results = lentResults.v; // tick, best from that follow-up

            int stop = std::min(s, mergeAt); // candidates before this have snapshots
            if (depthLeft > 0 && !sim::overBudget()) {
                Lent<Cand> lentCands;
                auto& cands = lentCands.v;
                auto add = [&](int k, int act) {
                    if (k < t0 || k >= stop) return;
                    if (act == 2 && k <= lo) return;
                    for (auto& c : cands) if (c.k == k && c.act == act) return;
                    cands.push_back({k, act, 0});
                };
                // Wave gaps often need one exact tick: try every tick in the
                // last stretch before the crash, closest first, then spaced out.
                if (cur.mode == fast::Dart) {
                    for (int k = s - 1; k >= lo && k >= s - kDenseTicks; --k) add(k, held ? 0 : 1);
                }
                for (int off : kOffsets) {
                    int k = s - off;
                    if (k < lo) break;
                    add(k, held ? 0 : 1);
                }
                add(lo, held ? 0 : 1);
                // Robot: when you let go sets how high it jumps, so that's
                // worth trying all through the jump, however far the crash.
                if (held && (cur.mode == fast::Robot)) for (int off : kRobotJump) add(lo + off, 0);
                if (every > 0) for (int k = lo + every; k < s; k += every) add(k, held ? 0 : 1);
                for (int k : orbCandidates(orbs, lo - 1, stop)) {
                    bool heldThen = levels[level][k - t0].l.held;
                    add(k, heldThen ? 2 : 1);
                }
                // Plain runs first, then search the ones that live longer, best first.
                for (auto& c : cands) {
                    if (sim::overBudget()) { cut = true; break; }
                    if (!apply(level, t0, c.k, c.act)) { c.death = -1; continue; }
                    c.death = probe(c.k);
                    if (c.death == kSurvived) {
                        if (recording) chain.push_back({c.k, c.act});
                        for (auto mk : keys) memo.set(mk, {kSurvived, kSurvived, depthLeft, end});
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
                        for (auto mk : keys) memo.set(mk, {kSurvived, kSurvived, depthLeft, end});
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
                    memo.set(keys[i], {suffix, s, depthLeft, end});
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
                        seen.push_back(key);
                        ys.push_back({cur.y, m});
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

        // Reach (v2.1.28): for every tick d in 0..W at once, is there ANY
        // way to stay alive (holding or letting go on every tick after the
        // input) until tick W + H? All timings share one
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
                    reachPool[m] = mask;
                    seen.push_back({key, m});
                    ys.push_back({cur.y, m});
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

        // Next click (v2.2.0): how many ticks your *next* click could land on
        // and still work, if this input lands on tick d (counted up to
        // `enough`; -1 = out of time). You don't know the mod moved your
        // input, so the count starts `soonest` ticks from now whatever d is.
        // "Works" means alive for `need` ticks after that next click. Wave
        // only: up and down lines that meet are the same path from there on
        // and are run once.
        struct Line { int death; int seen; };       // dies on tick `death`, or is known alive up to `seen`
        std::unordered_map<uint64_t, Line> lines;
        int nextClick(int d, bool target, int soonest, int need, int enough) {
            prof::PhaseGuard _ph(prof::PhNext);
            if (!has(d)) return 0;
            cut = false;
            Snap& back = snapAt(1, 0);
            load(levels[0][d]);
            setButton(target);
            int n = 0;
            for (int u = d; u < d + horizon; ++u) {
                if (sim::overBudget()) return -1;
                St st = step(target, u);
                if (st == St::Timeout) return -1;
                if (st == St::Died) return n;
                if (st == St::Unknown) return enough; // can't be followed: assume it's fine
                if (cur.mode != fast::Dart) {         // through a portal: can you still get through there?
                    int a = afterPortal(u + 1, last(u + 1, need));
                    return a < 0 ? -1 : a == kSurvived ? enough : n;
                }
                int f = u + 1;                        // the next click lands here
                if (f < soonest) continue;
                cur.held = !target;
                uint64_t key = dpKey(f);
                cur.held = target;
                auto it = lines.find(key);
                if (it == lines.end() || (it->second.death == kSurvived && it->second.seen < f + need)) {
                    save(back);
                    std::vector<uint64_t> keys;
                    int dies = kSurvived, v = f, stop = f + need;
                    for (; v < stop; ++v) {
                        St s2 = step(!target, v);
                        if (s2 == St::Timeout) return -1;
                        if (s2 == St::Died) { dies = v; break; }
                        if (s2 == St::Unknown) { v = INT_MAX / 2; break; }
                        if (cur.mode != fast::Dart) {
                            int a = afterPortal(v + 1, last(v + 1, need));
                            if (a < 0) return -1;
                            if (a == kSurvived) v = INT_MAX / 2; else dies = a;
                            break;
                        }
                        keys.push_back(dpKey(v + 1));
                    }
                    lines[key] = {dies, v};
                    for (auto k : keys) lines[k] = {dies, v};
                    load(back);
                    it = lines.find(key);
                }
                bool works = it->second.death == kSurvived || it->second.death - f >= need;
                if (works && ++n >= enough) return enough;
            }
            return enough; // lasts so long on its own that you'll see what's coming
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

        // Ship: the button goes to `on` on tick d (it last changed `since`
        // ticks before that) and from then on it's flown level at height `y`.
        // How many ticks that lasts, at most `len`; past the ship part it
        // counts as fine. -1 = out of time.
        int fly(int d, bool on, double y, int since, int len) {
            if (!has(d)) return 0;
            load(levels[0][d]);
            for (int u = d; u < d + len; ++u, ++since) {
                if (sim::overBudget()) return -1;
                if (bool const want = steer(y, cur.y, cur.yv, cur.up); want != on && since >= kSteerRest) { on = want; since = 0; }
                St st = step(on, u);
                if (st == St::Timeout) return -1;
                if (st == St::Died) return u - d;
                if (st == St::Unknown || cur.mode != fast::Ship) return len;
            }
            return len;
        }

        // Wave: this input lands on tick d and the ones after it still come
        // every `gap` ticks from now, as they do when only this one waits.
        // How many ticks from now that lasts, at most `len`. -1 = out of time.
        int goesOn(int d, bool target, int gap, int len) {
            if (!has(d)) return -1;
            load(levels[0][d]);
            bool on = target;
            for (int u = d; u < len; ++u) {
                if (sim::overBudget()) return -1;
                if (u > d && u % gap == 0) on = !on;
                St st = step(on, u);
                if (st == St::Timeout) return -1;
                if (st == St::Died) return u;
                if (st == St::Unknown || cur.mode != fast::Dart) return len;
            }
            return len;
        }

        // Does a steady spam that starts with this input on tick d get
        // through: a click every `lo` to `hi` ticks (one of them will do),
        // for `len` ticks? -1 = out of time. Wave only.
        int beat(int d, bool target, int lo, int hi, int len) {
            if (!has(d)) return 0;
            for (int gap = lo; gap <= hi; ++gap) {
                load(levels[0][d]);
                bool on = target;
                int u = d;
                for (; u < d + len; ++u) {
                    if (sim::overBudget()) return -1;
                    if (u > d && (u - d) % gap == 0) on = !on;
                    St st = step(on, u);
                    if (st == St::Timeout) return -1;
                    if (st == St::Died) break;
                    if (st == St::Unknown || cur.mode != fast::Dart) return gap; // no wave spam from there on
                }
                if (u == d + len) return gap;
            }
            return 0;
        }

        // Wave: a way on found without a search. It keeps going until it
        // crashes, turns `spare` ticks before that, and so on, from wall to
        // wall: that follows a corridor however it climbs, drops or bends.
        // 1 = that lasts `len` ticks, 0 = not, -1 = out of time. `end` = the
        // furthest tick it crashed on, `straight` = no change for that long.
        // `from`: 0 = tick d with the button as it is, 2 = of laterWay's path.
        int bounce(int d, bool target, int spare, int len, int* end = nullptr, int straight = 0, int from = 0) {
            if (!from && !has(d)) return 0;
            load(levels[from][d]);
            bool on = target;
            int turned = d;                       // the tick of the last change
            for (int u = d; u < d + len; ++u) {
                if (sim::overBudget()) return -1;
                save(snapAt(1, u - d));
                St st = step(on, u);
                if (st == St::Timeout) return -1;
                if (st == St::Unknown || (st != St::Died && cur.mode != fast::Dart)) return 1;
                if (st != St::Died) continue;
                if (end) *end = std::max(*end, u);
                if (turned == d && u - d < straight) return 0;
                int const back = u - spare;
                if (back < turned + kBounceLeast) return 0; // no room to turn
                load(snapAt(1, back - d));
                on = !on;
                turned = back;
                u = back - 1;
            }
            return 1;
        }
        static constexpr int kBounceLeast = 2;    // ticks between two changes

        // Keep this rhythm going from tick 0 on (`left` ticks until the first
        // change, then every `gap`): is there a tick after `from` where
        // staying with the button up, or down, goes straight for `straight`
        // ticks and gets to tick `past`? 1 = yes, 0 = no, -1 = out of time.
        int laterWay(int from, int left, int gap, int len, int straight, int past) {
            if (!has(0)) return 0;
            load(levels[0][0]);
            bool on = cur.held;
            int n = 0;
            for (; n < len; ++n, --left) {
                if (sim::overBudget()) return -1;
                if (left <= 0) { on = !on; left = gap; }
                save(snapAt(2, n));
                St st = step(on, n);
                if (st == St::Timeout) return -1;
                if (st != St::Alive) break;
            }
            for (int d = from + 1; d < n; d += 2)
                for (bool way : {false, true}) {
                    int const r = bounce(d, way, 2, past - d, nullptr, straight, 2);
                    if (r) return r;
                }
            return 0;
        }

        // The same, but it doesn't give up at an edge it can't turn away from
        // that late: it turns sooner and sooner until it gets past. Returns
        // the tick it can't get past, `len` = none, -1 = out of time. A dive
        // that leaves through a gap in the floor gets through.
        int follow(bool target, int len) {
            if (!has(0)) return -1;
            load(levels[0][0]);
            bool on = target;
            int turned = 0, before = 0, crash = -1, back = 0; // before = the turn before the one that's being moved
            for (int u = 0; u < len; ++u) {
                if (sim::overBudget()) return -1;
                save(snapAt(1, u));
                St st = step(on, u);
                if (st == St::Timeout) return -1;
                if (st == St::Unknown || (st != St::Died && cur.mode != fast::Dart)) return len;
                if (st != St::Died) continue;
                if (crash < 0 || u > crash + 2) { // a new spot
                    before = turned;
                    crash = u;
                    back = 2;
                    on = !on;
                } else back += back; // that was no better: turn sooner
                turned = crash - back;
                if (turned < before + kBounceLeast) return crash;
                load(snapAt(1, turned));
                u = turned - 1;
            }
            return len;
        }

        // Wave: straight after follow() ended on tick `end`: could
        // any clicks at all have got past that, from `back` ticks before it?
        // Every tick both buttons, spots that meet count once.
        Res pastEnd(int end, int back, int past) {
            int const from = end - back;
            if (from < 1 || static_cast<int>(levels[1].size()) <= from) return Res::Unknown;
            if (dpCur.size() < kEndSpots) dpCur.resize(kEndSpots);
            if (dpNxt.size() < kEndSpots) dpNxt.resize(kEndSpots);
            load(levels[1][from]);
            save(dpCur[0]);
            size_t n = 1;
            std::vector<long long> seen;
            for (int u = from; u < end + past; ++u) {
                size_t next = 0;
                seen.clear();
                for (size_t i = 0; i < n; ++i)
                    for (bool on : {false, true}) {
                        if (sim::overBudget()) return Res::Unknown;
                        load(dpCur[i]);
                        St st = step(on, u);
                        if (st == St::Died) continue;
                        if (st != St::Alive || cur.mode != fast::Dart) return Res::Yes;
                        long long const spot = std::llround(cur.y * 4.0) * 2 + cur.up; // in wave the last button doesn't matter
                        if (std::find(seen.begin(), seen.end(), spot) != seen.end()) continue;
                        if (next >= kEndSpots) return Res::Yes; // that's open space
                        seen.push_back(spot);
                        save(dpNxt[next++]);
                    }
                if (!next) return Res::No;
                n = next;
                std::swap(dpCur, dpNxt);
            }
            return Res::Yes;
        }
        static constexpr size_t kEndSpots = 80;

        // The same for one uneven rhythm: this input lasts `mine` ticks, the
        // next one `other`, and so on, as when a spam climbs or drops.
        int rhythm(int d, bool target, int mine, int other, int len) {
            if (!has(d)) return 0;
            load(levels[0][d]);
            bool on = target;
            int left = mine;
            for (int u = d; u < d + len; ++u, --left) {
                if (sim::overBudget()) return -1;
                if (left == 0) { on = !on; left = on == target ? mine : other; }
                St st = step(on, u);
                if (st == St::Timeout) return -1;
                if (st == St::Died) return 0;
                if (st == St::Unknown || cur.mode != fast::Dart) return 1;
            }
            return 1;
        }

        // Waiting until tick d and holding on from there takes you through a gravity or a mode portal.
        bool intoPortal(int d, bool target) {
            if (!has(d)) return false;
            load(levels[0][0]);
            bool const up = cur.up; // it can also come while you wait
            load(levels[0][d]);
            if (cur.mode != fast::Dart || cur.up != up) return true;
            for (int u = d; u < d + horizon; ++u) {
                if (sim::overBudget()) return false;
                St const st = step(target, u);
                if (st == St::Unknown || (st == St::Alive && (cur.mode != fast::Dart || cur.up != up))) return true;
                if (st != St::Alive) return false;
            }
            return false;
        }

        // This input on tick d, and then the button changes at these places.
        // Do you get to a bit past the last one, or `len` ticks on?
        int way(int d, bool target, float const* ats, size_t n, int len) {
            if (!has(d)) return 0;
            load(levels[0][d]);
            bool on = target;
            size_t k = 0;
            for (int u = d, spare = 12; u < d + len && spare > 0; ++u) {
                if (sim::overBudget()) return -1;
                if (k < n && cur.x >= ats[k] - 0.1f) { on = !on; ++k; }
                if (k == n) --spare;
                St st = step(on, u);
                if (st == St::Timeout) return -1;
                if (st == St::Died) return 0;
                if (st == St::Unknown || cur.mode != fast::Dart) return 1;
            }
            return 1;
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
            bringUp(); // ringUses is the player's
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
            int followUps = (cur.mode == fast::Dart) ? kWaveFollowUps : kMaxFollowUps;
            sim::enteredWave = false;
            int r = search(1, t, last == INT_MIN ? t : last, followUps);
            // Wave behind a portal needs as many clicks as wave always does:
            // don't call it a dead end for want of a few more.
            if (r != kSurvived && !cut && sim::enteredWave && followUps < kWaveFollowUps) {
                startAt(d, target, tap);
                r = search(1, t, last == INT_MIN ? t : last, kWaveFollowUps);
            }
            if (r == kSurvived) return Res::Yes;
            if (cut) return Res::Unknown;
            return Res::No;
        }

        // savable() said no. Is that so, or did it miss the one early click
        // that works? Looks again with clicks all along the path, for at most
        // `share` of the decision's time. True only if it finds a way.
        bool lookAgain(int d, bool target, bool tap, int last, double share) {
            if (!has(d) || sim::overBudget()) return false;
            auto soft = sim::softDeadline;
            auto mine = sim::Clock::now() + std::chrono::microseconds(static_cast<long long>(sim::budgetUs() * share));
            // What the first search gave up on must be searched again.
            memo.keepOnly([](Known const& k) { return k.best == kSurvived; });
            sim::softDeadline = std::min(soft, mine);
            every = kLookAgainEvery;
            end = d + horizon;
            bool found = false;
            // Few clicks first: most ways out need two, and going deep on
            // the first idea leaves no time for the others.
            for (int clicks : {2, 4, kWaveFollowUps}) {
                if (sim::overBudget()) break;
                cut = false;
                int t = startAt(d, target, tap);
                if (t < 0) break;
                found = search(1, t, last == INT_MIN ? t : last, clicks) == kSurvived;
                if (found) break;
            }
            every = 0;
            cut = false;
            sim::softDeadline = soft;
            return found;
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
                out.push_back(here());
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
            bool before = cur.held;
            if (before == target) return false;
            for (int u = d; u < d + len; ++u) {
                // Your path without the input ends (a crash) before we've
                // compared enough: that's not "changes nothing", it's red.
                if (u + 1 >= static_cast<int>(base.size())) return false;
                St st = step((u == d || !tap) ? target : before, u);
                if (st != St::Alive) return false;
                if (ccpDistance(here(), base[u + 1]) > 0.01f) return false;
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
            sim::killer = nullptr;
            sim::deathHow = "";
            for (int u = d; u < len; ++u) {
                tr.pos.push_back(here());
                tr.phys.push_back(here());
                St st = step(target, u);
                if (st == St::Died) { tr.death = u; break; }
                if (st != St::Alive) break;
            }
            return tr;
        }
    };
}
