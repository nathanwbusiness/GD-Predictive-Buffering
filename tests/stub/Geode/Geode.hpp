#pragma once
// A stand-in for Geode and Geometry Dash, just big enough to compile the real
// src/main.cpp on Linux and play it offline (see tests/play.cpp). Movement is
// GD's (240 ticks a second, the same speeds, jump and gravity numbers for
// wave, cube and ship); the level is a floor, a ceiling, a tunnel and boxes.
#include <algorithm>
#include <array>
#include <chrono>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <format>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace fmt {
    using std::format;
    template <class... A> using format_string = std::format_string<A...>;
}

// ---- cocos ---------------------------------------------------------------
struct CCPoint { float x = 0, y = 0; CCPoint() = default; CCPoint(float a, float b) : x(a), y(b) {} };
struct CCSize { float width = 0, height = 0; };
struct CCRect {
    float x = 0, y = 0, w = 0, h = 0;
    bool intersectsRect(CCRect const& o) const { return x < o.x + o.w && o.x < x + w && y < o.y + o.h && o.y < y + h; }
};
struct ccColor3B { unsigned char r, g, b; };
struct ccColor4F { float r, g, b, a; };
inline float ccpDistance(CCPoint a, CCPoint b) { return std::hypot(a.x - b.x, a.y - b.y); }

struct CCObject {
    int refs = 1;
    virtual ~CCObject() = default;
    void retain() { ++refs; }
    void release() { if (--refs == 0) delete this; }
};
struct CCArray : CCObject {
    std::vector<CCObject*> v;
    unsigned count() const { return static_cast<unsigned>(v.size()); }
    CCObject* objectAtIndex(unsigned i) { return v[i]; }
    void addObject(CCObject* o) { v.push_back(o); }
    void removeAllObjects() { v.clear(); }
    void addObjectsFromArray(CCArray* o) { v.insert(v.end(), o->v.begin(), o->v.end()); }
};
template <class T> struct CCArrayExt {
    std::vector<T> v;
    explicit CCArrayExt(CCArray* a) { if (a) for (auto* o : a->v) v.push_back(dynamic_cast<T>(o)); }
    auto begin() { return v.begin(); }
    auto end() { return v.end(); }
};
struct CCAction : CCObject {};
struct CCNode : CCObject {
    CCPoint m_pos; float m_rot = 0; int m_tag = 0;
    CCPoint getPosition() const { return m_pos; }
    float getPositionX() const { return m_pos.x; }
    float getPositionY() const { return m_pos.y; }
    void setPosition(CCPoint p) { m_pos = p; }
    float getRotation() const { return m_rot; }
    void setRotation(float r) { m_rot = r; }
    void setVisible(bool) {}
    void setTag(int t) { m_tag = t; }
    void setAnchorPoint(CCPoint) {}
    void setScale(float) {}
    void setZOrder(int) {}
    void removeFromParent() {}
    void addChild(CCNode*, int = 0) {}
    CCNode* getChildByTag(int) { return nullptr; }
    void runAction(CCAction*) {}
};
struct CCLayer : CCNode { static CCLayer* create() { return new CCLayer(); } };
struct CCScene : CCNode {};
struct CCDrawNode : CCNode {
    static CCDrawNode* create() { return new CCDrawNode(); }
    void clear() {}
    void drawDot(CCPoint, float, ccColor4F) {}
};
struct CCLabelBMFont : CCNode {
    static CCLabelBMFont* create(char const*, char const*) { return new CCLabelBMFont(); }
    void setString(char const*) {}
    void setColor(ccColor3B) {}
};
struct CCDirector {
    static CCDirector* get() { static CCDirector d; return &d; }
    CCScene* getRunningScene() { return nullptr; }
    CCSize getWinSize() { return {569, 320}; }
};

