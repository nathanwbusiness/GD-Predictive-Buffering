#pragma once
// The bodies for gd.hpp: how 2.2091 moves a player and what touching things does.

inline void PlayerObject::fx(char const* what) { if (m_gameLayer) m_gameLayer->fx(what); }

// ---- objects ------------------------------------------------------------------
inline void EnhancedGameObject::activatedByPlayer(PlayerObject* p) {
    m_activated = true;
    if (canMultiActivate(p->m_isPlatformer)) return;
    auto* gl = p->m_gameLayer;
    (gl && p == gl->m_player2 ? m_activatedByPlayer2 : m_activatedByPlayer1) = true;
}
inline bool EnhancedGameObject::hasBeenActivatedByPlayer(PlayerObject* p) {
    if (canMultiActivate(p->m_isPlatformer)) return false;
    auto* gl = p->m_gameLayer;
    return gl && p == gl->m_player2 ? m_activatedByPlayer2 : m_activatedByPlayer1;
}

// ---- movement -------------------------------------------------------------------
inline void PlayerObject::updateTimeMod(float speed, bool noEffects) {
    if (m_playerSpeed == speed) return;
    m_playerSpeed = speed;
    struct T { float s; double mult, start, g; };
    static constexpr T table[] = {{0.7f, 5.980002, 10.620032, 0.940199}, {0.9f, 5.770002, 11.180032, 0.958199},
        {1.1f, 5.870002, 11.420032, 0.957199}, {1.3f, 6.000002, 11.230032, 0.961199}, {1.6f, 6.000002, 11.230032, 0.961199}};
    for (auto& t : table) if (std::abs(t.s - speed) < 0.01f) { m_speedMultiplier = t.mult; m_yStart = t.start; m_gravity = t.g; }
    if (!noEffects && !m_maybeReducedEffects) fx("speed flash");
}
inline double PlayerObject::jumpVelocity(double k) const { return m_yStart * k * (mini() ? 0.8 : 1.0); }

// Extra height when jumping off a slope that goes up.
namespace gdp {
    inline double slopeBoost(PlayerObject const* p, double rel, double top, double k) {
        double v = p->m_slopeVelocity * p->flip();
        if (!(p->m_isOnSlope || p->m_wasOnSlope) || v <= 0) return rel;
        double on = p->m_totalTime - p->m_slopeStartTime;
        double part = k == 0.5 ? 1 : p->m_isBall ? 1 : on < 0.1 ? std::clamp(on * 10, 0.4, 1.0) : 1.0;
        return std::min(rel + v * part * k, 1.4 * top);
    }
}

inline void PlayerObject::updateJump(double dt) { // dt: 0.225 for a full tick
    double f = flip();
    if (flying()) {
        double size = mini() ? 0.85 : 1.0;
        bool falling = playerIsFalling();
        double lo = -6.4 / size, hi = 8.0 / size;
        auto keepIn = [&](double v) { return m_isAccelerating ? v : std::clamp(v, lo, hi); };
        if (m_jumpBuffered) m_touchingGround = false;
        if (m_isDart) {
            m_yVelocity = (m_jumpBuffered ? 1 : -1) * f * m_playerSpeed * m_speedMultiplier;
            if (falling) m_isRising = false;
            return;
        }
        double v = m_yVelocity * f;
        if (v > lo && v < hi) m_isAccelerating = false;
        if (m_isShip) {
            // Boosted (a red orb) and on the way down, it lifts even with the button up (0x4ea846).
            bool lift = m_isAccelerating ? v < 0 && (m_jumpBuffered || falling) : m_jumpBuffered;
            double k = lift ? -1.0 : m_jumpBuffered || falling ? 0.8 : 1.2;
            double m = m_jumpBuffered && falling ? 0.5 : 0.4;
            v = keepIn(v - 0.958199 * (lift ? 1.0 : m_gravityMod) * dt * k * m / size);
        } else if (m_isBird) {
            if (m_jumpBuffered && m_stateRingJump) {
                m_stateRingJump = false;
                double top = mini() ? 8 * 0.85 : 7.0;
                v = std::max(v, gdp::slopeBoost(this, top, top, 0.5));
                m_isOnGround = false;
                incrementJumps();
                setYVelocity(v * f); falling = playerIsFalling();
            }
            v = keepIn(v - 0.958199 * m_gravityMod * dt * 0.5 * (falling ? 0.8 : 1.2) / size);
        } else { // swing
            if (m_jumpBuffered && m_stateRingJump) {
                m_stateRingJump = false;
                double old = m_yVelocity;
                flipGravity(!m_isUpsideDown, true);
                f = flip(); v = old * 0.8 * f;
                m_isOnGround = false;
                incrementJumps();
            }
            v -= 0.958199 * m_gravityMod * dt * (mini() ? 0.6 : 0.4);
            if (!m_isAccelerating) v = std::clamp(v, -8.0, 8.0);
        }
        setYVelocity(v * f);
        if (playerIsFalling()) m_isRising = false;
        return;
    }
    double g = (m_isBall || m_isSpider ? 0.958199 * 0.6 : m_isRobot ? m_gravity * 0.9 : m_gravity) * m_gravityMod;
    if (m_jumpBuffered && m_isOnGround && (!m_isRobot || m_stateRingJump) && (m_stateNoAutoJump <= 0 || m_stateRingJump)) {
        m_stateRingJump = false; m_touchedPad = false; m_accelerationOrSpeed = 0;
        m_lastJumpTime = m_totalTime;
        if (m_isSpider) { spiderTestJump(true); incrementJumps(); }
        else {
            m_isRising = true; m_touchingGround = m_isOnGround = false;
            if (cube() && !m_isDashing) jumpRotation();
            double k = m_isRobot ? 0.5 : 1.0, top = jumpVelocity(k);
            setYVelocity(gdp::slopeBoost(this, top, top, 0.25) * f);
            if (m_isBall) {
                flipGravity(!m_isUpsideDown, true);
                setYVelocity(m_yVelocity * 0.6);
                m_jumpBuffered = false; m_landedSinceFlip = false;
            }
            incrementJumps();
        }
    } else if (m_isRising) {
        if (m_isRobot && m_jumpBuffered && !m_touchedPad && m_accelerationOrSpeed < 1.5) m_accelerationOrSpeed += dt * 0.1;
        else setYVelocity(m_yVelocity - g * dt * f);
        if (playerIsFalling()) { m_isRising = m_touchingGround = false; m_hasStartedFalling = true; }
    } else {
        if (playerIsFalling()) m_isOnGround = false;
        setYVelocity(std::max((m_yVelocity * f) - g * dt, -15.0) * f);
        if (playerIsFalling() && std::abs(m_yVelocity) > 4) m_touchingGround = false;
        if (m_yVelocity * f < -0.25 && cube() && !m_isRotating && !m_isOnSlope && !m_isDashing) jumpRotation(); // off an edge
    }
    m_wasJumpBuffered = m_jumpBuffered;
    m_wasRobotJump = m_touchedPad;
}

inline void PlayerObject::update(float dt) {
    testgame::fakeNs += testgame::stepNs; ++testgame::physSteps;
    if (m_isDead) return;
    m_lastPosition = m_pos;
    double dx = m_playerSpeed * m_speedMultiplier * dt, dy;
    if (m_isDashing) { m_yVelocity = 0; dy = m_dashY * dx; }
    else {
        updateJump(dt * 0.9);
        dy = m_isDart ? (m_yVelocity > 0 ? 1 : -1) * dx * (mini() ? 2 : 1) : m_yVelocity * dt * 0.9;
    }
    setPosition({static_cast<float>(m_pos.x + dx), static_cast<float>(m_pos.y + dy)});
    // The press counts for orbs from here to the next update.
    m_stateJumpBuffered = m_jumpBuffered; m_statePreJump = m_stateRingJump;
    m_touchedRing = m_touchedCustomRing = m_touchedGravityPortal = m_brokeBlockSincePress = false;
    --m_stateNoAutoJump; --m_stateDartSlide; --m_stateFlipGravity; --m_stateHitHead; // 0x4e8187, what the letter blocks said
}

