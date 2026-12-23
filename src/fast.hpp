#pragma once
// The fast path of the look-ahead (v2.4.0).
//
// Most ticks the hidden player spends flying through empty air or running
// along flat ground. The game's own code takes about a microsecond for such a
// tick, nearly all of it spent finding out that nothing is there. Here the
// few numbers that change in it are kept in a small struct and moved forward
// with the same arithmetic the game uses (PlayerObject::updateJump and update
// in GeometryDash.exe 2.2091, down to where it rounds to float). The moment
// anything is near enough to matter, the game's own code runs that tick.
//
// Nothing here is trusted blindly: fast::verify (used by look::step) runs the
// game's code next to it on the first ticks of every mode and on samples
// after that, and a mode whose results differ goes back to the game's code.

// Included by sim.hpp, after namespace sim.

namespace fast {
    enum Mode : uint8_t { Cube, Ship, Bird, Ball, Dart, Robot, Spider, Swing, kModes };
    inline char const* const modeNames[kModes] = {"cube", "ship", "ufo", "ball", "wave", "robot", "spider", "swing"};

    inline GameObjectType typeOf(uint8_t m) {
        switch (m) {
            case Ship: return GameObjectType::ShipPortal;
            case Bird: return GameObjectType::UfoPortal;
            case Ball: return GameObjectType::BallPortal;
            case Dart: return GameObjectType::WavePortal;
            case Robot: return GameObjectType::RobotPortal;
            case Spider: return GameObjectType::SpiderPortal;
            case Swing: return GameObjectType::SwingPortal;
            default: return GameObjectType::CubePortal;
        }
    }

    // Everything about the hidden player that a fast tick reads or changes.
    // The rest ("heavy" state) stays as the last full tick left it.
    struct Lite {
        double yv = 0, time = 0, boost = 0;    // m_yVelocity, m_totalTime, m_accelerationOrSpeed
        double dx = 0;                         // sideways per 1/60 s: speed * multiplier
        double grav = 0;                       // m_gravity
        double start = 0;                      // m_yStart: how hard a jump is
        double flipT = 0, modeT = 0, spidT = 0;
        uint64_t hk = 0;                       // key of the heavy state that decides the future
        float x = 0, y = 0, lastX = 0, lastY = 0;
        float size = 1, speed = 0, gravMod = 1, fallY = 0;
        float bx = 0, by = 0, bw = 0, bh = 0;  // your box, relative to your position
        float low = 0, high = 0;               // floor and ceiling
        float half = 0;                        // how far from them you stop
        float line = 0;                        // rolling: the y of the surface you're on
        float turn = 0;                        // the icon's angle (only kept up to date if `turns`)
        int landed = 0;                        // m_stateOnGround
        int rings = 0;                         // orbs being touched
        int fired = 0;                         // orbs this press already used
        uint8_t mode = Cube;
        int8_t side = 0;                       // rolling on what's below (-1) or above (1)
        bool held = false, up = false, jump = false, ring = false, rising = false, ground = false;
        bool touching = false, accel = false, pad = false, wasJump = false, wasPad = false;
        bool fallen = false, flipLanded = false, pressRing = false, stJump = false, stRing = false;
        bool onSlope = false, dashing = false, wasTouching = false;
        bool oddFall = false;                  // the game's upside-down "falling" test without its bug fix
        bool calm = false;                     // no dash, slope, force, orb or portal is at work
        bool clear = false;                    // the last tick touched nothing
        bool edge = false;                     // rolling on the floor or ceiling itself
        bool roll = false;                     // the last tick ended just like the one before
        bool quick = false;                    // the last tick was a fast one
    };

    inline Lite cur;

    // ---- what's around --------------------------------------------------------
    // The level's objects as plain boxes in columns, filled in as the look-ahead
    // gets there. One Engine's worth: nothing in the level moves meanwhile.
    enum Kind : uint8_t {
        Block,
        Spike,  // kills when the boxes touch
        Saw,    // kills in a circle
        Other,
        Far,    // can move you a long way, or bends the ground
    };
    struct Box {
        float x0, x1, y0, y1;
        uint8_t kind;
        float cx = 0, cy = 0, rad = 0; // a saw's circle
        GameObject* object = nullptr;
    };
    // What the hidden player used up by the tick `cur` builds on.
    inline std::vector<GameObject*> const* spent = &sim::used;
    inline constexpr float kCell = 64.f;
    inline std::vector<std::vector<Box>> cells;
    inline int cell0 = 0;              // first cell's number
    inline std::vector<char> sections; // which level sections are in
    inline int section0 = 0;
    inline constexpr float kNear = 0.5f;   // closer than this counts as touching
    inline constexpr float kNearSlope = 12.f;
    inline constexpr float kSure = 0.02f;  // hazards: closer than this to touching or not, the game decides
    inline bool roundSaws = false;         // the level's "fix radius collision" option
    // Objects at an angle are tested against your own turned box, so the
    // icon's angle matters (sim::endTick). Following it costs more than the
    // rest of a fast tick: only done if the look-ahead can reach such an object.
    inline bool turns = false;
    inline constexpr float kReach = 480.f; // further than any look-ahead gets

