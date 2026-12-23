#pragma once
#define PIB_STUB_ROTATION 1 // the player turns here, and turned objects have turned hitboxes
// Geometry Dash 2.2091's movement and collisions, rewritten from the game's own
// code for the offline tests. Function and field names are the game's, so the
// mod can use and hook them. Numbers and order of steps are the game's too.
// Simplified: slopes (45 and 22.5 degrees, no rotated ones), blocks with
// special flags, how the icon spins during a dash (an animation in the game). Left out: platformer mode, moving objects, all graphics.
// Things the game draws, plays or counts are written to GJBaseGameLayer::m_fx,
// so a test can see when the hidden player caused one.
//
// Everything the mod may hook has to be virtual here.

enum class GameObjectType {
    Solid = 0, Hazard = 2, InverseGravityPortal = 3, NormalGravityPortal = 4, ShipPortal = 5, CubePortal = 6, Decoration = 7,
    YellowJumpPad = 8, PinkJumpPad = 9, GravityPad = 10, YellowJumpRing = 11, PinkJumpRing = 12, GravityRing = 13,
    InverseMirrorPortal = 14, NormalMirrorPortal = 15, BallPortal = 16, RegularSizePortal = 17, MiniSizePortal = 18,
    UfoPortal = 19, Modifier = 20, Breakable = 21, SecretCoin = 22, DualPortal = 23, SoloPortal = 24, Slope = 25,
    WavePortal = 26, RobotPortal = 27, TeleportPortal = 28, GreenRing = 29, Collectible = 30, UserCoin = 31, DropRing = 32,
    SpiderPortal = 33, RedJumpPad = 34, RedJumpRing = 35, CustomRing = 36, DashRing = 37, GravityDashRing = 38,
    CollisionObject = 39, Special = 40, SwingPortal = 41, GravityTogglePortal = 42, SpiderOrb = 43, SpiderPad = 44,
    EnterEffectObject = 45, TeleportOrb = 46, AnimatedHazard = 47
};
enum class GJGameEvent { None = 0, Landing = 1, HitHead = 5, OrbTouched = 7, OrbActivated = 8, PadActivated = 9, Jump = 11, PortalActivated = 50, TeleportPortal = 59 };
enum class PlayerButton { Jump = 1, Left = 2, Right = 3 };

struct GJBaseGameLayer;
struct TeleportPortalObject;
struct EffectGameObject;
struct DashRingObject;

// ---- turned boxes ---------------------------------------------------------------
struct OBB2D { // 0x7b480: corners from the center, angle in radians, counterclockwise
    CCPoint corner[4], axis[2];
    double origin[2];
    OBB2D(CCPoint c, float w, float h, float angle) {
        float cs = std::cos(angle), sn = std::sin(angle);
        CCPoint x{cs * w / 2, sn * w / 2}, y{-sn * h / 2, cs * h / 2};
        corner[0] = {c.x - x.x - y.x, c.y - x.y - y.y}; corner[1] = {c.x + x.x - y.x, c.y + x.y - y.y};
        corner[2] = {c.x + x.x + y.x, c.y + x.y + y.y}; corner[3] = {c.x - x.x + y.x, c.y - x.y + y.y};
        for (int i = 0; i < 2; ++i) {
            auto e = corner[i ? 3 : 1]; float ex = e.x - corner[0].x, ey = e.y - corner[0].y, n = ex * ex + ey * ey;
            axis[i] = {ex / n, ey / n}; origin[i] = corner[0].x * axis[i].x + corner[0].y * axis[i].y;
        }
    }
    bool overlaps1Way(OBB2D const& o) const { // 0x7bb70
        for (int i = 0; i < 2; ++i) {
            double lo = 1e30, hi = -1e30;
            for (auto& c : o.corner) { double v = c.x * axis[i].x + c.y * axis[i].y; lo = std::min(lo, v); hi = std::max(hi, v); }
            if (lo > 1 + origin[i] || hi < origin[i]) return false;
        }
        return true;
    }
    CCRect getBoundingRect() const {
        float a = 1e30f, b = -1e30f, c = 1e30f, d = -1e30f;
        for (auto& p : corner) { a = std::min(a, p.x); b = std::max(b, p.x); c = std::min(c, p.y); d = std::max(d, p.y); }
        return {a, c, b - a, d - c};
    }
};