// ---- how the icon turns ------------------------------------------------------------
// Only turned objects care: they're tested against the player's own turned box.
namespace gdp {
    inline float slerp(float a, float b, float t) { // 0x84c80
        float s1 = std::sin(a / 2), c1 = std::cos(a / 2), s2 = std::sin(b / 2), c2 = std::cos(b / 2), d = c1 * c2 + s1 * s2;
        if (d < 0) { d = -d; s2 = -s2; c2 = -c2; }
        float k1 = 1 - t, k2 = t;
        if (1 - d > 0.0001f) { float w = std::acos(d), s = std::sin(w); k1 = std::sin(w * k1) / s; k2 = std::sin(w * k2) / s; }
        return 2 * std::atan2(s1 * k1 + s2 * k2, c1 * k1 + c2 * k2);
    }
}
inline void PlayerObject::runNormalRotation() { // 0x4eb4d0
    if (flying() || m_isRobot || m_isSpider || m_isDashing) return;
    m_isRotating = true;
    m_rotationSpeed = (m_isUpsideDown ? -180.f : 180.f) / (mini() ? 0.333333343f : 0.433333337f);
}
namespace gdp {
    inline float ballTime(PlayerObject const* p) {
        float v = p->m_playerSpeed;
        return (p->mini() ? 0.8f : 1.f) * (v == 0.7f ? 1.24056375f : v == 1.1f ? 0.804243445f : v == 1.3f ? 0.665769279f : v == 1.6f ? 0.540937483f : 1.f);
    }
}
inline void PlayerObject::runBallRotation(float speed) { // 0x4eb600
    if (m_isDashing || m_isPlatformer) return;
    m_isBallRotating = speed != 1; m_rotateSpeed = speed;
    m_rotationSpeed = (m_isUpsideDown ? -120.f : 120.f) / (0.2f * gdp::ballTime(this));
    m_isRotating = true;
}
inline void PlayerObject::runBallRotation2() { // 0x4eb730
    if (m_isDashing) return;
    m_ballSpinning = true;
    m_rotationSpeed = (m_isUpsideDown ? 340.f : -340.f) / (0.8f * gdp::ballTime(this));
}
inline float PlayerObject::convertToClosestRotation(float r) { // 0x4eb3b0: a cube settles on the nearest side
    if (!cube() || m_isDashing) return r;
    float now = static_cast<float>(static_cast<int>(m_rot) % 360), before = r;
    if (r > now) do { before = r; r -= 90; } while (r > now);
    else if (now > r) do { before = r; r += 90; } while (now > r);
    return std::abs(now - before) > std::abs(now - r) ? r : before;
}
inline void PlayerObject::updateRotation(float dt, float to) { // 0x4ef5b0
    if (m_isDashing) return;
    float k = m_playerSpeed * 0.174999997f;
    if (m_isShip) k *= 0.5f;
    else if (!flying() && !m_isBall && m_isOnGround && !m_isOnSlope && !m_wasOnSlope) k *= 3;
    setRotation(gdp::slerp(m_rot * 0.0174532924f, to * 0.0174532924f, std::min(dt, k * dt)) * 57.2957802f);
}
inline void PlayerObject::updateShipRotation(float dt) { // 0x4eefa0
    if (m_isOnSlope || m_isDashing) return;
    float dx = m_pos.x - m_lastPlayerPos.x, dy = -(m_pos.y - m_lastPlayerPos.y);
    if (dx * dx + dy * dy < 1.2f * dt) return;
    float to = std::atan2(dy, dx), k = m_isDart ? (mini() ? 0.4f : 0.25f) : 0.15f;
    if (m_isBird) { to *= -0.4f; to = m_isUpsideDown ? std::min(0.1f, to) : std::max(-0.1f, to); k = 0.07f; }
    setRotation(gdp::slerp(m_rot * 0.0174532924f, to, std::min(dt, k * dt)) * 57.2957802f);
}
inline void PlayerObject::updateRotation(float dt) { // 0x4ef390, once a tick after the collisions
    if (m_isDashing) return;
    if (!m_isBall) {
        if (m_isOnSlope) updateRotation(dt, convertToClosestRotation(m_slopeAngleRadians * (m_slopeIsDownhill != m_isUpsideDown ? 57.2957802f : -57.2957802f)));
        else if (flying()) updateShipRotation(dt);
        else if (m_isOnGround && m_yVelocity * flip() >= -0.25 && !m_wasOnSlope) { stopRotation(); updateRotation(dt, convertToClosestRotation(0)); }
        else if ((m_isRobot || m_isSpider) && !m_wasOnSlope) updateRotation(dt * 0.5f, 0);
    }
    if (m_rotationSpeed != 0) setRotation(m_rot + dt / 60 * m_rotationSpeed * (m_isBallRotating && m_isBall ? m_rotateSpeed : 1));
}

// ---- the button -----------------------------------------------------------------
inline bool PlayerObject::pushButton(PlayerButton b) {
    m_holdingButtons[static_cast<int>(b)] = true;
    if (m_isLocked || b != PlayerButton::Jump) return false;
    m_jumpBuffered = m_stateRingJump = true;
    m_ringJumpedSincePress = false;
    m_usedRings.clear();
    m_stateJumpBuffered = m_statePreJump = true;
    m_touchedRing = m_touchedCustomRing = m_touchedGravityPortal = m_brokeBlockSincePress = false;
    if (m_touchingRings->count() == 0) {
        if (!flying() && m_isOnGround && !m_isDashing) updateJump(0);
        return true;
    }
    std::vector<RingObject*> rings;
    for (auto* o : m_touchingRings->v) rings.push_back(static_cast<RingObject*>(o));
    std::stable_partition(rings.begin(), rings.end(), [](RingObject* r) { return r->m_objectType == GameObjectType::CustomRing; });
    for (auto* r : rings) {
        ringJump(r, false);
        if (r->m_claimTouch) { m_jumpBuffered = false; break; }
    }
    return true;
}
inline bool PlayerObject::releaseButton(PlayerButton b) {
    m_holdingButtons[static_cast<int>(b)] = false;
    if (m_isLocked || b != PlayerButton::Jump) return false;
    m_jumpBuffered = m_stateRingJump = false; m_touchedPad = true;
    if (m_isDashing) stopDashing();
    return true;
}
inline void PlayerObject::resetTouchedRings(bool all) {
    std::erase_if(m_touchingRings->v, [&](CCObject* o) { return all || !m_touchedRings.count(static_cast<GameObject*>(o)->m_uniqueID); });
    m_touchedRings.clear();
}

// ---- modes, gravity, size --------------------------------------------------------
inline void PlayerObject::setMode(bool& flag, bool on, GameObjectType type, bool halve, bool noEffects) {
    if (flag == on) return;
    m_gameModeChangedTime = m_totalTime;
    if (on) switchedToMode(type);
    flag = on;
    stopRotation();
    if (type == GameObjectType::ShipPortal || type == GameObjectType::UfoPortal || type == GameObjectType::WavePortal || on) {
        if (type != GameObjectType::BallPortal) setRotation(0);
    }
    if (!on && (type == GameObjectType::BallPortal || type == GameObjectType::SwingPortal)) setRotation(m_isUpsideDown ? 180 : 0);
    if (halve) setYVelocity(m_yVelocity * 0.5);
    if (halve) m_isOnGround = m_touchingGround = false;
    if (on && (type == GameObjectType::RobotPortal || type == GameObjectType::SpiderPortal)) m_accelerationOrSpeed = 1.5;
    if (on && !noEffects) spawnPortalCircle({255, 255, 255}, 50);
    updatePlayerArt(); updatePlayerGlow();
}
inline void PlayerObject::toggleFlyMode(bool on, bool n) { if (m_isShip != on) updatePlayerShipFrame(1); setMode(m_isShip, on, GameObjectType::ShipPortal, true, n); }
inline void PlayerObject::toggleBirdMode(bool on, bool n) { if (m_isBird != on) updatePlayerBirdFrame(1); setMode(m_isBird, on, GameObjectType::UfoPortal, true, n); }
inline void PlayerObject::toggleRollMode(bool on, bool n) { if (m_isBall != on) updatePlayerRollFrame(1); setMode(m_isBall, on, GameObjectType::BallPortal, false, n); }
inline void PlayerObject::toggleDartMode(bool on, bool n) { if (m_isDart != on) updatePlayerDartFrame(1); setMode(m_isDart, on, GameObjectType::WavePortal, true, n); }
inline void PlayerObject::toggleRobotMode(bool on, bool n) { setMode(m_isRobot, on, GameObjectType::RobotPortal, false, n); }
inline void PlayerObject::toggleSpiderMode(bool on, bool n) { setMode(m_isSpider, on, GameObjectType::SpiderPortal, false, n); }
inline void PlayerObject::toggleSwingMode(bool on, bool n) { if (m_isSwing != on) updatePlayerSwingFrame(1); setMode(m_isSwing, on, GameObjectType::SwingPortal, true, n); }
inline void PlayerObject::switchedToMode(GameObjectType t) {
    if (t != GameObjectType::ShipPortal) toggleFlyMode(false, false);
    if (t != GameObjectType::UfoPortal) toggleBirdMode(false, false);
    if (t != GameObjectType::BallPortal) toggleRollMode(false, false);
    if (t != GameObjectType::WavePortal) toggleDartMode(false, false);
    if (t != GameObjectType::RobotPortal) toggleRobotMode(false, false);
    if (t != GameObjectType::SpiderPortal) toggleSpiderMode(false, false);
    if (t != GameObjectType::SwingPortal) toggleSwingMode(false, false);
}
inline void PlayerObject::clearLogs() {
    for (auto* d : {m_collisionLogTop, m_collisionLogBottom, m_collisionLogLeft, m_collisionLogRight}) d->removeAllObjects();
}
inline void PlayerObject::flipGravity(bool flip, bool noEffects) {
    if (m_isUpsideDown == flip) return;
    m_isUpsideDown = flip;
    m_lastFlipTime = m_totalTime;
    m_collidedTopMinY = m_collidedBottomMaxY = 0;
    clearLogs();
    m_lastCollisionBottom = m_lastCollisionTop = m_prevCollisionBottom = m_prevCollisionTop = -1;
    if (m_isOnSlope) m_slopeIsDownhill = !m_slopeIsDownhill;
    if (!m_maybeReducedEffects) {
        setYVelocity(m_yVelocity * 0.5);
        if (!noEffects) spawnPortalCircle({255, 255, 0}, 50);
    }
    m_isOnGround = false;
    if (m_isBall) { stopRotation(); runBallRotation2(); }
}
inline void PlayerObject::togglePlayerScale(bool small, bool noEffects) {
    float to = small ? 0.6f : 1.f;
    if (m_vehicleSize == to) return;
    m_vehicleSize = to;
    if (!noEffects && !m_maybeReducedEffects) spawnScaleCircle();
    if (m_isBall && m_isRotating && !m_isDashing) { stopRotation(); runBallRotation(1); }
}