    // Used up before the look-ahead began: it does nothing for the hidden player.
    inline bool goneAlready(GameObject* o) {
        switch (o->m_objectType) {
            case GameObjectType::Solid: case GameObjectType::Breakable: case GameObjectType::Slope: case GameObjectType::Modifier:
            case GameObjectType::Special:
            case GameObjectType::Hazard: case GameObjectType::AnimatedHazard: return false;
            default: break;
        }
        auto* e = typeinfo_cast<EnhancedGameObject*>(o);
        return e && sim::source && !e->canMultiActivate(sim::source->m_isPlatformer) && e->hasBeenActivatedByPlayer(sim::source);
    }

    inline bool boxOf(GameObject* o, Box& b) {
        if (!o || o->m_isDisabled || sim::classify(o) != sim::Kind::Keep) return false;
        auto r = o->getObjectRect();
        b = {r.getMinX(), r.getMaxX(), r.getMinY(), r.getMaxY(), Other};
        switch (o->m_objectType) {
            case GameObjectType::Solid: b.kind = Block; break;
            case GameObjectType::Slope:
            case GameObjectType::TeleportPortal:
            case GameObjectType::TeleportOrb:
            case GameObjectType::SpiderPad:
            case GameObjectType::SpiderOrb: b.kind = Far; break;
            default: break;
        }
        bool hazard = o->m_objectType == GameObjectType::Hazard || o->m_objectType == GameObjectType::AnimatedHazard;
        bool turned = false;
        float rad = o->m_objectRadius;
#ifndef PIB_OFFLINE
        rad *= std::max(o->m_scaleX, o->m_scaleY);
#endif
#ifdef PIB_HAS_ROTATION
        turned = o->m_shouldUseOuterOb && !(roundSaws && rad > 0.f); // tested with a turned box
#endif
        if (turned && b.kind == Block) b.kind = Other;
        if (hazard && !turned) b.kind = rad > 0.f ? Saw : Spike;
        if (rad > 0.f) { // circles
            auto c = o->getPosition();
            b.cx = c.x; b.cy = c.y; b.rad = rad;
            b.x0 = std::min(b.x0, c.x - rad); b.x1 = std::max(b.x1, c.x + rad);
            b.y0 = std::min(b.y0, c.y - rad); b.y1 = std::max(b.y1, c.y + rad);
        }
        b.object = o;
        if (goneAlready(o)) return false;
        if (turned) turns = true;
        float m = o->m_objectType == GameObjectType::Slope ? kNearSlope : b.kind == Block || b.kind == Spike || b.kind == Saw ? 0.f : kNear;
        b.x0 -= m; b.x1 += m; b.y0 -= m; b.y1 += m;
        return true;
    }

    inline void addBox(Box const& b) {
        int a = std::max(0, static_cast<int>(std::floor(b.x0 / kCell)) - cell0);
        int z = std::min(static_cast<int>(std::floor(b.x1 / kCell)) - cell0, 4096);
        if (z < a) return;
        if (static_cast<int>(cells.size()) <= z) cells.resize(z + 1);
        for (int c = a; c <= z; ++c) cells[c].push_back(b);
    }

    inline void startIndex(float x) {
        for (auto& c : cells) c.clear();
        turns = false;
        cell0 = static_cast<int>(std::floor(x / kCell)) - 4;
        Box b;
        roundSaws = sim::owner->m_levelSettings && sim::owner->m_levelSettings->m_fixRadiusCollision;
#ifdef PIB_OFFLINE
        for (auto* o : sim::owner->m_boxes) if (o->m_pos.x > x - 400.f && o->m_pos.x < x + 4000.f && boxOf(o, b)) addBox(b);
#else
        std::fill(sections.begin(), sections.end(), 0);
        section0 = std::max(0, static_cast<int>(x * sim::owner->m_sectionXFactor) - 4);
        auto& always = sim::owner->m_calcNonEffectObjects;
        int n = std::min<int>(sim::owner->m_calcNonEffectObjectsSize, static_cast<int>(always.size()));
        for (int i = 0; i < n; ++i) if (boxOf(always[i], b)) addBox(b);
#endif
    }

    // Is there a turned object in reach? Has to be known before the first tick.
    inline bool indexed(float x);
    inline void lookForTurned(float x) {
#if !defined(PIB_OFFLINE)
        float step = 1.f / std::max(sim::owner->m_sectionXFactor, 0.0001f);
        for (float at = x; at < x + kReach + step && !turns; at += step) if (!indexed(at)) { turns = true; return; }
#else
        (void)x;
#endif
    }