// ---- objects ------------------------------------------------------------------
struct GameObject : CCNode {
    GameObjectType m_objectType = GameObjectType::Decoration;
    int m_objectID = 0;
    int m_uniqueID = 0;
    short m_groupCount = 0;
    std::array<short, 10>* m_groups = nullptr;
    CCPoint m_startPosition;
    CCSize m_box{30, 30};
    float m_objectRadius = 0;       // saws: a circle instead of a box
    bool m_isDisabled = false, m_isDisabled2 = false;
    bool m_hasNoEffects = false;
    bool m_flipX = false, m_flipY = false;
    bool m_slopeUphill = true;      // higher on the right
    bool m_slopeCeiling = false;    // solid above the line instead of below it
    bool m_slopeIsHazard = false;
    int m_shines = 0;               // times it flashed

    // Not at a right angle: the game tests the turned box itself (0x29e640). Solids, breakables,
    // slopes and saws never count as turned; their box stays straight.
    bool m_shouldUseOuterOb = false;
    void updateIsOriented() {
        bool never = m_objectType == GameObjectType::Decoration || m_objectType == GameObjectType::Solid ||
            m_objectType == GameObjectType::Breakable || m_objectType == GameObjectType::Slope;
        m_shouldUseOuterOb = !never && static_cast<int>(m_rot) % 90 != 0 && m_objectRadius <= 0;
    }
    OBB2D getOrientedBox() const { return {m_pos, m_box.width, m_box.height, -m_rot * 0.0174532924f}; }
    CCRect getObjectRect() const {
        if (m_shouldUseOuterOb) return getOrientedBox().getBoundingRect();
        bool side = std::abs(static_cast<int>(m_rot)) % 180 == 90; // on its side: width and height swap
        float w = side ? m_box.height : m_box.width, h = side ? m_box.width : m_box.height;
        return {m_pos.x - w / 2, m_pos.y - h / 2, w, h};
    }
    virtual CCPoint getStartPos() const { return m_startPosition; }
    virtual CCPoint getRealPosition() { return m_pos; }
    bool isFlipX() const { return m_flipX; }
    bool isFlipY() const { return m_flipY; }
    bool isFacingDown() const { return m_flipY; }
    bool isFacingLeft() const { return m_flipX; }
    void playShineEffect() { ++m_shines; }
    double slopeYPos(double x) const {
        auto r = getObjectRect();
        double k = std::clamp((x - r.getMinX()) / r.size.width, 0.0, 1.0);
        return m_slopeUphill ? r.getMinY() + k * r.size.height : r.getMaxY() - k * r.size.height;
    }
};
struct EnhancedGameObject : GameObject {
    bool m_isMultiActivate = false, m_isNoMultiActivate = false;
    bool m_activated = false, m_activatedByPlayer1 = false, m_activatedByPlayer2 = false;
    int m_poweredOn = 0;            // times it lit up
    virtual bool canMultiActivate(bool platformer) { return m_isMultiActivate || (platformer && !m_isNoMultiActivate); }
    virtual void activatedByPlayer(PlayerObject* p);
    virtual bool hasBeenActivatedByPlayer(PlayerObject* p);
    virtual void powerOnObject(int) { ++m_poweredOn; }
    virtual void powerOffObject() {}
};
struct EffectGameObject : EnhancedGameObject {
    bool m_isTouchTriggered = false, m_isMultiTriggered = false;
    bool m_cameraIsFreeMode = false, m_cameraDisableGridSnap = false;
    int m_targetGroupID = 0;
    virtual void triggerActivated(float) { ++m_shines; }
};
struct RingObject : EffectGameObject {
    bool m_claimTouch = false, m_isSpawnOnly = false;
    virtual void spawnCircle() { ++m_shines; }
};
struct DashRingObject : RingObject {};
struct TeleportPortalObject : RingObject {
    TeleportPortalObject* m_orangePortal = nullptr;
    bool m_isYellowPortal = false;
    float m_teleportYOffset = 0;
    bool m_teleportEase = false, m_staticForceEnabled = false;
    float m_staticForce = 0;
    bool m_redirectForceEnabled = false;
    float m_redirectForceMod = 1, m_redirectForceMin = 0, m_redirectForceMax = 0;
    bool m_saveOffset = false, m_ignoreX = false, m_ignoreY = false;
    int m_gravityMode = 0;
    bool m_staticForceAdditive = false, m_instantCamera = false, m_snapGround = false, m_redirectDash = false;
    CCPoint m_teleportPosition;
};
template <class T, class U> T typeinfo_cast(U* u) { return dynamic_cast<T>(u); }