// ---- dash ----------------------------------------------------------------------
inline void PlayerObject::startDashing(DashRingObject* ring) {
    if (m_isDashing) return;
    stopRotation();
    m_isDashing = true; m_dashRing = ring; m_dashStartTime = m_totalTime; m_lastLandTime = 0;
    double a = -ring->getRotation() + (ring->isFlipX() ? 180 : 0);
    a = std::remainder(a, 360.0);
    if (a > 90) a -= 180;
    if (a < -90) a += 180;
    a = std::clamp(a, -70.0, 70.0);
    m_dashAngle = -a; m_dashX = 1; m_dashY = std::tan(a * 0.017453292519943295);
    m_yVelocity = 0; m_isOnGround = m_touchingGround = false; m_isRising = true;
    updateDashArt();
    if (m_playEffects) fx("dash fire");
}
inline void PlayerObject::stopDashing() { m_isDashing = false; m_dashRing = nullptr; m_lastLandTime = 0; if (m_isBall) runBallRotation(1); updatePlayerArt(); }

// ---- orbs and pads -----------------------------------------------------------------
inline void PlayerObject::ringJump(RingObject* ring, bool) {
    if (m_isDead || !ring || m_usedRings.count(ring->m_uniqueID)) return;
    auto type = ring->m_objectType;
    bool custom = type == GameObjectType::CustomRing, tp = type == GameObjectType::TeleportOrb, normal = !custom && !tp;
    if (!m_statePreJump || m_isDashing || !m_stateJumpBuffered) return;
    bool can = (!m_touchedRing && normal) || (!m_touchedCustomRing && custom) || (!m_touchedGravityPortal && tp);
    if (!can) return;
    m_usedRingThisStep = true;
    m_usedRings.insert(ring->m_uniqueID);
    if (m_gameLayer) m_gameLayer->gameEventTriggered(GJGameEvent::OrbActivated, 0, m_uniqueID);
    (custom ? m_touchedCustomRing : tp ? m_touchedGravityPortal : m_touchedRing) = true;
    m_touchingRings->removeObject(ring);
    if (normal) m_ringJumpedSincePress = true;

    auto flipNow = [&] { // the way orbs flip gravity: through the PlayLayer, or straight on the player
        auto* gm = GameManager::get();
        GJBaseGameLayer* gl = m_playEffects ? static_cast<GJBaseGameLayer*>(gm->m_playLayer) : gm->m_levelEditorLayer;
        if (gl) { gl->flipGravity(this, !m_isUpsideDown, true); if (m_playEffects && !ring->m_hasNoEffects) gl->playGravityEffect(m_isUpsideDown); }
        else flipGravity(!m_isUpsideDown, true);
    };
    if (custom) {} // only sets off its group, below
    else if (tp) { m_gameLayer->teleportPlayer(static_cast<TeleportPortalObject*>(ring), this); m_stateRingJump = false; }
    else if (type == GameObjectType::SpiderOrb) {
        if (ring->isFacingDown() != m_isUpsideDown) flipGravity(!m_isUpsideDown, true);
        spiderTestJump(true); m_stateRingJump = false;
    }
    else if (type == GameObjectType::DashRing || type == GameObjectType::GravityDashRing) {
        if (type == GameObjectType::GravityDashRing) flipNow();
        startDashing(static_cast<DashRingObject*>(ring)); m_stateRingJump = false;
    }
    else {
        m_stateRingJump = false;
        if (type == GameObjectType::DropRing) {
            double v = m_isSpider ? 16.5 : m_isBird ? 14 * 0.8 : m_isShip || m_isDart || m_isSwing ? 14 : 15;
            setYVelocity(-v * flip()); m_isAccelerating = true; m_isOnGround = m_touchingGround = false;
            if (m_isBall || m_isSwing) m_jumpBuffered = false;
            if (!m_isDashing) jumpRotation();
        } else {
            m_isRising = true; m_touchingGround = m_isOnGround = false;
            double k = 1;
            switch (type) {
                case GameObjectType::GravityRing: k = 0.8; break;
                case GameObjectType::GreenRing: k = m_isShip ? 0.7 : 1; break;
                case GameObjectType::PinkJumpRing: k = m_isShip ? 0.37 : m_isBird ? 0.42 : m_isBall ? 0.77 : 0.72; break;
                case GameObjectType::RedJumpRing:
                    k = m_isShip ? (mini() ? 1.4 : 1) : m_isBird ? (mini() ? 1.36 : 1.02) : m_isBall || m_isSpider ? 1.34 : m_isRobot ? 1.28 : 1.38; break;
                default: k = m_isRobot ? 0.9 : 1; break;
            }
            if (type == GameObjectType::GreenRing) flipNow();
            setYVelocity(jumpVelocity(k) * flip());
            if (m_isBall || m_isSpider) { m_yVelocity *= 0.7; m_jumpBuffered = false; }
            else if (m_isSwing) { m_yVelocity *= 0.6; m_jumpBuffered = false; }
            m_isAccelerating = type == GameObjectType::RedJumpRing;
            m_accelerationOrSpeed = 1.5;
            if (!m_isDashing) jumpRotation();
            if (type == GameObjectType::GravityRing) flipNow();
        }
    }
    ring->spawnCircle();
    spawnCircle();
    ring->activatedByPlayer(this); // teleport orbs too, after teleportPlayer (0x4f7f0e)
    if (custom && m_gameLayer) m_gameLayer->toggleGroupTriggered(ring->m_targetGroupID, true, {}, ring->m_uniqueID, 0);
    incrementJumps();
}
inline void PlayerObject::propellPlayer(float mod, bool, int) {
    m_isRising = true; m_touchingGround = m_isOnGround = m_isOnSlope = false;
    setYVelocity(16.0 * mod * flip() * (mini() ? 0.8 : 1));
    if (m_isBall || m_isSpider || m_isSwing) setYVelocity(m_yVelocity * 0.6);
    m_lastGroundedPos = m_pos;
    if (!m_isDashing) { stopRotation(); if (m_isBall) runBallRotation(1); else runNormalRotation(); }
}
inline void PlayerObject::bumpPlayer(float mod, int type, bool noEffects, GameObject* o) {
    m_touchedPad = true;
    propellPlayer(mod, noEffects, type);
    m_isAccelerating = type == static_cast<int>(GameObjectType::RedJumpPad);
    if (!noEffects) playBumpEffect(type, o);
}
inline void PlayerObject::redirectPlayerForce(float rotation, float mod, float min, float max) {
    double len = std::abs(m_yVelocity) * mod;
    if (max > 0 && len > max) len = max; else if (min > 0 && len < min) len = min;
    m_isAccelerating = true;
    m_yVelocity = std::sin(rotation * 0.0174532925) * len;
}