    // Is everything the game would check around x in the index? (It looks at
    // your section of the level and the ones next to it.)
    inline bool indexed(float x) {
#ifdef PIB_OFFLINE
        return x < cell0 * kCell + 3500.f;
#else
        auto* gl = sim::owner;
        int s = static_cast<int>(x * gl->m_sectionXFactor);
        if (s - 1 < section0 && section0 > 0) return false;
        for (int c = std::max(0, s - 1); c <= s + 1; ++c) {
            int i = c - section0;
            if (i < static_cast<int>(sections.size()) && sections[i]) continue;
            if (i > 2000) return false;
            if (static_cast<int>(sections.size()) <= i) sections.resize(i + 1, 0);
            sections[i] = 1;
            if (c >= static_cast<int>(gl->m_nonEffectObjects.size()) || c >= static_cast<int>(gl->m_nonEffectObjectsSizes.size())) continue;
            auto* rows = gl->m_nonEffectObjects[c];
            auto* sizes = gl->m_nonEffectObjectsSizes[c];
            if (!rows || !sizes) continue;
            Box b;
            for (size_t r = 0; r < rows->size() && r < sizes->size(); ++r) {
                auto* list = (*rows)[r];
                if (!list) continue;
                int n = std::min<int>((*sizes)[r], static_cast<int>(list->size()));
                for (int k = 0; k < n; ++k) if (boxOf((*list)[k], b)) addBox(b);
            }
        }
        return true;
#endif
    }

    // Does this saw or spike kill you in the box x0..x1, y0..y1? 1 yes, 0 no,
    // -1 too close to say.
    inline int kills(Box const& b, float x0, float x1, float y0, float y1) {
        if (b.kind == Spike) {
            auto touch = [&](float m) { return b.x0 - m <= x1 && b.x1 + m >= x0 && b.y0 - m <= y1 && b.y1 + m >= y0; };
            return touch(-kSure) ? 1 : touch(kSure) ? -1 : 0;
        }
        // GJBaseGameLayer::playerCircleCollision
        float d;
        if (roundSaws) d = std::hypot((x0 + x1) * 0.5f - b.cx, (y0 + y1) * 0.5f - b.cy) - b.rad - (x1 - x0) * 0.5f;
        else {
            // It asks for the saw's middle in your box, or a corner of yours in the saw.
            float in = std::max({x0 - b.cx, b.cx - x1, y0 - b.cy, b.cy - y1});
            float cx = std::min(std::abs(x0 - b.cx), std::abs(x1 - b.cx)), cy = std::min(std::abs(y0 - b.cy), std::abs(y1 - b.cy));
            d = std::min(in, std::hypot(cx, cy) - b.rad);
        }
        return d < -kSure ? 1 : d < kSure ? -1 : 0;
    }

    enum class Around { Nothing, Death, Something };
    inline GameObject* killer = nullptr;

    // What touches the box around (x, y)? While rolling, flat blocks whose
    // surface is the one you're on are fine; `support` tells if there is one.
    inline Around around(Lite const& l, float x, float y, bool rolling, bool* support = nullptr) {
        float x0 = x + l.bx - kNear, x1 = x0 + l.bw + 2 * kNear, y0 = y + l.by - kNear, y1 = y0 + l.bh + 2 * kNear;
        int a = static_cast<int>(std::floor(x0 / kCell)) - cell0, z = static_cast<int>(std::floor(x1 / kCell)) - cell0;
        if (a < 0) return Around::Something;
        z = std::min(z, static_cast<int>(cells.size()) - 1);
        bool dead = false;
        for (int c = a; c <= z; ++c) {
            for (auto const& b : cells[c]) {
                if (b.x0 > x1 || b.x1 < x0 || b.y0 > y1 || b.y1 < y0) continue;
                if (b.kind == Spike || b.kind == Saw) {
                    int k = kills(b, x0 + kNear, x1 - kNear, y0 + kNear, y1 - kNear);
                    if (k < 0) return Around::Something;
                    if (k > 0 && !dead) { dead = true; killer = b.object; }
                    continue;
                }
                // Portals, pads and orbs that are used up do nothing.
                if (b.kind != Block && std::find(spent->begin(), spent->end(), b.object) != spent->end()) continue;
                if (!rolling || b.kind != Block) return Around::Something;
                if (std::abs((l.side < 0 ? b.y1 : b.y0) - l.line) > 0.01f) return Around::Something;
                if (b.x0 < x1 - 2 * kNear && b.x1 > x0 + 2 * kNear) *support = true;
            }
        }
        return dead ? Around::Death : Around::Nothing;
    }

    // ---- the game's arithmetic ------------------------------------------------
    // PlayerObject::setYVelocity: the part after the point is rounded to 3 digits.
    inline double rounded(double v) {
        double whole = static_cast<double>(static_cast<int>(v));
        if (v == whole) return v;
        double t = (v - whole) * 1000.0;
        return static_cast<double>(static_cast<int>(t + (t < 0.0 ? -0.5 : 0.5))) / 1000.0 + whole; // std::round, without the call
    }
    inline bool falling(Lite const& l, double yv) {
        double g2 = static_cast<double>(static_cast<float>(l.grav + l.grav));
        if (!l.up) return g2 > yv;
        return l.oddFall ? yv > l.grav + l.grav : yv > -g2;
    }
    inline bool flying(uint8_t m) { return m == Ship || m == Bird || m == Dart || m == Swing; }

    // PlayerObject::flipGravity: which way you fall, half the speed.
    inline void flip(Lite& l) {
        l.up = !l.up;
        l.flipT = l.time;
        l.yv *= 0.5;
        l.ground = false;
    }