// ---- player ---------------------------------------------------------------------
// type, name, start value. What decides the next ticks, plus bookkeeping the mod copies.
#define GD_PLAYER_FIELDS(X) \
    X(double, m_yVelocity, 0) X(bool, m_isOnGround, false) X(bool, m_isUpsideDown, false) X(float, m_vehicleSize, 1.f) \
    X(float, m_playerSpeed, 0.9f) X(double, m_speedMultiplier, 5.770002) X(double, m_yStart, 11.180032) X(double, m_gravity, 0.958199) \
    X(bool, m_isShip, false) X(bool, m_isBird, false) X(bool, m_isBall, false) X(bool, m_isDart, false) X(bool, m_isRobot, false) \
    X(bool, m_isSpider, false) X(bool, m_isSwing, false) X(bool, m_isPlatformer, false) X(bool, m_isSideways, false) \
    X(bool, m_jumpBuffered, false) X(bool, m_stateRingJump, false) X(bool, m_wasJumpBuffered, false) X(bool, m_wasRobotJump, false) \
    X(bool, m_stateJumpBuffered, false) X(bool, m_statePreJump, false) X(bool, m_touchedRing, false) X(bool, m_touchedCustomRing, false) \
    X(bool, m_touchedGravityPortal, false) X(bool, m_brokeBlockSincePress, false) X(bool, m_touchedPad, false) \
    X(bool, m_ringJumpedSincePress, false) X(bool, m_usedRingThisStep, false) X(std::unordered_set<int>, m_usedRings, {}) \
    X(std::unordered_set<int>, m_touchedRings, {}) X(bool, m_isDashing, false) X(double, m_dashX, 0) X(double, m_dashY, 0) \
    X(double, m_dashAngle, 0) X(double, m_dashStartTime, 0) X(DashRingObject*, m_dashRing, nullptr) \
    X(int, m_lastCollisionBottom, -1) X(int, m_lastCollisionTop, -1) X(int, m_lastCollisionLeft, -1) X(int, m_lastCollisionRight, -1) \
    X(int, m_prevCollisionBottom, -1) X(int, m_prevCollisionTop, -1) X(bool, m_wasCollidingTopOrBottom, false) \
    X(bool, m_touchingGround, false) X(bool, m_wasTouchingGround, false) X(bool, m_isRising, false) X(bool, m_hasStartedFalling, false) \
    X(bool, m_landedSinceFlip, false) X(GameObject*, m_lastGroundObject, nullptr) X(GameObject*, m_preLastGroundObject, nullptr) \
    X(double, m_lastLandTime, 0) X(double, m_lastJumpTime, 0) X(double, m_lastFlipTime, 0) X(double, m_lastSpiderFlipTime, 0) \
    X(double, m_totalTime, 0) X(bool, m_isCollidingWithSlope, false) X(bool, m_noPotentialSlope, false) \
    X(GameObject*, m_currentPotentialSlope, nullptr) X(GameObject*, m_currentSlope, nullptr) X(GameObject*, m_currentSlope2, nullptr) \
    X(double, m_slopeCenterOffset, 0) X(int, m_collidingWithSlopeId, 0) X(bool, m_slopeIsDownhill, false) \
    X(float, m_slopeAngleRadians, 0) X(float, m_slopeAngle, 0) X(bool, m_isOnSlope, false) X(bool, m_wasOnSlope, false) \
    X(float, m_slopeVelocity, 0) X(bool, m_slopeSlidingMaybeRotated, false) X(double, m_slopeStartTime, 0) \
    X(double, m_yVelocityBeforeSlope, 0) X(double, m_slopeRotation, 0) X(double, m_currentSlopeYVelocity, 0) \
    X(double, m_lastSlopeSnapY, 0) X(double, m_lastSlopeSnapOffset, 0) X(bool, m_lastSlopeSnapAtFarEdge, false) \
    X(bool, m_lastSlopeSnapAtNearEdge, false) X(bool, m_isCurrentSlopeTop, false) X(double, m_slopeSpeedBonus, 0) \
    X(double, m_slopeEndTime, 0) X(int, m_stateOnGround, 0) X(int, m_stateBoostY, 0) X(int, m_stateBoostX, 0) \
    X(int, m_stateNoWallPush, 0) X(int, m_stateScale, 0) X(int, m_stateNoAutoJump, 0) X(int, m_stateDartSlide, 0) \
    X(int, m_stateHitHead, 0) X(int, m_stateFlipGravity, 0) X(float, m_gravityMod, 1.f) X(int, m_stateForce, 0) \
    X(CCPoint, m_stateForceVector, {}) X(double, m_gameModeChangedTime, 0) X(double, m_lastGroundXDeltaTime, 0) \
    X(double, m_scaleXRelated2, 0) X(double, m_scaleXRelated3, 0) X(double, m_scaleXRelated4, 0) X(bool, m_collidingBetweenSteps, false) \
    X(double, m_groundYVelocity, 0) X(double, m_yVelocityRelated, 0) X(GameObject*, m_maybeLastGroundObject, nullptr) \
    X(double, m_fallSpeed, 0) X(float, m_decelerationRamp, 0) X(GameObject*, m_collidingWithLeft, nullptr) \
    X(GameObject*, m_collidingWithRight, nullptr) X(CCPoint, m_lastGroundedPos, {}) X(bool, m_slopeResnapped, false) \
    X(bool, m_wasTeleported, false) X(int, m_slopeJumpCount, 0) X(double, m_slopeJumpResetTime, 0) X(double, m_changedDirectionsTime, 0) \
    X(bool, m_forcedSlopeSlide, false) X(bool, m_isSliding, false) X(bool, m_isOnIce, false) X(bool, m_isMoving, false) \
    X(bool, m_forcedSlideLeft, false) X(bool, m_forcedSlideRight, false) X(bool, m_lastSlideLeft, false) X(double, m_slideSlopeAngle, 0) \
    X(float, m_lastRotation, 0) X(double, m_platformerXVelocity, 0) X(bool, m_holdingRight, false) X(bool, m_holdingLeft, false) \
    X(bool, m_leftPressedFirst, false) X(double, m_platformXMove, 0) X(bool, m_hasPlatformMomentum, false) \
    X(float, m_platformMomentum, 0) X(double, m_platformRideTime, 0) X(bool, m_isOutOfBounds, false) X(float, m_fallStartY, 0) \
    X(bool, m_isAccelerating, false) X(double, m_accelerationOrSpeed, 0) X(CCPoint, m_lastPortalPos, {}) \
    X(GameObject*, m_lastActivatedPortal, nullptr) X(GameObject*, m_collidedObject, nullptr) \
    X(CCPoint, m_lastPlayerPos, {}) X(float, m_rotationSpeed, 0) X(float, m_rotateSpeed, 0) \
    X(bool, m_isRotating, false) X(bool, m_isBallRotating, false) X(bool, m_ballSpinning, false) \
    X(double, m_collidedTopMinY, 0) X(double, m_collidedBottomMaxY, 0) X(CCPoint, m_lastPosition, {})