// ---- game objects ----------------------------------------------------------
enum class GameObjectType {
    Decoration, Solid, Hazard, AnimatedHazard, Slope, Breakable, YellowJumpPad, PinkJumpPad, GravityPad, RedJumpPad, SpiderPad,
    YellowJumpRing, PinkJumpRing, GravityRing, GreenRing, DropRing, RedJumpRing, CustomRing, DashRing, GravityDashRing, SpiderOrb,
    InverseGravityPortal, NormalGravityPortal, GravityTogglePortal, ShipPortal, CubePortal, BallPortal, UfoPortal, WavePortal,
    RobotPortal, SpiderPortal, SwingPortal, InverseMirrorPortal, NormalMirrorPortal, RegularSizePortal, MiniSizePortal,
    DualPortal, SoloPortal, TeleportPortal, TeleportOrb, SecretCoin, UserCoin, Collectible, Modifier
};
enum class PlayerButton { Jump = 1, Left = 2, Right = 3 };
struct PlayerObject;
struct GameObject : CCNode {
    GameObjectType m_objectType = GameObjectType::Decoration;
    int m_objectID = 0;
    short m_groupCount = 0;
    std::array<short, 10>* m_groups = nullptr;
    CCPoint m_startPosition;
    CCSize m_box{30, 30};
    CCRect getObjectRect() const { return {m_pos.x - m_box.width / 2, m_pos.y - m_box.height / 2, m_box.width, m_box.height}; }
};
struct EffectGameObject : GameObject {};
struct EnhancedGameObject : EffectGameObject {
    virtual void activatedByPlayer(PlayerObject*) {}
    virtual bool hasBeenActivatedByPlayer(PlayerObject*) { return false; }
    virtual void powerOnObject(int) {}
    virtual void powerOffObject() {}
};
struct RingObject : EnhancedGameObject {
    bool m_used = false; // an orb works once
    void activatedByPlayer(PlayerObject*) override { m_used = true; }
    bool hasBeenActivatedByPlayer(PlayerObject*) override { return m_used; }
    virtual void spawnCircle() {}
};
template <class T, class U> T typeinfo_cast(U* u) { return dynamic_cast<T>(u); }

struct GJBaseGameLayer;
struct PlayerCheckpoint : CCObject { bool init() { return true; } CCPoint pos; double yvel = 0; bool ground = false, flip = false; bool modes[7] = {}; float size = 1, speed = 0.9f; };

namespace testgame {
    inline unsigned long long fakeNs = 0; // the look-ahead's clock: physics steps and loads cost what they cost in GD
    inline unsigned long long physSteps = 0;
    inline std::function<void(PlayerObject*, GameObject*)> kill;
}

struct PlayerObject : GameObject {
    GJBaseGameLayer* m_gameLayer = nullptr;
    bool m_isDead = false, m_maybeIsColliding = false;
    GameObject* m_collidedObject = nullptr;
    CCPoint m_position;
    double m_yVelocity = 0;
    bool m_isOnGround = false, m_isUpsideDown = false;
    float m_vehicleSize = 1.f, m_playerSpeed = 0.9f;
    bool m_isShip = false, m_isBird = false, m_isBall = false, m_isDart = false, m_isRobot = false, m_isSpider = false, m_isSwing = false, m_isPlatformer = false;
    bool m_disablePlayerSqueeze = false, m_enable22Changes = true, m_enableImpulseFix = true;
    std::map<int, bool> m_holdingButtons;
    CCArray *m_collisionLogTop = new CCArray, *m_collisionLogBottom = new CCArray, *m_collisionLogLeft = new CCArray, *m_collisionLogRight = new CCArray;
    CCArray* m_touchingRings = new CCArray;
    // press state
    bool m_jumpBuffered = false; bool m_stateRingJump = false, m_wasJumpBuffered = false, m_wasRobotJump = false;
    int m_stateJumpBuffered = 0; bool m_statePreJump = false, m_touchedRing = false, m_touchedCustomRing = false, m_touchedGravityPortal = false,
        m_brokeBlockSincePress = false, m_touchedPad = false, m_ringJumpedSincePress = false, m_usedRingThisStep = false;
    std::vector<int> m_usedRings; std::unordered_set<int> m_touchedRings;
    bool m_isDashing = false; double m_dashX = 0, m_dashY = 0, m_dashAngle = 0, m_dashStartTime = 0; RingObject* m_dashRing = nullptr;
    int m_lastCollisionBottom = -1, m_lastCollisionTop = -1, m_lastCollisionLeft = -1, m_lastCollisionRight = -1, m_prevCollisionBottom = -1, m_prevCollisionTop = -1;
    bool m_touchingGround = false, m_isOnSlope = false; double m_totalTime = 0;
#define PIB_STUB_FIELDS(X) X(m_wasCollidingTopOrBottom) X(m_wasTouchingGround) X(m_isRising) X(m_hasStartedFalling) X(m_landedSinceFlip) \
    X(m_lastGroundObject) X(m_preLastGroundObject) X(m_lastLandTime) X(m_lastJumpTime) X(m_lastFlipTime) X(m_lastSpiderFlipTime) \
    X(m_isCollidingWithSlope) X(m_noPotentialSlope) X(m_currentPotentialSlope) X(m_currentSlope) X(m_currentSlope2) X(m_slopeCenterOffset) \
    X(m_collidingWithSlopeId) X(m_slopeIsDownhill) X(m_slopeAngleRadians) X(m_slopeAngle) X(m_wasOnSlope) X(m_slopeVelocity) \
    X(m_slopeSlidingMaybeRotated) X(m_slopeStartTime) X(m_yVelocityBeforeSlope) X(m_slopeRotation) X(m_currentSlopeYVelocity) X(m_lastSlopeSnapY) \
    X(m_lastSlopeSnapOffset) X(m_lastSlopeSnapAtFarEdge) X(m_lastSlopeSnapAtNearEdge) X(m_isCurrentSlopeTop) X(m_slopeSpeedBonus) X(m_slopeEndTime) \
    X(m_stateOnGround) X(m_stateBoostY) X(m_stateBoostX) X(m_stateNoWallPush) X(m_stateScale) X(m_stateNoAutoJump) X(m_stateDartSlide) X(m_stateHitHead) \
    X(m_stateFlipGravity) X(m_gravityMod) X(m_stateForce) X(m_stateForceVector) X(m_gameModeChangedTime) X(m_lastGroundXDeltaTime) X(m_scaleXRelated2) \
    X(m_scaleXRelated3) X(m_scaleXRelated4) X(m_collidingBetweenSteps) X(m_groundYVelocity) X(m_yVelocityRelated) X(m_maybeLastGroundObject) X(m_fallSpeed) \
    X(m_decelerationRamp) X(m_collidingWithLeft) X(m_collidingWithRight) X(m_lastGroundedPos) X(m_slopeResnapped) X(m_wasTeleported) X(m_slopeJumpCount) \
    X(m_slopeJumpResetTime) X(m_changedDirectionsTime) X(m_forcedSlopeSlide) X(m_isSliding) X(m_isOnIce) X(m_isMoving) X(m_forcedSlideLeft) X(m_forcedSlideRight) \
    X(m_lastSlideLeft) X(m_slideSlopeAngle) X(m_lastRotation) X(m_platformerXVelocity) X(m_holdingRight) X(m_holdingLeft) X(m_leftPressedFirst) X(m_platformXMove) \
    X(m_hasPlatformMomentum) X(m_platformMomentum) X(m_platformRideTime)
#define PIB_STUB_DECL(f) int f = 0;
    PIB_STUB_FIELDS(PIB_STUB_DECL)
#undef PIB_STUB_DECL