    // A jump off the ground (updateJump). Not the spider's: that one looks for
    // a surface to land on.
    inline void jumpOff(Lite& l) {
        l.rising = true;
        l.touching = l.ground = l.ring = l.pad = false;
        l.boost = 0;
#ifdef PIB_OFFLINE
        l.yv = rounded(l.start * (l.mode == Robot ? 0.5 : 1.0) * (l.size != 1.f ? 0.8 : 1.0) * (l.up ? -1.0 : 1.0));
#else
        float v = static_cast<float>(l.start);
        if (l.mode == Robot) v *= 0.5f;
        l.yv = rounded(static_cast<double>((l.up ? -1.f : 1.f) * v * (l.size != 1.f ? 0.8f : 1.f)));
#endif
        if (l.mode == Ball) {
            flip(l);
            l.yv *= 0.6;
#ifdef PIB_OFFLINE
            l.yv = rounded(l.yv);
#endif
            l.flipLanded = l.jump = false;
        }
        l.clear = true; // off the surface: nothing is touched unless the next tick finds something
        l.roll = false;
    }
    inline bool jumpsNow(Lite const& l) {
        return l.jump && l.ground && l.mode != Spider && !flying(l.mode) && (l.mode != Robot || l.ring);
    }

    // PlayerObject::updateJump. False: something in it needs the game.
    inline bool moveY(Lite& l, float dt) {
        float f = l.up ? -1.f : 1.f;
        float g = l.mode == Cube || l.mode == Robot ? static_cast<float>(l.grav) : 0.958199024f;
        float plain = g;
        if (l.gravMod != 1.f) g *= l.gravMod;
        if (flying(l.mode)) {
            float s = l.size != 1.f ? 0.85f : 1.f;
            double yv = l.yv, hi = 8.f / s, lo = -6.4f / s;
            if (l.up ? (yv <= 0 && yv > -hi) || (yv >= 0 && -lo > yv) : (yv >= 0 && hi > yv) || (yv <= 0 && yv > lo)) l.accel = false;
            if (l.accel && l.mode != Dart) return false;
            float mini = 0.8f, big = s;
            if (l.mode == Ship) {
                bool fall = falling(l, yv);
                float k = l.jump ? -1.f : fall ? 0.8f : 1.2f;
                float m = l.jump && fall ? 0.5f : 0.4f;
                yv = rounded(yv + static_cast<double>(-(f * (dt * (k < 0.f ? plain : g)) * k * m / s)));
            } else if (l.mode == Bird) {
                if (l.ring && l.jump) { // flaps
                    l.ring = false;
                    double top = (l.size != 1.f ? 8.f : 7.f) * s;
                    if (l.up ? yv > -top : top > yv) yv = rounded(l.up ? -top : top);
#ifdef PIB_OFFLINE
                    l.ground = false;
#endif
                }
                float k = falling(l, yv) ? 0.8f : 1.2f;
                yv = rounded(yv + static_cast<double>(-(f * (dt * g) * k * 0.5f / s)));
            } else if (l.mode == Swing) {
                if (l.ring && l.jump) { // turns gravity
                    l.ring = false;
                    double old = yv;
                    flip(l);
                    f = -f;
#ifdef PIB_OFFLINE
                    yv = old * 0.8;
#else
                    yv = rounded(static_cast<double>(static_cast<float>(old) * 0.8f));
#endif
                }
                yv = rounded(yv + static_cast<double>(-(f * (dt * g) * (l.size != 1.f ? 0.6f : 0.4f))));
                mini = big = 1.f;
            } else {
                yv = rounded(l.dx * f * (l.jump ? 1.0 : -1.0));
            }
            if (l.jump && l.mode != Dart) l.touching = false; // the game leaves it be in wave (0x4eac84)
            if (l.mode != Dart) {
                double a = l.up ? -8.f / big : mini * -8.f / big, b = l.up ? mini * 8.f / big : 8.f / big;
                if (yv < a) yv = rounded(a);
                if (yv > b) yv = rounded(b);
            }
            l.yv = yv;
            if (falling(l, yv)) l.rising = false;
        } else {
            float k = l.mode == Ball || l.mode == Spider ? 0.6f : l.mode == Robot ? 0.9f : 1.f;
            if (l.jump && l.ground && l.mode == Spider) return false;
            if (jumpsNow(l)) jumpOff(l);
            else if (l.rising) {
                if (l.mode == Robot && l.jump && !l.pad && l.boost < 1.5) {
                    l.boost += static_cast<double>(dt * 0.1f);
                    l.yv = rounded(static_cast<double>(f * (dt * g) * k) + l.yv);
                }
                l.yv = rounded(l.yv - static_cast<double>(f * (dt * g) * k));
                if (falling(l, l.yv)) { l.rising = l.touching = false; l.fallen = true; l.fallY = l.y; }
            } else {
                if (l.ground) l.fallY = l.y;
                if (falling(l, l.yv)) l.ground = false;
                l.yv = rounded(l.yv - static_cast<double>(f * (dt * g) * k));
                l.yv = rounded(l.up ? std::min(l.yv, 15.0) : std::max(l.yv, -15.0));
                if (falling(l, l.yv) && (l.up ? l.yv > 4.0 : l.yv < -4.0)) l.touching = false;
            }
        }
        l.wasJump = l.jump;
        l.wasPad = l.pad;
        return true;
    }

#ifdef PIB_OFFLINE
    // Some tests draw a tunnel as two lines you die on.
    inline bool inTunnel(float x, float y) {
        if (!sim::owner->m_tunnel) return true;
        float lo = -1e9f, hi = 1e9f;
        sim::owner->m_tunnel(x, lo, hi);
        return y > lo && y < hi;
    }
#endif