struct PlayerData {
#define GD_DECL(type, name, start) type name = start;
    GD_PLAYER_FIELDS(GD_DECL)
#undef GD_DECL
};
struct PlayerCheckpoint : CCNode {
    bool init() { return true; }
    PlayerData data; CCPoint pos; float rotation = 0;
};

struct PlayerObject : GameObject, PlayerData {
    GJBaseGameLayer* m_gameLayer = nullptr;
    bool m_isDead = false, m_maybeIsColliding = false;
    bool m_maybeReducedEffects = false;       // while a copy or checkpoint is being loaded
    bool m_playEffects = true;                // a PlayLayer player
    bool m_maybeCanRunIntoBlocks = false;     // walls only raise m_maybeIsColliding
    bool m_isLocked = false;
    CCPoint m_position;                       // written once a frame
    bool m_disablePlayerSqueeze = false, m_enable22Changes = true, m_enableImpulseFix = true;
    bool m_fixGravityBug = true;              // off in old levels: upside down, "falling" is worked out wrong
    std::map<int, bool> m_holdingButtons;
    CCDictionary *m_collisionLogTop = new CCDictionary, *m_collisionLogBottom = new CCDictionary,
                 *m_collisionLogLeft = new CCDictionary, *m_collisionLogRight = new CCDictionary;
    CCArray* m_touchingRings = new CCArray;
    int m_jumps = 0;