    static PlayerObject* make;  // unused
    static std::function<PlayerObject*()> factory;
    static PlayerObject* create(int, int, GJBaseGameLayer* gl, CCLayer*, bool) { auto* p = factory(); p->m_gameLayer = gl; return p; }
    void copyAttributes(PlayerObject*) {}
    void resetTouchedRings(bool) { m_touchingRings->removeAllObjects(); }
    virtual bool pushButton(PlayerButton) {
        m_holdingButtons[1] = true; m_jumpBuffered = true;
        if (cube() && m_isOnGround) jump();
        for (auto* o : std::vector<CCObject*>(m_touchingRings->v)) ringJump(static_cast<RingObject*>(o), false);
        return true;
    }
    virtual bool releaseButton(PlayerButton) { m_holdingButtons[1] = false; m_jumpBuffered = false; return true; }
    bool cube() const { return !m_isShip && !m_isBird && !m_isBall && !m_isDart && !m_isRobot && !m_isSpider && !m_isSwing; }
    float grav() const { return m_isUpsideDown ? -1.f : 1.f; }
    void jump() { m_yVelocity = 11.180032 * grav() * (m_vehicleSize < 1 ? 0.8 : 1); m_isOnGround = false; m_jumpBuffered = false; }
    float xPerTick() const {
        float s = m_playerSpeed;
        return (s < 0.8f ? 251.16f : s < 1.f ? 311.58f : s < 1.2f ? 387.42f : s < 1.5f ? 468.f : 576.f) / 240.f;
    }
    virtual void update(float dt);
    void saveToCheckpoint(PlayerCheckpoint* c) {
        testgame::fakeNs += 180;
        c->pos = m_pos; c->yvel = m_yVelocity; c->ground = m_isOnGround; c->flip = m_isUpsideDown; c->size = m_vehicleSize; c->speed = m_playerSpeed;
        bool m[7] = {m_isShip, m_isBird, m_isBall, m_isDart, m_isRobot, m_isSpider, m_isSwing}; std::memcpy(c->modes, m, 7);
    }
    void loadFromCheckpoint(PlayerCheckpoint* c) {
        testgame::fakeNs += 550;
        m_pos = c->pos; m_yVelocity = c->yvel; m_isOnGround = c->ground; m_isUpsideDown = c->flip; m_vehicleSize = c->size; m_playerSpeed = c->speed;
        m_isShip = c->modes[0]; m_isBird = c->modes[1]; m_isBall = c->modes[2]; m_isDart = c->modes[3]; m_isRobot = c->modes[4]; m_isSpider = c->modes[5]; m_isSwing = c->modes[6];
    }
    CCRect getObjectRect() const { float s = (m_isDart ? 10.f : 30.f) * m_vehicleSize; return {m_pos.x - s / 2, m_pos.y - s / 2, s, s}; }
    virtual void playerDestroyed(bool) {}
    virtual void ringJump(RingObject* r, bool) {
        if (!m_jumpBuffered) return;
        double k = r->m_objectType == GameObjectType::PinkJumpRing ? 0.72 : 1.0;
        r->activatedByPlayer(this);
        m_yVelocity = 11.180032 * k * grav(); m_isOnGround = false; m_jumpBuffered = false; m_ringJumpedSincePress = true;
    }
    virtual void spawnCircle() {}
    virtual void playSpiderDashEffect(CCPoint, CCPoint) {}
    virtual void playBumpEffect(int, GameObject*) {}
    virtual void spawnPortalCircle(ccColor3B, float) {}
    virtual void spawnScaleCircle() {}
    virtual void spawnDualCircle() {}
};
inline std::function<PlayerObject*()> PlayerObject::factory;