    // PlayerObject::updateRotation for the flying modes (updateShipRotation):
    // the icon swings towards the way it moves.
    inline float swing(float a, float b, float t) {
        float s1 = std::sin(a * 0.5f), c1 = std::cos(a * 0.5f), s2 = std::sin(b * 0.5f), c2 = std::cos(b * 0.5f);
        float d = c1 * c2 + s1 * s2;
        if (d < 0.f) { d = -d; s2 = -s2; c2 = -c2; }
        float k1 = 1.f - t, k2 = t;
        if (1.f - d > 0.0001f) {
            float w = std::acos(d), sn = std::sin(w);
            k1 = std::sin(w * k1) / sn;
            k2 = std::sin(w * t) / sn;
        }
        double half = std::atan2(static_cast<double>(s1 * k1 + s2 * k2), static_cast<double>(c1 * k1 + c2 * k2));
        return static_cast<float>(half + half);
    }
    inline void turnIcon(Lite& n, float dt) {
        float dx = n.x - n.lastX, dy = -(n.y - n.lastY);
        if (dy * dy + dx * dx < dt * 1.2f) return;
        float to = std::atan2(dy, dx), k = 0.15f;
        if (n.mode == Bird) {
            to *= -0.4f;
            to = n.up ? std::min(0.1f, to) : std::max(-0.1f, to);
            k = 0.07f;
        } else if (n.mode == Dart) {
            k = n.size != 1.f ? 0.4f : 0.25f;
        }
        n.turn = swing(n.turn * 0.0174532925f, to, std::min(dt, k * dt)) * 57.2957802f;
    }

    enum class Did { Not, Moved, Died };

    // Could the next tick go without the game?
    // (On the ground modes' way of turning isn't copied: near turned objects they go by the game.)
    inline bool ready(Lite const& l) { return l.calm && (!turns || flying(l.mode)) && (l.clear || l.roll || jumpsNow(l)); }

    // One whole tick without the game. Not: leaves l as it is.
    inline Did tick(Lite& l, float dt, double secs) {
        if (!ready(l)) return Did::Not;
        double wide = static_cast<double>(dt);
        double dx = l.dx * wide;
        Lite n = l;
        n.x = l.x + static_cast<float>(dx);
        n.lastX = l.x;
        n.lastY = l.y;
        n.time = l.time + secs;
        n.quick = true;
        if (!indexed(n.x)) return Did::Not;
        if (l.roll && !jumpsNow(l)) {
            // Same surface, same tick again.
            bool support = l.edge;
            auto what = around(l, n.x, l.y, true, &support);
            if (what == Around::Something || !support) return Did::Not;
#ifdef PIB_OFFLINE
            if (!inTunnel(n.x, l.y)) return Did::Not;
#endif
            if (turns) turnIcon(n, dt);
            l = n;
            return what == Around::Death ? Did::Died : Did::Moved;
        }
        float down = dt * 0.9f;
        if (!moveY(n, down)) return Did::Not;
        double dy = l.mode == Dart ? std::abs(dx) * (l.up ? -1.0 : 1.0) * (l.jump ? 1.0 : -1.0) * (l.size != 1.f ? 2.0 : 1.0)
                                   : static_cast<double>(down) * n.yv;
        n.y = l.y + static_cast<float>(dy);
        if (!(n.y - n.half - kSure > n.low && n.y + n.half + kSure < n.high)) return Did::Not;
        auto what = around(l, n.x, n.y, false);
        if (what == Around::Something) return Did::Not;
#ifdef PIB_OFFLINE
        if (!inTunnel(n.x, n.y)) return Did::Not;
#else
        if (n.landed > 0) --n.landed;
#endif
        n.wasTouching = n.touching;
        n.stJump = n.jump;
        n.stRing = n.ring;
        if (turns) turnIcon(n, dt);
        l = n;
        return what == Around::Death ? Did::Died : Did::Moved;
    }

    // Pressing or letting go with no orb around only sets flags, or jumps.
    inline bool button(Lite& l, bool want) {
        if (!l.calm || (turns && !flying(l.mode))) return false; // (a jump also starts the icon's spin)
        if (want) {
            bool jumps = !flying(l.mode) && l.ground;
            if (l.fired > 0 || (jumps && l.mode == Spider)) return false;
            l.jump = l.ring = l.stJump = l.stRing = true;
            l.pressRing = false;
            if (jumps) jumpOff(l);
        } else {
            l.jump = l.ring = false;
            l.pad = true;
        }
        l.held = want;
        l.roll = false;
        return true;
    }