    PlayerObject() { static int n = 1000000; m_uniqueID = ++n; }
    ~PlayerObject() override {
        for (auto* d : {m_collisionLogTop, m_collisionLogBottom, m_collisionLogLeft, m_collisionLogRight}) d->release();
        m_touchingRings->release();
    }
    static inline std::function<PlayerObject*()> factory; // makes a player with the mod's hooks
    static PlayerObject* create(int, int, GJBaseGameLayer* gl, CCLayer*, bool playLayer) {
        auto* p = factory(); p->m_gameLayer = gl; p->m_playEffects = playLayer; p->m_maybeCanRunIntoBlocks = !playLayer; return p;
    }

    // ---- what the mod hooks
    virtual void update(float dt);
    virtual void playerDestroyed(bool) { fx("player destroyed"); }
    virtual bool pushButton(PlayerButton);
    virtual bool releaseButton(PlayerButton);
    virtual void ringJump(RingObject*, bool);
    virtual void spawnCircle() { fx("circle"); }
    virtual void playSpiderDashEffect(CCPoint, CCPoint) { fx("spider line"); }
    virtual void playBumpEffect(int, GameObject*) { fx("pad flash"); }
    virtual void spawnPortalCircle(ccColor3B, float) { fx("portal circle"); }
    virtual void spawnScaleCircle() { fx("size circle"); }
    virtual void spawnDualCircle() { fx("dual circle"); }
    virtual void updatePlayerArt() {}
    virtual void updateDashArt() {}
    virtual void updatePlayerGlow() {}
    virtual void updatePlayerFrame(int) {}
    virtual void updatePlayerShipFrame(int) {}
    virtual void updatePlayerJetpackFrame(int) {}
    virtual void updatePlayerBirdFrame(int) {}
    virtual void updatePlayerRollFrame(int) {}
    virtual void updatePlayerDartFrame(int) {}
    virtual void updatePlayerSwingFrame(int) {}
    virtual void toggleFlyMode(bool on, bool noEffects);
    virtual void toggleBirdMode(bool on, bool noEffects);
    virtual void toggleRollMode(bool on, bool noEffects);
    virtual void toggleDartMode(bool on, bool noEffects);
    virtual void toggleRobotMode(bool on, bool noEffects);
    virtual void toggleSpiderMode(bool on, bool noEffects);
    virtual void toggleSwingMode(bool on, bool noEffects);
    virtual void switchedToMode(GameObjectType);
    virtual void flipGravity(bool flip, bool noEffects);
    virtual void togglePlayerScale(bool mini, bool noEffects);
    virtual void updateTimeMod(float speed, bool noEffects);
    virtual void startDashing(DashRingObject*);
    virtual void stopDashing();
    virtual void spiderTestJump(bool);
    virtual void bumpPlayer(float mod, int objectType, bool noEffects, GameObject*);
    virtual void propellPlayer(float mod, bool noEffects, int objectType);
    virtual void hitGround(GameObject*, bool notFlipped);
    virtual void incrementJumps() { ++m_jumps; if (m_playEffects) fx("jump counted"); }
    virtual void copyAttributes(PlayerObject*);
    virtual void resetTouchedRings(bool);
    virtual void redirectPlayerForce(float rotation, float mod, float min, float max);
    virtual void placeStreakPoint() {}
    virtual void resetStreak() {}
    virtual void saveToCheckpoint(PlayerCheckpoint*);
    virtual void loadFromCheckpoint(PlayerCheckpoint*);