struct LevelStub { std::string m_levelName = "offline"; };
struct LevelSettingsStub { bool m_twoPlayerMode = false; };
struct GameStateStub { bool m_isDualMode = false; };
struct PlayerButtonCommand { int m_step = 0; double m_timestamp = 0; bool down = false; };

struct GJBaseGameLayer : CCLayer {
    PlayerObject *m_player1 = nullptr, *m_player2 = nullptr;
    CCArray* m_objects = nullptr;
    CCLayer* m_objectLayer = nullptr;
    GameStateStub m_gameState;
    LevelSettingsStub* m_levelSettings = nullptr;
    LevelStub* m_level = nullptr;
    std::vector<PlayerButtonCommand> m_queuedButtons;
    int m_currentStep = 0; double m_timestamp = 0;
    bool m_isBetweenSteps = false, m_clickBetweenSteps = false, m_clickOnSteps = false;
    // the level
    float m_floor = 90, m_ceil = 1e6f;
    std::function<void(float, float&, float&)> m_tunnel; // x -> lowest and highest y the wave's center may have
    std::vector<GameObject*> m_boxes; // sorted by x
    std::vector<GameObject*> m_near;

    virtual void handleButton(bool down, int, bool) {
        // As the logs show for the real game: applied at once, not queued.
        if (down) m_player1->pushButton(PlayerButton::Jump); else m_player1->releaseButton(PlayerButton::Jump);
    }
    virtual void processCommands(float, bool, bool) {}
    virtual void collisionCheckObjects(PlayerObject* p, std::vector<GameObject*>* objs, int n, float);
    virtual void toggleGroupTriggered(int, bool, std::vector<int> const&, int, int) {}
    virtual void spawnGroup(int, bool, double, std::vector<int> const&, int, int) {}
    virtual void playerTouchedTrigger(PlayerObject*, EffectGameObject*) {}
    void checkCollisions(PlayerObject* p, float dt, bool);
};
struct PlayLayer : GJBaseGameLayer {
    static PlayLayer* get() { return nullptr; }
    virtual void destroyPlayer(PlayerObject* p, GameObject*) { p->m_isDead = true; }
    virtual void resetLevel() {}
    virtual void onQuit() {}
};
struct LevelEditorLayer : GJBaseGameLayer { virtual void playerTookDamage(PlayerObject*) {} virtual void onStopPlaytest() {} };
struct GameManager { PlayLayer* m_playLayer = reinterpret_cast<PlayLayer*>(1); static GameManager* get() { static GameManager g; return &g; } };