// ---- spider ------------------------------------------------------------------------
inline void PlayerObject::spiderTestJump(bool) {
    auto* gl = m_gameLayer;
    bool up = !m_isUpsideDown;
    float half = boxSize() / 2;
    float from = m_pos.y, best = up ? from + 3000 : from - 3000;
    bool found = false;
    if (gl->bounded(this)) { best = up ? gl->getMaxPortalY() : gl->getMinPortalY(); found = true; }
    else if (!up) { best = gl->m_floor; found = true; }
    GameObject* ground = nullptr; GameObject* spike = nullptr;
    for (auto* o : gl->m_boxes) {
        if (o->m_isDisabled) continue;
        bool solid = o->m_objectType == GameObjectType::Solid || o->m_objectType == GameObjectType::Breakable;
        bool hazard = o->m_objectType == GameObjectType::Hazard;
        if (!solid && !hazard) continue;
        auto r = o->getObjectRect();
        float reach = solid ? half : 4 * m_vehicleSize;
        if (r.getMaxX() < m_pos.x - reach || r.getMinX() > m_pos.x + reach) continue;
        float edge = up ? r.getMinY() : r.getMaxY();
        if (up ? (edge < from || edge > best) : (edge > from || edge < best)) continue;
        best = edge; found = true;
        ground = solid ? o : nullptr; spike = hazard ? o : nullptr;
    }
    if (!found) return;
    CCPoint a = m_pos;
    setPosition({m_pos.x, up ? best - half : best + half});
    flipGravity(!m_isUpsideDown, true);
    m_yVelocity = m_isUpsideDown ? 1 : -1;
    m_landedSinceFlip = false; m_jumpBuffered = false;
    clearLogs();
    m_lastCollisionBottom = m_lastCollisionTop = m_prevCollisionBottom = m_prevCollisionTop = -1;
    m_lastSpiderFlipTime = m_totalTime;
    m_lastGroundObject = ground;
    playSpiderDashEffect(a, m_pos);
    if (spike) gl->destroyPlayer(this, spike);
}

// ---- touching solids -----------------------------------------------------------------
inline void PlayerObject::die(GameObject* by) {
    m_collidedObject = by;
    if (m_maybeCanRunIntoBlocks) m_maybeIsColliding = true;
    else if (m_gameLayer) m_gameLayer->destroyPlayer(this, by);
}
inline void PlayerObject::hitGround(GameObject* o, bool) {
    double v = m_yVelocity * flip();
    m_yVelocity = 0;
    m_touchingGround = true; m_landedSinceFlip = true; m_stateOnGround = 2;
    if (v <= 5) { m_isOnGround = true; m_lastLandTime = m_totalTime; }
    m_isRising = false; m_isAccelerating = false;
    m_preLastGroundObject = m_lastGroundObject; m_lastGroundObject = o;
    m_lastGroundedPos = m_pos;
    if (!m_isBall) { if (m_isRotating || m_wasOnSlope) stopRotation(); }
    else {
        if ((m_isBallRotating && !m_isOnSlope) || m_ballSpinning) stopRotation();
        if (!m_isRotating && !m_isDashing) { stopRotation(); runBallRotation(1); }
    }
    if (!m_wasTouchingGround && m_gameLayer) m_gameLayer->gameEventTriggered(GJGameEvent::Landing, 0, m_uniqueID);
}
inline void PlayerObject::updateCollide(bool head, double y, GameObject* o) {
    // "bottom" is the side gravity pulls to
    double& keep = head ? m_collidedTopMinY : m_collidedBottomMaxY;
    bool lower = head != m_isUpsideDown; // keep the lowest head hit and the highest foot hit, mirrored upside down
    keep = keep == 0 ? y : lower ? std::min(keep, y) : std::max(keep, y);
    if (!o) return;
    int& last = head ? m_lastCollisionTop : m_lastCollisionBottom;
    if (last == o->m_uniqueID) return;
    last = o->m_uniqueID;
    (head ? m_collisionLogTop : m_collisionLogBottom)->setObject(o, o->m_uniqueID);
}
inline void PlayerObject::collidedWithObject(GameObject* o, CCRect r) {
    auto me = getObjectRect();
    if (!me.intersectsRect(r)) return;
    double f = flip(), half = me.size.height / 2;
    double tol = flying() ? 6 : 10;
    if (m_wasOnSlope) tol += 4;
    double moved = m_pos.y - m_lastPosition.y;
    if (m_wasTeleported) moved = 0;
    // Work with gravity pulling to "low".
    double low = m_isUpsideDown ? -r.getMaxY() : r.getMinY(), high = m_isUpsideDown ? -r.getMinY() : r.getMaxY();
    double y = m_pos.y * f, dy = moved * f, v = m_yVelocity * f;
    bool breakable = o->m_objectType == GameObjectType::Breakable;
    if (!m_isDart || m_stateDartSlide > 0) {
        double feet = y - half + tol;
        if (std::max(feet, feet - dy) >= high && (v <= 0 || m_wasOnSlope)) {
            setPosition({m_pos.x, static_cast<float>((high + half) * f)});
            m_collidedObject = o;
            hitGround(o, true);
            updateCollide(false, high * f, o);
            return;
        }
        double head = y + half - tol;
        if ((flying() || m_isBall || m_stateHitHead > 0) && std::min(head, head - dy) <= low && v >= 0) {
            setPosition({m_pos.x, static_cast<float>((low - half) * f)});
            m_collidedObject = o;
            m_yVelocity = 0; m_isRising = false; m_isAccelerating = false;
            if (breakable && m_isBird) { m_brokeBlockSincePress = true; m_gameLayer->destroyObject(o); return; }
            updateCollide(true, low * f, o);
            return;
        }
    }
    if (!getObjectRect(0.3f, 0.3f).intersectsRect(r)) return;
    if (breakable) { m_gameLayer->destroyObject(o); return; }
    // Right after a flip the game pushes you out instead.
    if (m_lastFlipTime > 0 && m_totalTime - m_lastFlipTime < 0.1 && !m_isDart && y > (low + high) / 2) {
        setPosition({m_pos.x, static_cast<float>((high + half) * f)});
        hitGround(o, true); return;
    }
    if (m_isSpider && m_lastSpiderFlipTime > 0 && m_totalTime - m_lastSpiderFlipTime < 0.04) return;
    die(o);
}
inline void PlayerObject::collidedWithSlope(GameObject* o) {
    auto r = o->getObjectRect(); auto me = getObjectRect();
    if (r.getMaxX() < me.getMinX() || r.getMinX() > me.getMaxX()) return;
    double f = flip();
    bool ceiling = o->m_slopeCeiling;
    bool feetSide = ceiling == m_isUpsideDown;    // the side you can run on
    double s = ceiling ? -1 : 1;                   // solid is on the low side of the line, in this mirror
    double h = r.size.height, w = r.size.width, angle = std::atan2(h, w), half = halfHeight() / std::cos(angle);
    double line = o->slopeYPos(m_pos.x) * s, y = m_pos.y * s;
    double flat = (ceiling ? r.getMaxY() : r.getMinY()) * s, top = (ceiling ? r.getMinY() : r.getMaxY()) * s;
    bool up = o->m_slopeUphill != ceiling;         // rising away from its solid side
    // Its vertical and flat sides are thin blocks.
    if (!up && m_pos.x < r.getMinX() && y - halfHeight() + 10 < top && y + halfHeight() > flat) {
        collidedWithObject(o, {r.getMinX(), r.getMinY(), 1, r.size.height}); return;
    }
    if (y < flat) {
        collidedWithObject(o, {r.getMinX(), ceiling ? r.getMaxY() - 1 : r.getMinY(), r.size.width, 1}); return;
    }
    double snap = std::min(line + half, top + halfHeight());
    double stick = (m_wasOnSlope && m_currentSlope2 == o && !m_isRising && !(flying() && m_jumpBuffered)) ? 4 : 0;
    if (y > snap + stick) return;
    if (o->m_slopeIsHazard || m_isDart) { die(o); if (o->m_slopeIsHazard && m_maybeCanRunIntoBlocks) m_maybeIsColliding = true; return; }
    if (!feetSide && !flying() && !m_isBall) {     // a cube's head against a ceiling slope
        bool fresh = (m_gameModeChangedTime > 0 && m_totalTime - m_gameModeChangedTime < 0.1) || (m_lastFlipTime > 0 && m_totalTime - m_lastFlipTime < 0.1);
        if (!fresh && y < snap - 2) { die(o); return; }
        if (fresh) { setPosition({m_pos.x, static_cast<float>(snap * s)}); setYVelocity(std::min(m_yVelocity * f, -2.0) * f); }
        m_isOnGround = m_touchingGround = false;
        return;
    }
    double raw = h / (w / (m_playerSpeed * m_speedMultiplier)) * (up ? 1 : -1) * s;
    if (m_isRising && m_yVelocity * s > raw * s) return; // jumping off it
    if (y < snap - 20) { if (getObjectRect(0.3f, 0.3f).getMinY() * s < line) die(o); return; }
    setPosition({m_pos.x, static_cast<float>(snap * s)});
    if (!m_wasOnSlope && !m_isOnSlope) m_slopeStartTime = m_totalTime;
    m_isOnSlope = true; m_currentSlope2 = m_currentSlope = o; m_slopeAngleRadians = static_cast<float>(angle);
    m_isCurrentSlopeTop = ceiling; m_slopeIsDownhill = !up; m_collidingWithSlopeId = o->m_uniqueID;
    m_currentSlopeYVelocity = std::abs(raw); m_lastSlopeSnapY = snap * s;
    m_slopeVelocity = static_cast<float>((up ? 1 : -1) * s * std::min(1.1, 0.8 / angle) * 1.4 * std::abs(raw) * (flying() || m_isBall ? 0.75 : 1));
    m_collidedObject = o;
    if (feetSide) hitGround(o, true); else { m_yVelocity = 0; m_isAccelerating = false; }
}
inline void PlayerObject::postCollision() {
    double f = flip();
    if (m_wasOnSlope && !m_isOnSlope && !m_isDashing) {
        double v = m_slopeVelocity * f, on = m_totalTime - m_slopeStartTime;
        m_slopeEndTime = m_totalTime;
        if (v > m_yVelocity * f && v > 0) boostPlayer(m_slopeVelocity * (on < 0.1 ? std::clamp(on * 10, 0.4, 1.0) : 1.0));
        else if (v < 0 && !m_isRising && !m_jumpBuffered) { setYVelocity(-m_currentSlopeYVelocity * f); m_isOnGround = false; }
        m_currentSlope = nullptr;
    }
    if (m_disablePlayerSqueeze) return;
    bool squeezed = false;
    if (m_collidedTopMinY != 0 && m_collidedBottomMaxY != 0)
        squeezed = std::abs(m_collidedTopMinY - m_collidedBottomMaxY) < 0.7 * boxSize();
    for (auto& [id, o] : m_collisionLogTop->v) if (m_collisionLogBottom->v.count(id)) squeezed = true;
    if (squeezed) die(nullptr);
}