    // ---- helpers
    void fx(char const* what);
    bool flying() const { return m_isShip || m_isBird || m_isDart || m_isSwing; }
    bool cube() const { return !flying() && !m_isBall && !m_isRobot && !m_isSpider; }
    double flip() const { return m_isUpsideDown ? -1.0 : 1.0; }
    float grav() const { return m_isUpsideDown ? -1.f : 1.f; }
    bool mini() const { return m_vehicleSize != 1.f; }
    float xPerTick() const { return static_cast<float>(m_playerSpeed * m_speedMultiplier * 0.25); }
    float boxSize() const { return (m_isDart ? 10.f : m_isSpider ? 27.f : 30.f) * m_vehicleSize; }
    float halfHeight() const { return (m_isDart ? 20.f : m_isSpider ? 27.f : 30.f) * m_vehicleSize * 0.5f; } // against floor and ceiling
    CCRect getObjectRect() const { return getObjectRect(1.f, 1.f); }
    CCRect getObjectRect(float kx, float ky) const { float s = boxSize(); return {m_pos.x - s * kx / 2, m_pos.y - s * ky / 2, s * kx, s * ky}; }
    void setYVelocity(double v) { double whole = std::trunc(v); m_yVelocity = v == whole ? v : whole + std::round((v - whole) * 1000.0) / 1000.0; }
    bool playerIsFalling() const { // 0x4f86d0
        if (!m_isUpsideDown) return m_yVelocity < 2 * m_gravity;
        return m_yVelocity > (m_fixGravityBug || m_isPlatformer || m_isSwing ? -2 : 2) * m_gravity;
    }
    void setMode(bool& flag, bool on, GameObjectType type, bool halve, bool noEffects);
    void updateJump(double dt);
    // ---- how the icon turns (gd_physics.hpp)
    void updateRotation(float dt);
    void updateRotation(float dt, float to);
    void updateShipRotation(float dt);
    float convertToClosestRotation(float r);
    void stopRotation() { m_isRotating = m_ballSpinning = m_isBallRotating = false; m_rotationSpeed = 0; }
    void runNormalRotation();
    void runBallRotation(float speed);
    void runBallRotation2();
    void jumpRotation() { if (m_isBall) runBallRotation2(); else { stopRotation(); runNormalRotation(); } }
    double jumpVelocity(double k) const;
    void boostPlayer(double v) { m_isRising = true; m_touchingGround = m_isOnGround = false; m_isAccelerating = true; setYVelocity(v);
        if (cube()) { m_ballSpinning = m_isBallRotating = false; m_isRotating = true; m_rotationSpeed = (m_isUpsideDown ? 180.f : -180.f) / (mini() ? 0.666666687f : 0.866666675f); } }
    void hitGroundNoJump(GameObject* o) { bool g = m_isOnGround, t = m_touchingGround; double l = m_lastLandTime; hitGround(o, true); m_isOnGround = g; m_touchingGround = t; m_lastLandTime = l; }
    void clearLogs();
    void die(GameObject* by);                 // a wall, a block's side or a squeeze
    void updateCollide(bool head, double y, GameObject* o);
    void collidedWithObject(GameObject* o, CCRect r);
    void collidedWithSlope(GameObject* o);
    void postCollision();
};
// ---- layer -------------------------------------------------------------------------
struct LevelStub { std::string m_levelName = "offline"; };
struct LevelSettingsStub { bool m_twoPlayerMode = false, m_fixRadiusCollision = false; };
struct GJGameState {
    bool m_isDualMode = false, m_isFreeMode = false, m_disableCameraGridSnap = false, m_flyGroundActive = false, m_isFlipped = false;
    bool m_unlinkDualGravity = false;
    float m_cameraZoom = 1.f, m_lastModeHeight = 0, m_portalY = 0, m_flyCameraTargetY = 0;
    CCPoint m_cameraOffset;
    unsigned m_commandIndex = 0;
    GameObject *m_lastActivatedPortal1 = nullptr, *m_lastActivatedPortal2 = nullptr;
    float m_timeModRelated = 0; bool m_timeModRelated2 = false;
    std::map<std::pair<int, int>, int> m_activatedObjectIDs; // (object, player) -> last tick it touched
    int m_dualRelated = static_cast<int>(GameObjectType::CubePortal);
    float m_teleportCameraEaseTimer = 0;
};
struct PlayerButtonCommand { int m_button = 1; bool m_isPush = false, m_isPlayer2 = false; int m_step = 0; double m_timestamp = 0; };