    // ---- between the struct and the real hidden player ------------------------
    struct Shape { uint8_t mode = 255; float size = 0, bx = 0, by = 0, bw = 0, bh = 0; } shape;
    struct Limits { sim::World world; bool bounded = false, set = false; float low = 0, high = 0; } limits;

    inline uint8_t modeOf(PlayerObject* p) {
        return p->m_isShip ? Ship : p->m_isBird ? Bird : p->m_isBall ? Ball : p->m_isDart ? Dart
             : p->m_isRobot ? Robot : p->m_isSpider ? Spider : p->m_isSwing ? Swing : Cube;
    }

    // Reads the hidden player into `cur`. `since`: portals touched on that
    // tick or later still count as being touched.
    inline void read(PlayerObject* p, bool held, int since) {
        auto& l = cur;
        auto pos = p->getPosition();
        l.x = pos.x; l.y = pos.y;
        l.turn = p->getRotation();
        l.lastX = p->m_lastPosition.x; l.lastY = p->m_lastPosition.y;
        l.yv = p->m_yVelocity; l.time = p->m_totalTime; l.boost = p->m_accelerationOrSpeed;
        l.speed = p->m_playerSpeed; l.dx = static_cast<double>(p->m_playerSpeed) * p->m_speedMultiplier;
        l.grav = p->m_gravity; l.start = p->m_yStart; l.gravMod = p->m_gravityMod; l.size = p->m_vehicleSize;
        l.flipT = p->m_lastFlipTime; l.modeT = p->m_gameModeChangedTime; l.spidT = p->m_lastSpiderFlipTime;
        l.fallY = p->m_fallStartY; l.landed = p->m_stateOnGround;
        l.rings = p->m_touchingRings ? static_cast<int>(p->m_touchingRings->count()) : 0;
        l.fired = static_cast<int>(p->m_usedRings.size());
        l.mode = modeOf(p);
        l.held = held; l.up = p->m_isUpsideDown; l.jump = p->m_jumpBuffered; l.ring = p->m_stateRingJump;
        l.rising = p->m_isRising; l.ground = p->m_isOnGround; l.touching = p->m_touchingGround;
        l.accel = p->m_isAccelerating; l.pad = p->m_touchedPad; l.wasJump = p->m_wasJumpBuffered; l.wasPad = p->m_wasRobotJump;
        l.fallen = p->m_hasStartedFalling; l.flipLanded = p->m_landedSinceFlip; l.pressRing = p->m_ringJumpedSincePress;
        l.stJump = p->m_stateJumpBuffered; l.stRing = p->m_statePreJump;
        l.onSlope = p->m_isOnSlope; l.dashing = p->m_isDashing; l.wasTouching = p->m_wasTouchingGround;
        l.quick = false; l.roll = false; l.side = 0;

        // What fast ticks never change, in one number.
        uint64_t h = 0x9e3779b97f4a7c15ull;
        auto mix = [&](uint64_t v) { h ^= v + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2); };
        auto bits = [](auto v) { uint64_t out = 0; std::memcpy(&out, &v, sizeof(v)); return out; };
        mix(bits(l.size)); mix(bits(l.speed));
        mix(bits(sim::world.height)); mix(bits(sim::world.centerY)); mix(sim::world.free);
        bool orbs = p->m_touchedRing || p->m_touchedCustomRing || p->m_touchedGravityPortal || p->m_brokeBlockSincePress;
        bool slope = p->m_isOnSlope || p->m_wasOnSlope;
        bool touchingPortal = false;
        for (auto& c : sim::contacts) if (c.tick >= since) { touchingPortal = true; mix(static_cast<uint64_t>(c.id) + 1); }
        mix(static_cast<uint64_t>(l.mode) << 8 | static_cast<uint64_t>(p->m_touchedRing) | static_cast<uint64_t>(p->m_touchedCustomRing) << 1 |
            static_cast<uint64_t>(p->m_touchedGravityPortal) << 2 | static_cast<uint64_t>(p->m_brokeBlockSincePress) << 3 |
            static_cast<uint64_t>(p->m_isOnSlope) << 4 | static_cast<uint64_t>(p->m_wasOnSlope) << 5 | static_cast<uint64_t>(p->m_isDashing) << 6);
        mix(static_cast<uint64_t>(l.rings) << 32 | p->m_usedRings.size());
        if (p->m_isDashing) mix(bits(p->m_dashY));
        if (slope) {
            mix(reinterpret_cast<uintptr_t>(p->m_currentSlope2));
            mix(bits(p->m_slopeStartTime));
            mix(bits(p->m_slopeVelocity));
            mix(p->m_slopeIsDownhill);
        }
        uint64_t spent = 0; // which orbs, pads and portals are used up, in any order
        for (auto* o : sim::used) spent += (reinterpret_cast<uintptr_t>(o) >> 4) * 0x9e3779b97f4a7c15ull;
        mix(spent);
        // What the letter blocks do for you, a few ticks each.
        auto left = [](auto v) { return v > 0 ? static_cast<uint64_t>(v) : uint64_t{0}; };
        if (uint64_t notes = left(p->m_stateDartSlide) | left(p->m_stateHitHead) << 8 | left(p->m_stateNoAutoJump) << 16 | left(p->m_stateFlipGravity) << 24) {
            h ^= notes * 0x9e3779b97f4a7c15ull;
        }
        l.hk = h;