// ---- copies ----------------------------------------------------------------------------
inline void PlayerObject::copyAttributes(PlayerObject* o) {
    m_maybeReducedEffects = true;
    m_totalTime = o->m_totalTime;
    m_lastPosition = o->m_lastPosition; m_position = o->m_position;
    setPosition(o->m_pos); m_rot = o->m_rot;
    flipGravity(o->m_isUpsideDown, true);
    m_isPlatformer = o->m_isPlatformer;
    toggleFlyMode(o->m_isShip, true); toggleBirdMode(o->m_isBird, true); toggleRollMode(o->m_isBall, true);
    toggleDartMode(o->m_isDart, true); toggleRobotMode(o->m_isRobot, true); toggleSpiderMode(o->m_isSpider, true); toggleSwingMode(o->m_isSwing, true);
    updateTimeMod(o->m_playerSpeed, true);
    togglePlayerScale(o->m_vehicleSize != 1.f, true);
    m_yVelocity = o->m_yVelocity;
    m_jumpBuffered = o->m_jumpBuffered; m_stateRingJump = o->m_stateRingJump;
    m_maybeReducedEffects = false;
}
inline void PlayerObject::saveToCheckpoint(PlayerCheckpoint* c) {
    testgame::fakeNs += testgame::saveNs;
    c->data = *this; c->pos = m_pos; c->rotation = m_rot;
}
// Keeps GD's oddities: a cube checkpoint doesn't end the mode you're in, a
// dash isn't restored, flying modes turn the PlayLayer's glitter on, and every
// mode but cube reads the PlayLayer.
inline void PlayerObject::loadFromCheckpoint(PlayerCheckpoint* c) {
    testgame::fakeNs += testgame::loadNs;
    auto const& d = c->data;
    m_maybeReducedEffects = true;
    setPosition(c->pos); m_rot = c->rotation;
    flipGravity(d.m_isUpsideDown, true);
    togglePlayerScale(d.m_vehicleSize != 1.f, false);
    updateTimeMod(d.m_playerSpeed, false);
    struct M { bool on; GameObjectType t; void (PlayerObject::*go)(bool, bool); bool glitter; };
    M modes[] = {{d.m_isShip, GameObjectType::ShipPortal, &PlayerObject::toggleFlyMode, true}, {d.m_isBall, GameObjectType::BallPortal, &PlayerObject::toggleRollMode, false},
        {d.m_isBird, GameObjectType::UfoPortal, &PlayerObject::toggleBirdMode, true}, {d.m_isSwing, GameObjectType::SwingPortal, &PlayerObject::toggleSwingMode, true},
        {d.m_isDart, GameObjectType::WavePortal, &PlayerObject::toggleDartMode, true}, {d.m_isRobot, GameObjectType::RobotPortal, &PlayerObject::toggleRobotMode, false},
        {d.m_isSpider, GameObjectType::SpiderPortal, &PlayerObject::toggleSpiderMode, false}};
    bool was[7] = {m_isShip, m_isBall, m_isBird, m_isSwing, m_isDart, m_isRobot, m_isSpider};
    for (int i = 0; i < 7; ++i) {
        if (!modes[i].on) continue;
        auto* pl = GameManager::get()->m_playLayer;
        if (!pl) { std::fprintf(stderr, "CRASH: loadFromCheckpoint in a mode other than cube with no PlayLayer\n"); std::abort(); }
        if (pl->m_gameState.m_isDualMode) pl->m_gameState.m_lastActivatedPortal1 = pl->m_gameState.m_lastActivatedPortal2;
        m_lastActivatedPortal = pl->m_gameState.m_lastActivatedPortal1;
        if (m_lastActivatedPortal) m_lastPortalPos = m_lastActivatedPortal->getPosition();
        switchedToMode(modes[i].t);
        (this->*modes[i].go)(true, true);
        if (modes[i].glitter) pl->toggleGlitter(true);
        std::fill(was, was + 7, false); was[i] = true;
    }
    // The rest of the fields come back as they were, except the dash and the modes above.
    PlayerData keep = *this;
    static_cast<PlayerData&>(*this) = d;
    m_isShip = was[0]; m_isBall = was[1]; m_isBird = was[2]; m_isSwing = was[3]; m_isDart = was[4]; m_isRobot = was[5]; m_isSpider = was[6];
    m_isDashing = keep.m_isDashing; m_dashX = keep.m_dashX; m_dashY = keep.m_dashY; m_dashAngle = keep.m_dashAngle; m_dashRing = keep.m_dashRing;
    m_isPlatformer = keep.m_isPlatformer; m_jumpBuffered = keep.m_jumpBuffered;
    m_lastPortalPos = keep.m_lastPortalPos; m_lastActivatedPortal = keep.m_lastActivatedPortal;
    m_maybeReducedEffects = false;
}