struct GJBaseGameLayer : CCLayer {
    PlayerObject *m_player1 = nullptr, *m_player2 = nullptr;
    CCArray* m_objects = nullptr;
    CCLayer* m_objectLayer = nullptr;
    GJGameState m_gameState;
    LevelSettingsStub* m_levelSettings = nullptr;
    LevelStub* m_level = nullptr;
    std::vector<PlayerButtonCommand> m_queuedButtons;
    int m_currentStep = 0; double m_timestamp = 0;
    bool m_isBetweenSteps = false, m_clickBetweenSteps = false, m_clickOnSteps = false, m_isPlatformer = false;
    std::vector<GameObject*> m_solidCollisionObjects, m_hazardCollisionObjects;

    // ---- the level
    float m_floor = 90, m_ceil = 1e6f;                    // GD's ground; m_ceil is only for play.cpp
    std::function<void(float, float&, float&)> m_tunnel;  // play.cpp: x -> lowest and highest y the wave's center may have
    std::vector<GameObject*> m_boxes;                     // every object, sorted by x
    float m_widest = 300;
    std::map<int, CCArray*> m_groupObjects;
    std::set<std::pair<int, int>> m_triggeredIDs;         // touch triggers already used
    std::set<GameObject*> m_coins;
    // ---- what happened
    std::map<std::string, int> m_fx;
    struct Delivered { int tick; bool down; int player; };
    std::vector<Delivered> m_delivered;                   // button changes that reached the players
    int m_tick = 0;
    unsigned m_dice = 1;                                  // picks the exit of a random teleport

    void fx(std::string const& what) { ++m_fx[what]; }
    PlayerObject* other(PlayerObject* p) { return p == m_player1 ? m_player2 : m_player1; }
    CCArray* getGroup(int id) { auto& g = m_groupObjects[id]; if (!g) g = new CCArray; return g; }