inline void PlayerObject::update(float dt) {
    testgame::fakeNs += 1200; ++testgame::physSteps;
    float k = dt / 0.25f;
    m_pos.x += xPerTick() * k;
    bool held = m_holdingButtons[1];
    double g = grav();
    if (m_isDart) {
        m_yVelocity = (held ? 1 : -1) * g * xPerTick() * 4 * (m_vehicleSize < 1 ? 2 : 1);
    } else if (m_isShip) {
        double a = held ? (m_yVelocity * g < 0 ? 0.55 : 0.44) : (m_yVelocity * g > 0 ? -0.46 : -0.36);
        m_yVelocity = std::clamp(m_yVelocity + a * g * dt, g > 0 ? -6.4 : -8.0, g > 0 ? 8.0 : 6.4);
    } else {
        if (m_isOnGround && held && cube()) jump();
        if (!m_isOnGround) m_yVelocity = std::max(-15.0, m_yVelocity * g - 0.958199 * dt) * g;
    }
    m_pos.y += static_cast<float>(m_yVelocity * dt);
}
inline void GJBaseGameLayer::checkCollisions(PlayerObject* p, float dt, bool) {
    float half = p->m_isDart ? 5.f * p->m_vehicleSize : 15.f * p->m_vehicleSize;
    bool wasGround = p->m_isOnGround;
    p->m_isOnGround = false;
    if (p->m_pos.y - half <= m_floor) { p->m_pos.y = m_floor + half; if (p->grav() > 0 && p->m_yVelocity <= 0) { p->m_yVelocity = 0; p->m_isOnGround = true; } }
    if (p->m_pos.y + half >= m_ceil) { p->m_pos.y = m_ceil - half; if (p->m_yVelocity > 0) p->m_yVelocity = 0; }
    if (m_tunnel) {
        float lo = -1e9f, hi = 1e9f;
        m_tunnel(p->m_pos.x, lo, hi);
        if (p->m_pos.y < lo || p->m_pos.y > hi) testgame::kill(p, nullptr);
    }
    m_near.clear();
    auto it = std::lower_bound(m_boxes.begin(), m_boxes.end(), p->m_pos.x - 90, [](GameObject* o, float x) { return o->m_pos.x < x; });
    for (; it != m_boxes.end() && (*it)->m_pos.x < p->m_pos.x + 90; ++it) m_near.push_back(*it);
    if (!m_near.empty()) { auto copy = m_near; collisionCheckObjects(p, &copy, static_cast<int>(copy.size()), dt); }
    p->m_touchingGround = p->m_isOnGround;
    (void)wasGround;
}
inline void GJBaseGameLayer::collisionCheckObjects(PlayerObject* p, std::vector<GameObject*>* objs, int n, float) {
    auto r = p->getObjectRect();
    for (int i = 0; i < n; ++i) {
        auto* o = (*objs)[i];
        auto b = o->getObjectRect();
        if (!r.intersectsRect(b)) continue;
        switch (o->m_objectType) {
            case GameObjectType::Hazard: testgame::kill(p, o); break;
            case GameObjectType::Solid: {
                float top = b.y + b.h, bottom = b.y;
                float feet = r.y, head = r.y + r.h;
                if (!p->m_isDart && p->m_yVelocity <= 0 && feet >= top - 10) { p->m_pos.y = top + r.h / 2; p->m_yVelocity = 0; p->m_isOnGround = true; }
                else if (p->m_isShip && p->m_yVelocity >= 0 && head <= bottom + 10) { p->m_pos.y = bottom - r.h / 2; p->m_yVelocity = 0; }
                else testgame::kill(p, o);
                break;
            }
            case GameObjectType::YellowJumpRing: case GameObjectType::PinkJumpRing: {
                auto* ring = static_cast<RingObject*>(o);
                if (ring->hasBeenActivatedByPlayer(p)) break;
                p->m_touchingRings->addObject(o);
                if (p->m_jumpBuffered) p->ringJump(ring, false);
                break;
            }
            default: break;
        }
    }
}

// ---- Geode -----------------------------------------------------------------
namespace testgame { inline std::map<std::string, long long> settings; inline std::function<void(std::string const&)> log; }
struct VersionStub { std::string toVString() const { return "offline"; } };
struct Mod {
    static Mod* get() { static Mod m; return &m; }
    template <class T> T getSettingValue(char const* k) { return static_cast<T>(testgame::settings[k]); }
    template <class T> void setSettingValue(char const* k, T v) { testgame::settings[k] = v; }
    VersionStub getVersion() { return {}; }
};
namespace geode {
    namespace prelude {}
    namespace log { template <class... A> void info(A&&...) {} template <class... A> void warn(A&&...) {} }
}
#define $modify(Name, Base) Name : public Base