// ---- layer: floor, ceiling, portals ------------------------------------------------------
inline float GJBaseGameLayer::getGroundHeightForMode(int type) {
    switch (static_cast<GameObjectType>(type)) {
        case GameObjectType::ShipPortal: case GameObjectType::UfoPortal: case GameObjectType::WavePortal: case GameObjectType::SwingPortal: return 300;
        case GameObjectType::BallPortal: return 240;
        default: return 270;
    }
}
inline void GJBaseGameLayer::animateInDualGroundNew(GameObject* portal, float h, bool) {
    auto& g = m_gameState;
    g.m_portalY = portal ? portal->getRealPosition().y : 0;
    float low = g.m_portalY - h / 2;
    if (!g.m_disableCameraGridSnap) low = std::floor(low / 30) * 30;
    g.m_flyCameraTargetY = std::max(90.f, low) + h / 2;
    g.m_lastModeHeight = h;
    g.m_flyGroundActive = true;
}
inline void GJBaseGameLayer::updateDualGround(PlayerObject* p, int type, bool instant, float) {
    auto& g = m_gameState;
    if (type != 23 && type != 24) g.m_dualRelated = type; else type = g.m_dualRelated;
    float h = getGroundHeightForMode(type);
    if (g.m_isDualMode) {
        if (h == 240) h = 270;
        auto* o = other(p);
        int t2 = o->m_isShip ? 5 : o->m_isBird ? 19 : o->m_isBall ? 16 : o->m_isDart ? 26 : o->m_isSwing ? 41 : o->m_isSpider ? 33 : 6;
        float h2 = getGroundHeightForMode(t2);
        h = std::max(h, h2 == 240 ? 270 : h2);
    }
    bool spider = type == static_cast<int>(GameObjectType::SpiderPortal);
    if (!g.m_isFreeMode && (h != 270 || spider || g.m_isDualMode)) animateInDualGroundNew(g.m_lastActivatedPortal1, h, instant);
    else g.m_flyGroundActive = false;
}
inline void GJBaseGameLayer::playerWillSwitchMode(PlayerObject* p, GameObject* o) {
    auto& g = m_gameState;
    if (g.m_isDualMode && p == m_player2) g.m_lastActivatedPortal2 = o;
    g.m_lastActivatedPortal1 = o;
    if (auto* e = dynamic_cast<EffectGameObject*>(o)) { g.m_isFreeMode = e->m_cameraIsFreeMode; g.m_disableCameraGridSnap = e->m_cameraDisableGridSnap; }
    int type = static_cast<int>(o->m_objectType);
    updateDualGround(p, type, false, 0.5f);
    gameEventTriggered(GJGameEvent::PortalActivated, 0, p->m_uniqueID);
    bool fly = type == 5 || type == 19 || type == 26 || type == 41;
    if (!fly) toggleGlitter(false);
    if (g.m_isDualMode && !(m_levelSettings && m_levelSettings->m_twoPlayerMode) && !g.m_unlinkDualGravity) {
        auto* q = other(p);
        bool same = (type == 5 && q->m_isShip) || (type == 19 && q->m_isBird) || (type == 16 && q->m_isBall) || (type == 33 && q->m_isSpider) ||
            (type == 27 && q->m_isRobot) || (type == 41 && q->m_isSwing) || (type == 6 && q->cube());
        if (same) p->flipGravity(!q->m_isUpsideDown, true);
    }
}
inline void GJBaseGameLayer::flipGravity(PlayerObject* p, bool flip, bool noEffects) {
    if (p->m_isUpsideDown == flip) return;
    p->flipGravity(flip, noEffects);
    if (m_gameState.m_unlinkDualGravity || !m_gameState.m_isDualMode || (m_levelSettings && m_levelSettings->m_twoPlayerMode)) return;
    auto *a = m_player1, *b = m_player2;
    if (a->m_isShip != b->m_isShip || a->m_isBall != b->m_isBall || a->m_isBird != b->m_isBird || a->m_isSpider != b->m_isSpider ||
        a->m_isRobot != b->m_isRobot || a->m_isSwing != b->m_isSwing) return;
    (p == a ? b : a)->flipGravity(!flip, noEffects); // so the hidden player flips player 1 here
}
inline void GJBaseGameLayer::toggleDualMode(GameObject* o, bool dual, PlayerObject* p, bool noEffects) {
    auto& g = m_gameState;
    if (g.m_isDualMode == dual) return;
    auto *a = m_player1, *b = m_player2;
    if (dual) {
        g.m_isDualMode = true;
        g.m_lastActivatedPortal1 = g.m_lastActivatedPortal2 = o;
        b->m_isDead = false; b->copyAttributes(a);
        if (m_levelSettings && m_levelSettings->m_twoPlayerMode) { b->m_jumpBuffered = b->m_stateRingJump = false; }
        else b->m_holdingButtons = a->m_holdingButtons;
        if (!g.m_unlinkDualGravity) { b->flipGravity(!a->m_isUpsideDown, true); b->m_yVelocity = -a->m_yVelocity; }
        b->m_isOnGround = false;
        updateDualGround(a, 23, false, 0.5f);
        if (!noEffects) b->spawnDualCircle();
    } else {
        g.m_isDualMode = false;
        if (p == b) { a->copyAttributes(b); a->m_isOnGround = b->m_isOnGround; }
        b->releaseButton(PlayerButton::Jump);
        updateDualGround(a, 24, false, 0.5f);
        if (!noEffects) playExitDualEffect(b);
    }
}
inline bool GJBaseGameLayer::canBeActivatedByPlayer(PlayerObject* p, EffectGameObject* o) {
    std::pair<int, int> key{o->m_uniqueID, p->m_uniqueID};
    auto& ids = m_gameState.m_activatedObjectIDs;
    int now = static_cast<int>(m_gameState.m_commandIndex);
    if (o->canMultiActivate(p->m_isPlatformer) && ids.count(key)) { ids[key] = now; return false; }
    ids[key] = now;
    return !o->hasBeenActivatedByPlayer(p);
}
// Touch triggers. The only ones built here are speed portals, which count from the next tick on.
inline void GJBaseGameLayer::playerTouchedTrigger(PlayerObject* p, EffectGameObject* o) {
    if (!o->m_isTouchTriggered) return;
    std::pair<int, int> key{o->m_uniqueID, p->m_uniqueID};
    auto& ids = m_gameState.m_activatedObjectIDs;
    if (o->m_isMultiTriggered) {
        if (!ids.count(key)) m_triggeredIDs.erase(key);
        ids[key] = static_cast<int>(m_gameState.m_commandIndex);
    }
    if (!m_triggeredIDs.insert(key).second) return;
    float v = 0;
    switch (o->m_objectID) { case 200: v = 0.7f; break; case 201: v = 0.9f; break; case 202: v = 1.1f; break; case 203: v = 1.3f; break; case 1334: v = 1.6f; break; default: break; }
    if (v > 0) { m_gameState.m_timeModRelated = v; m_gameState.m_timeModRelated2 = o->m_hasNoEffects; }
    else fx("trigger " + std::to_string(o->m_objectID));
    o->triggerActivated(0);
}
inline void GJBaseGameLayer::playerTouchedRing(PlayerObject* p, RingObject* o) {
    if (!o->m_isDisabled2) gameEventTriggered(GJGameEvent::OrbTouched, 0, p->m_uniqueID);
    if (!p->m_touchingRings->containsObject(o)) p->m_touchingRings->addObject(o);
    p->m_touchedRings.insert(o->m_uniqueID);
    o->powerOnObject(static_cast<int>(m_gameState.m_commandIndex));
    if (!p->flying() && !o->m_claimTouch) p->ringJump(o, false);
}
inline void GJBaseGameLayer::teleportPlayer(TeleportPortalObject* o, PlayerObject* p) {
    p->m_wasTeleported = true;
    if (o->m_orangePortal) o->m_teleportYOffset = o->m_orangePortal->getStartPos().y - o->getStartPos().y;
    GameObject* to = o->m_orangePortal;
    CCPoint from = p->getPosition();
    if (!to && o->m_targetGroupID > 0) {
        auto* g = getGroup(o->m_targetGroupID);
        if (g->count() == 1) to = static_cast<GameObject*>(g->objectAtIndex(0));
        else if (g->count() > 1) { m_dice = m_dice * 214013u + 2531011u; to = static_cast<GameObject*>(g->objectAtIndex((m_dice >> 16) % g->count())); }
    }
    if (to) {
        p->m_lastPortalPos = o->getPosition(); p->m_lastActivatedPortal = o; p->m_fallStartY = 0;
        CCPoint pos = o->m_objectID == 747 ? CCPoint(from.x, o->getRealPosition().y + o->m_teleportYOffset) : to->getRealPosition();
        if (o->m_saveOffset) pos = pos + (from - o->getRealPosition());
        if (o->m_ignoreX) pos.x = from.x;
        if (o->m_ignoreY) pos.y = from.y;
        p->setPosition(pos);
    }
    if (o->m_gravityMode == 1) p->flipGravity(false, true);
    else if (o->m_gravityMode == 2) p->flipGravity(true, true);
    else if (o->m_gravityMode == 3) p->flipGravity(!p->m_isUpsideDown, true);
    if (o->m_objectID != 3022) { o->playShineEffect(); o->activatedByPlayer(p); }
    GameObject* face = to ? to : o;
    float angle = 0;
    if (to) {
        int id = to->m_objectID;
        angle = id == 38 || id == 747 || id == 749 || id == 2064 || id == 2902 ? 180.f : 90.f;
    }
    angle += (face->isFlipX() ? 180.f : 0.f) - face->getRotation();
    if (to) {
        if (!o->m_hasNoEffects) p->spawnPortalCircle({0, 255, 255}, 50);
        p->m_lastPortalPos = to->getPosition(); p->m_lastActivatedPortal = to;
        to->playShineEffect();
        if (!o->m_hasNoEffects) { p->spawnPortalCircle({255, 200, 0}, 50); lightningFlash(from, p->getPosition(), {0, 0, 0}, 1, 1, 1, false, 1); }
        p->resetStreak();
        if (p->m_isDart) p->placeStreakPoint();
        p->m_touchingGround = false; p->m_lastGroundedPos = {0, 0};
        if (o->m_teleportEase) m_gameState.m_teleportCameraEaseTimer = 0.5f;
        fx("camera jumps");
    }
    if (o->m_redirectForceEnabled) p->redirectPlayerForce(angle, o->m_redirectForceMod, o->m_redirectForceMin, o->m_redirectForceMax);
    else if (o->m_staticForceEnabled) {
        if (o->m_staticForce == 0 && !o->m_staticForceAdditive) { p->m_isAccelerating = false; p->m_yVelocity = 0; }
        else {
            double y = std::sin(angle * 0.0174532925) * o->m_staticForce;
            p->m_isAccelerating = true;
            p->m_yVelocity = o->m_staticForceAdditive ? p->m_yVelocity + y : y;
        }
    }
    if (o->m_snapGround) p->m_lastGroundedPos = p->getPosition();
}
inline void GJBaseGameLayer::bumpPlayer(PlayerObject* p, EffectGameObject* o) {
    if (!canBeActivatedByPlayer(p, o)) return;
    p->m_lastPortalPos = o->getPosition(); p->m_lastActivatedPortal = o;
    o->activatedByPlayer(p);
    float k = 1;
    if (o->m_objectType == GameObjectType::PinkJumpPad) k = p->m_isShip ? 0.35f : p->m_isBird ? 0.4f : p->m_isBall || p->m_isSpider ? 0.7f : 0.65f;
    if (o->m_objectType == GameObjectType::RedJumpPad) k = p->m_isShip ? (p->mini() ? 0.95f : 0.63f) : p->m_isBird ? (p->mini() ? 0.98f : 0.6f) : 1.25f;
    p->bumpPlayer(k, static_cast<int>(o->m_objectType), o->m_hasNoEffects, o);
    gameEventTriggered(GJGameEvent::PadActivated, 0, p->m_uniqueID);
}