    // ---- what the mod hooks
    virtual void handleButton(bool down, int button, bool isPlayer1);
    virtual void processCommands(float dt, bool isHalfTick, bool isLastTick);
    virtual void collisionCheckObjects(PlayerObject* p, std::vector<GameObject*>* objs, int n, float dt);
    virtual int checkCollisions(PlayerObject* p, float dt, bool ignoreDamage);
    virtual void toggleGroupTriggered(int, bool, std::vector<int> const&, int, int) { fx("group toggled"); }
    virtual void spawnGroup(int, bool, double, std::vector<int> const&, int, int) { fx("group spawned"); }
    virtual void playerTouchedTrigger(PlayerObject*, EffectGameObject*);
    virtual void playerTouchedRing(PlayerObject*, RingObject*);
    virtual bool canBeActivatedByPlayer(PlayerObject*, EffectGameObject*);
    virtual void teleportPlayer(TeleportPortalObject*, PlayerObject*);
    virtual void gameEventTriggered(GJGameEvent e, int, int) { fx("event " + std::to_string(static_cast<int>(e))); }
    virtual void lightningFlash(CCPoint, CCPoint, ccColor3B, float, float, int, bool, float) { fx("lightning"); }
    virtual void toggleGlitter(bool on) { fx(on ? "glitter on" : "glitter off"); }
    virtual void playGravityEffect(bool) { fx("gravity effect"); }
    virtual void destroyPlayer(PlayerObject* p, GameObject* o) { if (testgame::kill) testgame::kill(p, o); }
    virtual void destroyObject(GameObject* o) { o->m_isDisabled = o->m_isDisabled2 = true; fx("block broken"); }
    virtual void collectedObject(EffectGameObject* o) { o->m_isDisabled = o->m_isDisabled2 = true; fx("collected"); }
    virtual void flipGravity(PlayerObject*, bool flip, bool noEffects);
    virtual void toggleFlipped(bool on, bool) { if (m_gameState.m_isFlipped != on) { m_gameState.m_isFlipped = on; fx("mirrored"); } }
    virtual void playerWillSwitchMode(PlayerObject*, GameObject*);
    virtual void updateDualGround(PlayerObject*, int type, bool instant, float duration);
    virtual void toggleDualMode(GameObject*, bool dual, PlayerObject*, bool noEffects);
    virtual void bumpPlayer(PlayerObject*, EffectGameObject*);
    virtual void playExitDualEffect(PlayerObject*) { fx("exit dual effect"); }
    virtual void animateInDualGroundNew(GameObject* portal, float height, bool) ;

    float getGroundHeightForMode(int type);
    float getMinPortalY() { auto& g = m_gameState; return std::max(m_floor, g.m_flyCameraTargetY - g.m_lastModeHeight * 0.5f / g.m_cameraZoom + g.m_cameraOffset.y); }
    float getMaxPortalY() { return getMinPortalY() + m_gameState.m_lastModeHeight / m_gameState.m_cameraZoom; }
    bool bounded(PlayerObject* p) { return !m_gameState.m_isFreeMode && (p->flying() || p->m_isBall || p->m_isSpider || m_gameState.m_isDualMode); }

    // One physics tick of the whole game, in GD's order.
    void gameTick(float dt, bool lastTick);
};
struct PlayLayer : GJBaseGameLayer {
    static PlayLayer* get() { return testgame::playLayer; }
    std::function<void()> m_onReset;
    void destroyPlayer(PlayerObject* p, GameObject* o) override {
        if (p->m_isDead) return;
        p->m_isDead = true; p->playerDestroyed(false);
        if (testgame::kill) testgame::kill(p, o);
    }
    virtual void resetLevel() { if (m_onReset) m_onReset(); }
    virtual void onQuit() {}
    void toggleGlitter(bool on) override { GJBaseGameLayer::toggleGlitter(on); }
    void playGravityEffect(bool f) override { GJBaseGameLayer::playGravityEffect(f); }
};
struct LevelEditorLayer : GJBaseGameLayer {
    virtual void playerTookDamage(PlayerObject*) { fx("took damage"); }
    virtual void onStopPlaytest() {}
    void destroyPlayer(PlayerObject* p, GameObject*) override { playerTookDamage(p); }
};
struct GameManager {
    PlayLayer* m_playLayer = nullptr; LevelEditorLayer* m_levelEditorLayer = nullptr;
    static GameManager* get() { static GameManager g; return &g; }
};

#include "gd_physics.hpp"