        l.calm = !orbs && !slope && !touchingPortal && l.rings == 0 && !p->m_isDashing && !p->m_isPlatformer && !p->m_isSideways &&
            !p->m_isLocked && !p->m_wasTeleported && !p->m_isCollidingWithSlope && !p->m_isOutOfBounds &&
            p->m_stateForce <= 0 && p->m_stateNoAutoJump <= 0 && p->m_stateDartSlide <= 0 && p->m_stateHitHead <= 0 &&
            p->m_stateFlipGravity <= 0 && p->m_stateBoostY <= 0 && p->m_stateBoostX <= 0 && p->m_stateNoWallPush <= 0 && p->m_stateScale <= 0 &&
            sim::pendingSpeed <= 0.f && std::abs(l.yv) < 900.0 && l.x > 0.f;
#ifndef PIB_OFFLINE
        l.calm = l.calm && !p->m_isGoingLeft && !p->m_unkA99 && p->m_reverseSyncStep == 0.0 && p->m_maybeReverseSpeed == 0.0 &&
            !p->m_controlsDisabled && !p->m_inputsLocked && !p->m_isDead;
        l.oddFall = l.mode != Swing && !p->m_fixGravityBug;
#endif
        l.clear = p->m_lastCollisionBottom == -1 && p->m_lastCollisionTop == -1 && p->m_lastCollisionLeft == -1 &&
            p->m_lastCollisionRight == -1 && !p->m_wasCollidingTopOrBottom && p->m_collidedTopMinY == 0.0 && p->m_collidedBottomMaxY == 0.0;
        if (!l.calm) return;

        if (shape.mode != l.mode || shape.size != l.size) {
            auto r = p->getObjectRect();
            shape = {l.mode, l.size, r.getMinX() - l.x, r.getMinY() - l.y, r.size.width, r.size.height};
        }
        l.bx = shape.bx; l.by = shape.by; l.bw = shape.bw; l.bh = shape.bh;
        bool bounded = !sim::world.free && ((l.mode != Cube && l.mode != Robot) || sim::owner->m_gameState.m_isDualMode);
        if (!limits.set || limits.bounded != bounded || !(limits.world == sim::world)) {
#ifdef PIB_OFFLINE
            float floor = sim::owner->m_floor, ceil = sim::owner->m_ceil;
#else
            float floor = 90.f, ceil = sim::owner->m_maxGameplayY;
#endif
            // A portal changed them during this tick: the game doesn't know yet.
            auto lent = sim::WorldScope::swapIn(sim::world);
            limits = {sim::world, bounded, true, bounded ? sim::owner->getMinPortalY() : floor, bounded ? sim::owner->getMaxPortalY() : ceil};
            sim::WorldScope::swapIn(lent);
        }
        l.low = limits.low; l.high = limits.high;
#ifdef PIB_OFFLINE
        l.half = p->halfHeight();
#else
        l.half = p->m_unkAngle1 * 0.5f * l.size;
#endif
    }

    // After a full tick that began as `was`: did it end just as it began, one
    // step further along the same flat surface?
    inline void findRoll(Lite const& was) {
        auto& l = cur;
        l.roll = false;
        if (l.clear || !l.calm || !was.calm || was.clear) return;
        if (l.y != was.y || l.yv != was.yv || l.boost != was.boost || l.hk != was.hk || l.landed != was.landed || l.mode != was.mode) return;
        if (l.held != was.held || l.up != was.up || l.jump != was.jump || l.ring != was.ring || l.rising != was.rising ||
            l.ground != was.ground || l.touching != was.touching || l.accel != was.accel || l.pad != was.pad || l.wasJump != was.wasJump ||
            l.wasPad != was.wasPad || l.fallen != was.fallen || l.flipLanded != was.flipLanded || l.pressRing != was.pressRing ||
            l.stJump != was.stJump || l.stRing != was.stRing || l.wasTouching != was.wasTouching || l.speed != was.speed) return;
        float feet = l.y + l.by, head = feet + l.bh;
        for (int side : {-1, 1}) {
            l.side = static_cast<int8_t>(side);
            l.line = side < 0 ? feet : head;
            bool support = l.edge = std::abs(side < 0 ? l.y - l.half - l.low : l.high - l.half - l.y) < 0.01f;
            if (around(l, l.x, l.y, true, &support) == Around::Nothing && support) { l.roll = true; return; }
        }
    }

    // Writes `cur` into the hidden player, whose heavy state is already right.
    inline void write(PlayerObject* p) {
        auto& l = cur;
        auto pos = p->getPosition();
        if (pos.x != l.x || pos.y != l.y) p->setPosition(CCPoint(l.x, l.y));
        p->m_lastPosition = CCPoint(l.lastX, l.lastY);
        p->m_yVelocity = l.yv; p->m_totalTime = l.time; p->m_accelerationOrSpeed = l.boost;
        p->m_jumpBuffered = l.jump; p->m_stateRingJump = l.ring; p->m_isRising = l.rising; p->m_isOnGround = l.ground;
        p->m_touchingGround = l.touching; p->m_isAccelerating = l.accel; p->m_touchedPad = l.pad;
        p->m_wasJumpBuffered = l.wasJump; p->m_wasRobotJump = l.wasPad; p->m_hasStartedFalling = l.fallen;
        p->m_ringJumpedSincePress = l.pressRing; p->m_stateJumpBuffered = l.stJump; p->m_statePreJump = l.stRing;
        p->m_wasTouchingGround = l.wasTouching; p->m_fallStartY = l.fallY; p->m_stateOnGround = l.landed;
        p->m_holdingButtons[static_cast<int>(PlayerButton::Jump)] = l.held;
#ifdef PIB_HAS_ROTATION
        if (turns) {
            if (p->getRotation() != l.turn) p->setRotation(l.turn);
            p->m_lastPlayerPos = CCPoint(l.x, l.y);
        }
#endif
        p->m_landedSinceFlip = l.flipLanded;
        if (p->m_isUpsideDown != l.up) {
            p->m_isUpsideDown = l.up;
            p->m_lastFlipTime = l.flipT;
            sim::clearLogs(p);
        }
        if (p->m_lastFlipTime != l.flipT) p->m_lastFlipTime = l.flipT;
        if (!l.quick) return;
        if (l.roll) {
            if (l.ground) p->m_lastLandTime = l.time;
            if (l.touching) p->m_lastGroundedPos = CCPoint(l.x, l.y);
        } else {
            p->m_prevCollisionBottom = p->m_prevCollisionTop = -1;
        }
        p->m_usedRingThisStep = false;
    }

    // ---- self-check -------------------------------------------------------------
    // Each of these is checked on its own: rare ones too.
    enum Way { Flies, Rolls, Dies, Presses, kWays };
    inline bool off[kModes] = {};             // this mode uses the game's code only
    inline unsigned checked[kModes] = {}, differed[kModes] = {}, seen[kModes * kWays] = {};
    inline char report[256] = "";             // set once when a mode is turned off, for the log
    inline unsigned long long quickTicks = 0, fullTicks = 0;