// Saws are circles (0x318cd0). Old levels only look at your middle and corners.
inline bool circleMiss(GameObject* o, PlayerObject* p) {
    float R = o->m_objectRadius;
    CCRect me = p->getObjectRect(); CCPoint c = o->m_pos;
    auto far = [&](float x, float y) { return std::hypot(x - c.x, y - c.y); };
    if (p->m_gameLayer->m_levelSettings && p->m_gameLayer->m_levelSettings->m_fixRadiusCollision) return far(p->m_pos.x, p->m_pos.y) > R + me.size.width * 0.5f;
    if (c.x >= me.getMinX() && c.x <= me.getMaxX() && c.y >= me.getMinY() && c.y <= me.getMaxY()) return false;
    for (float x : {me.getMinX(), me.getMaxX()}) for (float y : {me.getMinY(), me.getMaxY()}) if (far(x, y) < R) return false;
    return true;
}
// Turned objects are tested against your turned box (0x31bedc, 0x31bbd8).
inline bool turnedMiss(GameObject* o, PlayerObject* p) {
    if (!o->m_shouldUseOuterOb) return false;
    auto r = p->getObjectRect();
    OBB2D me(p->m_pos, r.size.width, r.size.height, -p->m_rot * 0.0174532924f), it = o->getOrientedBox();
    return !it.overlaps1Way(me) || !me.overlaps1Way(it);
}
inline void GJBaseGameLayer::collisionCheckObjects(PlayerObject* p, std::vector<GameObject*>* objs, int n, float) {
    // GD reads your box once. Only slopes, teleport portals and teleport orbs make it read it
    // again (0x31d282): after a mode, size or spider jump the old box counts until next tick.
    CCRect me = p->getObjectRect();
    bool again = false;
    for (int i = 0; i < n; ++i) {
        if (again) { me = p->getObjectRect(); again = false; }
        auto* o = (*objs)[i];
        if (o->m_isDisabled || o->m_objectType == GameObjectType::Decoration) continue;
        // Solids and hazards aren't tested here but afterwards, with the box you have by then.
        if (o->m_objectType == GameObjectType::Solid || o->m_objectType == GameObjectType::Breakable) { m_solidCollisionObjects.push_back(o); continue; }
        if (o->m_objectType == GameObjectType::Hazard || o->m_objectType == GameObjectType::AnimatedHazard) { m_hazardCollisionObjects.push_back(o); continue; }
        auto box = o->getObjectRect();
        if (o->m_objectType == GameObjectType::Slope) box = {box.getMinX(), box.getMinY() - 4, box.size.width, box.size.height + 8};
        // A saw's circle takes the place of the boxes.
        if (o->m_objectRadius > 0 ? circleMiss(o, p) : !me.intersectsRect(box)) continue;
        if (turnedMiss(o, p)) continue;
        again = o->m_objectType == GameObjectType::Slope || o->m_objectType == GameObjectType::TeleportPortal || o->m_objectType == GameObjectType::TeleportOrb;
        auto* e = dynamic_cast<EffectGameObject*>(o);
        auto portal = [&] { p->m_lastPortalPos = o->getPosition(); p->m_lastActivatedPortal = o; };
        auto done = [&] { o->playShineEffect(); e->activatedByPlayer(p); gameEventTriggered(GJGameEvent::PortalActivated, 0, p->m_uniqueID); };
        auto mode = [&](auto toggle, bool glitter) {
            if (!canBeActivatedByPlayer(p, e)) return;
            playerWillSwitchMode(p, o);
            if (toggle) { p->switchedToMode(o->m_objectType); (p->*toggle)(true, o->m_hasNoEffects); }
            else p->switchedToMode(GameObjectType::CubePortal);
            portal();
            if (glitter) toggleGlitter(true);
            o->playShineEffect(); e->activatedByPlayer(p);
        };
        using Toggle = void (PlayerObject::*)(bool, bool);
        switch (o->m_objectType) {
            case GameObjectType::Slope: p->collidedWithSlope(o); if (p->m_isDead) return; break;
            case GameObjectType::ShipPortal: mode(&PlayerObject::toggleFlyMode, true); break;
            case GameObjectType::UfoPortal: mode(&PlayerObject::toggleBirdMode, true); break;
            case GameObjectType::WavePortal: mode(&PlayerObject::toggleDartMode, true); break;
            case GameObjectType::SwingPortal: mode(&PlayerObject::toggleSwingMode, true); break;
            case GameObjectType::BallPortal: mode(&PlayerObject::toggleRollMode, false); break;
            case GameObjectType::RobotPortal: mode(&PlayerObject::toggleRobotMode, false); break;
            case GameObjectType::SpiderPortal: mode(&PlayerObject::toggleSpiderMode, false); break;
            case GameObjectType::CubePortal: mode(Toggle(nullptr), false); break;
            case GameObjectType::InverseGravityPortal: case GameObjectType::NormalGravityPortal: case GameObjectType::GravityTogglePortal: {
                if (!canBeActivatedByPlayer(p, e)) break;
                bool to = o->m_objectType == GameObjectType::InverseGravityPortal || (o->m_objectType == GameObjectType::GravityTogglePortal && !p->m_isUpsideDown);
                if (p->m_isUpsideDown != to && !o->m_hasNoEffects) playGravityEffect(to);
                portal(); flipGravity(p, to, false); done(); break;
            }
            case GameObjectType::RegularSizePortal: case GameObjectType::MiniSizePortal:
                if (!canBeActivatedByPlayer(p, e)) break;
                portal(); p->togglePlayerScale(o->m_objectType == GameObjectType::MiniSizePortal, o->m_hasNoEffects); done(); break;
            case GameObjectType::InverseMirrorPortal: case GameObjectType::NormalMirrorPortal:
                if (!canBeActivatedByPlayer(p, e)) break;
                portal(); toggleFlipped(o->m_objectType == GameObjectType::InverseMirrorPortal, o->m_hasNoEffects); done(); break;
            case GameObjectType::DualPortal: case GameObjectType::SoloPortal:
                if (!canBeActivatedByPlayer(p, e)) break;
                portal(); toggleDualMode(o, o->m_objectType == GameObjectType::DualPortal, p, o->m_hasNoEffects); done(); break;
            case GameObjectType::TeleportPortal:
                if (!canBeActivatedByPlayer(p, e)) break;
                gameEventTriggered(GJGameEvent::TeleportPortal, 0, p->m_uniqueID);
                teleportPlayer(static_cast<TeleportPortalObject*>(o), p); break; // the rest is checked at the new spot
            case GameObjectType::YellowJumpPad: case GameObjectType::PinkJumpPad: case GameObjectType::RedJumpPad: bumpPlayer(p, e); break;
            case GameObjectType::GravityPad: {
                bool to = !o->isFacingDown(); // a pad on the floor sends you to the ceiling
                if (p->m_isUpsideDown == to || !canBeActivatedByPlayer(p, e)) break;
                playGravityEffect(to); portal(); e->activatedByPlayer(p);
                p->propellPlayer(0.8f, o->m_hasNoEffects, 10); flipGravity(p, to, true); p->m_ringJumpedSincePress = true;
                p->playBumpEffect(10, o);
                gameEventTriggered(GJGameEvent::PadActivated, 0, p->m_uniqueID); break;
            }
            case GameObjectType::SpiderPad:
                if (!canBeActivatedByPlayer(p, e)) break;
                portal(); e->activatedByPlayer(p);
                if (o->isFacingDown() != p->m_isUpsideDown) p->flipGravity(!p->m_isUpsideDown, true);
                p->spiderTestJump(true);
                if (p->cube() || p->m_isRobot) p->setRotation(p->m_isUpsideDown ? 180 : 0);
                p->playBumpEffect(44, o);
                if (p->m_isDead) return;
                break;
            case GameObjectType::Modifier: playerTouchedTrigger(p, e); break;
            case GameObjectType::SecretCoin: case GameObjectType::UserCoin: case GameObjectType::Collectible: m_coins.insert(o); collectedObject(e); break;
            case GameObjectType::YellowJumpRing: case GameObjectType::PinkJumpRing: case GameObjectType::GravityRing: case GameObjectType::GreenRing:
            case GameObjectType::DropRing: case GameObjectType::RedJumpRing: case GameObjectType::CustomRing: case GameObjectType::DashRing:
            case GameObjectType::GravityDashRing: case GameObjectType::SpiderOrb: case GameObjectType::TeleportOrb: {
                auto* r = static_cast<RingObject*>(o);
                if (r->hasBeenActivatedByPlayer(p) || r->m_isSpawnOnly) break;
                playerTouchedRing(p, r); break;
            }
            case GameObjectType::Special: // 0x31cdf6: the letter blocks
                switch (o->m_objectID) {
                    case 1755: p->m_stateDartSlide = 2; break;  // D: the wave slides along blocks
                    case 1813: p->m_stateNoAutoJump = 2; break; // J: holding doesn't jump
                    case 1859: p->m_stateHitHead = 2; break;    // H: a head hit stops you instead of killing you
                    case 1829: if (p->m_isDashing) { p->stopDashing(); p->m_jumpBuffered = false; } break; // S: ends a dash
                    default: break;
                }
                break;
            default: break;
        }
    }
}

inline int GJBaseGameLayer::checkCollisions(PlayerObject* p, float dt, bool ignoreDamage) {
    if (p->m_isDead) return 0;
    bool teleported = p->m_wasTeleported;
    p->m_wasTeleported = false;
    p->m_usedRingThisStep = false;
    p->m_collidedTopMinY = p->m_collidedBottomMaxY = 0;
    p->m_wasOnSlope = p->m_isOnSlope; p->m_isOnSlope = false;
    p->m_wasTouchingGround = p->m_touchingGround;
    double f = p->flip(), now = p->m_totalTime;
    float half = p->halfHeight();
    auto since = [&](double t) { return t > 0 ? now - t : 1e9; };
    bool out = false;
    bool box = bounded(p) && !teleported;
    float low = box ? getMinPortalY() : m_floor, high = box ? getMaxPortalY() : m_ceil;
    if (p->m_pos.y - half <= low) {
        if (!p->m_isUpsideDown || p->flying() || p->m_isBall || p->m_isSpider) {
            if (p->m_isUpsideDown || !p->m_isRising || p->flying()) {
                p->setPosition({p->m_pos.x, low + half});
                if (!p->m_isUpsideDown) { if (p->m_yVelocity <= 0) { p->hitGround(nullptr, true); p->updateCollide(false, low, nullptr); } }
                else { if (p->m_yVelocity < 0) p->m_yVelocity = 0; p->m_isRising = false; p->updateCollide(true, low, nullptr); }
            }
        } else if (since(p->m_lastFlipTime) < 0.1) { p->setPosition({p->m_pos.x, low + half}); p->m_touchingGround = false; }
        else out = true;
    }
    if (p->m_pos.y + half >= high) {
        if (p->m_isUpsideDown || p->flying() || p->m_isBall || p->m_isSpider || high == m_ceil) {
            p->setPosition({p->m_pos.x, high - half});
            if (p->m_isUpsideDown) { if (p->m_yVelocity >= 0) { p->hitGround(nullptr, true); p->updateCollide(false, high, nullptr); } }
            else { if (p->m_yVelocity > 0) p->m_yVelocity = 0; p->m_isRising = false; p->updateCollide(true, high, nullptr); }
        } else if (std::min(since(p->m_lastFlipTime), since(p->m_gameModeChangedTime)) < 0.2) { p->setPosition({p->m_pos.x, high - half}); p->m_yVelocity = 0; }
        else out = true;
    }
    if (out && p->m_isOutOfBounds) { destroyPlayer(p, nullptr); return 1; } // the second tick in a row
    p->m_isOutOfBounds = out;
    if (m_tunnel) {
        float lo = -1e9f, hi = 1e9f;
        m_tunnel(p->m_pos.x, lo, hi);
        if (p->m_pos.y < lo || p->m_pos.y > hi) destroyPlayer(p, nullptr);
    }
    (void)f;
    m_solidCollisionObjects.clear(); m_hazardCollisionObjects.clear();
    std::vector<GameObject*> near;
    float reach = 40 + m_widest / 2;
    auto it = std::lower_bound(m_boxes.begin(), m_boxes.end(), p->m_pos.x - reach, [](GameObject* o, float x) { return o->m_pos.x < x; });
    for (; it != m_boxes.end() && (*it)->m_pos.x < p->m_pos.x + reach; ++it)
        if (std::abs((*it)->m_pos.x - p->m_pos.x) <= (*it)->getObjectRect().size.width / 2 + 40) near.push_back(*it);
    if (!near.empty()) collisionCheckObjects(p, &near, static_cast<int>(near.size()), dt);
    if (p->m_isDead) return 1;
    for (size_t i = m_solidCollisionObjects.size(); i-- > 0;) {
        auto* o = m_solidCollisionObjects[i];
        p->collidedWithObject(o, o->getObjectRect());
        if (p->m_isDead) return 1;
    }
    if (!ignoreDamage)
        for (auto* o : m_hazardCollisionObjects)
            if ((o->m_objectRadius > 0 ? !circleMiss(o, p) : p->getObjectRect().intersectsRect(o->getObjectRect())) && !turnedMiss(o, p)) { destroyPlayer(p, o); return 1; }
    p->postCollision();
    return 0;
}

// ---- layer: input and ticks -----------------------------------------------------------------
inline void GJBaseGameLayer::handleButton(bool down, int button, bool isPlayer1) {
    if (button != 1) return;
    bool dual = m_gameState.m_isDualMode, two = m_levelSettings && m_levelSettings->m_twoPlayerMode;
    auto press = [&](PlayerObject* p, int i) {
        m_delivered.push_back({m_tick, down, i});
        if (down) p->pushButton(PlayerButton::Jump); else p->releaseButton(PlayerButton::Jump);
    };
    if (dual && two) press(isPlayer1 ? m_player1 : m_player2, isPlayer1 ? 0 : 1);
    else { press(m_player1, 0); if (dual) press(m_player2, 1); }
}
inline void GJBaseGameLayer::processCommands(float, bool, bool) {
    ++m_currentStep; ++m_gameState.m_commandIndex;
    std::erase_if(m_gameState.m_activatedObjectIDs, [&](auto const& e) { return e.second + 2 < static_cast<int>(m_gameState.m_commandIndex); });
    // Your clicks: here, once per tick, through handleButton (where the mod waits for them).
    auto q = std::move(m_queuedButtons); m_queuedButtons.clear();
    for (auto const& c : q) handleButton(c.m_isPush, c.m_button, !c.m_isPlayer2);
}
inline void GJBaseGameLayer::gameTick(float dt, bool lastTick) {
    auto& g = m_gameState;
    std::vector<PlayerObject*> ps{m_player1};
    if (g.m_isDualMode) ps.push_back(m_player2);
    if (g.m_timeModRelated != 0) {
        float v = g.m_timeModRelated; g.m_timeModRelated = 0;
        for (auto* p : ps) p->updateTimeMod(v, g.m_timeModRelated2);
    }
    processCommands(dt, false, lastTick);
    ps.assign(1, m_player1);
    if (g.m_isDualMode) ps.push_back(m_player2);
    for (auto* p : ps) {
        p->m_totalTime += dt / 60.0;
        p->resetTouchedRings(false);
        p->clearLogs();
        p->m_prevCollisionBottom = p->m_lastCollisionBottom; p->m_prevCollisionTop = p->m_lastCollisionTop;
        p->m_lastCollisionBottom = p->m_lastCollisionTop = p->m_lastCollisionLeft = p->m_lastCollisionRight = -1;
    }
    bool dualBefore = g.m_isDualMode;
    m_player1->update(dt);
    checkCollisions(m_player1, dt, false);
    if (dualBefore && g.m_isDualMode) { m_player2->update(dt); checkCollisions(m_player2, dt, false); }
    for (auto* p : ps) { p->m_lastRotation = p->m_rot; p->updateRotation(dt); p->m_lastPlayerPos = p->m_pos; } // 0x341382
    ++m_tick;
}