#ifndef PIB_FAST_CHECK
#define PIB_FAST_CHECK 256                    // after the first ones, one in this many
#endif
    inline constexpr unsigned kCheckFirst = 200;

    inline Way wayOf(Lite const& was, Lite const& now, Did did) {
        if (did == Did::Died) return Dies;
        if (was.up != now.up || (now.rising && !was.rising) || (was.ring && !now.ring)) return Presses;
        return now.roll ? Rolls : Flies;
    }
    inline bool due(uint8_t mode, Way way) {
        unsigned n = seen[mode * kWays + way]++;
        return n < kCheckFirst || n % PIB_FAST_CHECK == 0;
    }
    // `cur` is what the game's code made of the tick, `mine` what the fast path did.
    inline bool same(Lite const& mine, bool alive, bool died) {
        auto& l = cur;
        if (died || !alive) return died && !alive;
#ifdef PIB_HAS_ROTATION
        if (turns && std::abs(std::remainder(l.turn - mine.turn, 360.f)) > 0.02f) return false;
#endif
        return l.calm && std::abs(l.x - mine.x) < 0.002f && std::abs(l.y - mine.y) < 0.004f && std::abs(l.yv - mine.yv) < 0.0025 &&
            std::abs(l.boost - mine.boost) < 1e-4 && l.up == mine.up && l.ring == mine.ring && std::abs(l.flipT - mine.flipT) < 1e-6 && l.jump == mine.jump && (l.rising == mine.rising || l.mode == Dart) &&
            l.ground == mine.ground && (l.touching == mine.touching || l.mode == Dart) && (l.accel == mine.accel || l.mode == Dart) && l.pad == mine.pad && l.hk == mine.hk &&
            l.stJump == mine.stJump && std::abs(l.time - mine.time) < 1e-6 && l.clear == mine.clear;
    }
    // A new level: one odd case doesn't slow down the whole session.
    inline void forget() {
        for (int m = 0; m < kModes; ++m) { off[m] = false; checked[m] = differed[m] = 0; }
    }

    inline void judge(Lite const& was, Lite const& mine, bool alive, bool died) {
        auto m = was.mode;
        ++checked[m];
        if (same(mine, alive, died)) return;
        // Now and then a rounding goes the other way; more than that is a real difference.
        if (++differed[m] < 3 && checked[m] > 500 * differed[m]) return;
        if (off[m]) return;
        off[m] = true;
        std::snprintf(report, sizeof(report), "%s%s%s: from %.3f,%.3f v %.3f, game %.4f,%.4f v %.4f flags %d%d%d%d%d%d, fast %.4f,%.4f v %.4f flags %d%d%d%d%d%d",
            modeNames[m], was.roll ? " (rolling)" : "", died ? " (death)" : "", was.x, was.y, was.yv, cur.x, cur.y, cur.yv, alive, cur.calm, cur.clear, cur.rising, cur.ground, cur.touching,
            mine.x, mine.y, mine.yv, 1, mine.calm, mine.clear, mine.rising, mine.ground, mine.touching);
    }
}
