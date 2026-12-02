// Predictive Input Buffering
// ---------------------------------------------------------------------------
// Inputs are allowed to be early. When you press or let go of jump, the game
// doesn't see the change right away: a hidden copy of your player is run
// ahead through the game's own movement and collision code for every tick in
// the buffer window, and the change reaches the game on the earliest tick
// that is clear: no later tick gives you clearly more room, and you can
// still be saved after it (a follow-up input, or a press on an orb, keeps
// you alive). If no tick is clear, the one that survives longest is used.
//
// - Early click into a tight gap: waits for the tick that threads it.
// - Open space: the click goes through right away.
// - Let go early: the hold is extended the same way.
// - It never cuts a hold short, and never makes up a press you didn't make.
//
// Hook overview (GD 2.2091, Geode v6.1.0):
//   GJBaseGameLayer::handleButton          real jump input
//   GJBaseGameLayer::processCommands       once per physics tick; sends held-back
//                                          presses/releases when their tick comes
//   GJBaseGameLayer::collisionCheckObjects filters objects the hidden player may touch
//   EnhancedGameObject activation hooks    orbs/pads the hidden player uses stay unused
//   power on/off, RingObject glow/circle   the hidden player's touches don't light up orbs
//   PlayLayer::destroyPlayer               the hidden player "dies" here instead
//   PlayerObject::update                   records the physics step size the game uses
//   PlayLayer::resetLevel / onQuit         clears state
//   LevelEditorLayer::playerTookDamage     the hidden player "dies" here in editor playtests
//   LevelEditorLayer::onStopPlaytest       clears state
// ---------------------------------------------------------------------------

#include <Geode/Geode.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/modify/LevelEditorLayer.hpp>
#include <Geode/modify/PlayerObject.hpp>
#include <Geode/modify/EnhancedGameObject.hpp>
#include <Geode/modify/RingObject.hpp>

#include <algorithm>
#include <chrono>
#include <climits>
#include <cmath>

using namespace geode::prelude;

namespace {
    constexpr int kJumpButton = 1;     // PlayerButton::Jump (2/3 are platformer left/right)
    constexpr int kSurvived = INT_MAX; // "lived through the whole lookahead"

    constexpr int kStepBudget = 30000; // max simulated steps per decision

    struct PlayerBuffer {
        bool realHeld = false;       // the player's real jump button state
        bool gdHeld = false;         // the jump state the game has been told about
        bool pending = false;        // a press/release is waiting for its tick
        bool target = false;         // what it will set the button to
        int wait = 0;                // ticks until it reaches the game
        bool changedThisTick = false;// we already changed the button this tick
        int changes[4] = {};         // ticks of your last real presses/releases, oldest first
        int nChanges = 0;
        // Cube-like modes re-check a held-back input on every tick instead of
        // picking its tick up front (see PIBGameLayer::recheck).
        bool incremental = false;
        int waited = 0;              // ticks it has been held back
        int bestEnd = 0;             // latest death (in ticks from the press) seen so far
    };

    PlayerBuffer g_buf[2];
    GJBaseGameLayer* g_layer = nullptr;
    int g_tick = 0; // physics ticks seen, for timing your inputs
    bool g_injecting = false; // true while we forward input from our own hooks

    // ---- settings (read live so changes apply immediately) ------------------
    template <class T> T setting(char const* key) { return Mod::get()->getSettingValue<T>(key); }

    bool enabled()         { return setting<bool>("enabled"); }
    int  windowFrames()    { return static_cast<int>(setting<int64_t>("buffer-window")); }
    int  survivalTicks()   { return static_cast<int>(setting<int64_t>("survival-ticks")); }
    int  reactionTicks()   { return static_cast<int>(setting<int64_t>("reaction-ticks")); }
    bool spamDetection()   { return setting<bool>("spam-detection"); }
    int  spamMs()          { return static_cast<int>(setting<int64_t>("spam-interval")); }
    bool shipNearDeath()   { return setting<std::string>("ship-timing") == "Only near death"; }
    int  thinkMs()         { return static_cast<int>(setting<int64_t>("think-time")); }

    // Remember when you pressed or let go.
    void noteChange(PlayerBuffer& b) {
        if (b.nChanges == 4) {
            for (int i = 0; i < 3; ++i) b.changes[i] = b.changes[i + 1];
            b.nChanges = 3;
        }
        b.changes[b.nChanges++] = g_tick;
    }

    // Spamming: your last 4 presses/releases (this one included) came on
    // average less than the Spam Speed setting apart.
    bool spamming(PlayerBuffer const& b) {
        if (!spamDetection() || b.nChanges < 4) return false;
        double spanTicks = b.changes[3] - b.changes[0];
        return spanTicks / 3.0 * (1000.0 / 240.0) <= spamMs();
    }
    bool countRendered()   { return setting<std::string>("frame-unit") == "Rendered frames"; }
    bool debugLog()        { return setting<bool>("debug-log"); }

    // The buffer window converted to physics ticks (240 per second).
    int windowTicks() {
        int frames = windowFrames();
        if (!countRendered()) return frames;
        double interval = CCDirector::get()->getAnimationInterval();
        return std::max(1, static_cast<int>(std::lround(frames * interval * 240.0)));
    }

    void clearPending() {
        for (auto& b : g_buf) { b.pending = false; b.incremental = false; b.changedThisTick = false; }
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

    // Time limit per decision, so a click never causes a lag spike. Past the
    // soft deadline no new runs start; past the hard one a run is abandoned
    // (timedOut) and the input simply goes through.
    using Clock = std::chrono::steady_clock;
    Clock::time_point softDeadline, hardDeadline, clockStart;
    bool timedOut = false;
    int cutAt = INT_MAX;            // tick a timed-out run stopped on
    // Time spent re-checking held-back inputs this frame (see recheck), so
    // checking every tick never adds up to a lag spike.
    Clock::duration frameUsed{};
    Clock::time_point lastTickEnd{};

    // softUs: no new runs start after this. hardUs: a run is abandoned.
    void startClock(int softUs, int hardUs) {
        auto now = Clock::now();
        clockStart = now;
        softDeadline = now + std::chrono::microseconds(softUs);
        hardDeadline = now + std::chrono::microseconds(hardUs);
        timedOut = false;
        cutAt = INT_MAX;
        stepsUsed = 0;
    }
    void startClock(int ms) { startClock(ms * 1000, ms * 2000); }
    Clock::duration elapsed() { return Clock::now() - clockStart; }
    bool overBudget() {
        return timedOut || stepsUsed >= kStepBudget || Clock::now() > softDeadline;
    }

    // Orbs/pads the hidden player used. They are tracked here instead of on
    // the objects, so the real player can still use them.
    PlayerObject* source = nullptr; // the real player being simulated
    std::vector<GameObject*> used;

    int curTick = 0;                // tick being simulated
    std::vector<int> ringUses;      // ticks on which the hidden player used an orb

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
        // The last argument ("in a PlayLayer") makes jumps count toward the
        // level's stats through PlayLayer, which crashes in the editor (no
        // PlayLayer there) and would inflate your jump count in levels. The
        // editor's own players use false and move the same way.
        player = PlayerObject::create(1, 1, gl, holder, false);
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

    // Button state per simulated tick (1 = held).
    using Schedule = std::vector<char>;

    // Ticks on which the hidden player touched an orb in the last run.
    std::vector<int> orbTicks;

    // Ticks survived (0 = dies on the first tick), or kSurvived.
    int run(GJBaseGameLayer* gl, PlayerObject* real, bool startHeld, Schedule const& sched) {
        int horizon = static_cast<int>(sched.size());
        if (!real || !ensure(gl)) return kSurvived;
        copyState(real);

        running = true; died = false; unknown = false;
        source = real;
        used.clear();
        orbTicks.clear();
        ringUses.clear();
        curTick = 0;

        bool held = false;
        if (startHeld) { player->pushButton(PlayerButton::Jump); held = true; }
        if (player->m_touchingRings) {
            player->m_touchingRings->removeAllObjects();
            if (real->m_touchingRings) player->m_touchingRings->addObjectsFromArray(real->m_touchingRings);
        }

        int result = kSurvived;
        for (int t = 0; t < horizon; ++t) {
            curTick = t;
            bool want = sched[t] != 0;
            if (want != held) {
                if (want) player->pushButton(PlayerButton::Jump);
                else player->releaseButton(PlayerButton::Jump);
                held = want;
            }
            player->update(stepDt);
            gl->checkCollisions(player, stepDt, false);
            ++stepsUsed;
            if ((t & 7) == 7 && Clock::now() > hardDeadline) { timedOut = true; cutAt = t; break; }
            if (died) { result = t; break; }
            if (unknown) break; // can't see past this: count it as surviving
            if (player->m_touchingRings && player->m_touchingRings->count() > 0) orbTicks.push_back(t);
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
    constexpr int kMaxRepairs = 8;    // follow-up inputs tried per candidate
    constexpr int kMaxOrbRepairs = 4; // follow-up orb presses tried when measuring room
    constexpr int kPerOrb = 5;        // press timings tried per stretch of orb contact
    constexpr int kOrbTries = 10;     // orb press timings tried per follow-up
    // How many ticks before a death a follow-up press/release is tried.
    constexpr int kRepairOffsets[] = {1, 3, 6, 10, 16, 24, 36, 54};

    std::string fmtSurv(int s) { return s == kSurvived ? std::string("savable") : "dies at " + std::to_string(s); }

    struct Ctx {
        GJBaseGameLayer* gl;
        PlayerObject* p;
        PlayerObject* other;   // second player when one button moves both
        bool startHeld;
        std::vector<int> orbs; // orb-contact ticks seen by the last survival() call
        int firstRing = INT_MAX; // first tick an orb was used in the last survival() call

        // Worst survival of the players this button controls.
        int survival(sim::Schedule const& sc) {
            int s = sim::run(gl, p, startHeld, sc);
            orbs = sim::orbTicks;
            firstRing = sim::ringUses.empty() ? INT_MAX : sim::ringUses.front();
            if (other && !other->m_isDead) {
                s = std::min(s, sim::run(gl, other, startHeld, sc));
                orbs.insert(orbs.end(), sim::orbTicks.begin(), sim::orbTicks.end());
                if (!sim::ringUses.empty()) firstRing = std::min(firstRing, sim::ringUses.front());
            }
            return s;
        }
    };

    // Set the button to `held` from tick k on.
    void holdFrom(sim::Schedule& sc, int k, bool held) {
        for (size_t t = k; t < sc.size(); ++t) sc[t] = held;
    }

    // Press timings on orbs strictly between lo and hi: a few spread over each
    // stretch of orb contact (first, last and in between), kOrbTries at most.
    std::vector<int> orbCandidates(std::vector<int> orbs, int lo, int hi) {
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

    struct Outcome {
        int death = kSurvived;     // tick of death, or kSurvived
        int presses = 0;           // follow-up inputs the search needed
        int firstRing = INT_MAX;   // first orb use without follow-ups
    };

    // Better outcome: survives, then needs fewer follow-ups, then lives longer.
    bool beats(Outcome const& a, Outcome const& b) {
        bool as = a.death == kSurvived, bs = b.death == kSurvived;
        if (as != bs) return as;
        if (as) return a.presses < b.presses;
        return a.death > b.death;
    }

    // "Can you still be saved?" Sends the change on tick d, then lets a
    // follow-up player react: whenever the run dies, try one more input and
    // keep the one that lives longest, then repeat. Follow-ups are a press or
    // release at least `reaction` ticks after the previous input, or a press
    // on an orb at any timing (a fresh press if you're holding into it, e.g. a
    // black orb right after a yellow one). With `orbsOnly`, only orb presses
    // are tried.
    //
    // salvageFrom starts from a schedule that was already run (it died at s,
    // touching orbs on `orbs`), whose last input was on tick `last`.
    Outcome salvageFrom(Ctx& ctx, sim::Schedule sched, int s, std::vector<int> orbs, int firstRing,
                        int last, int reaction, bool orbsOnly) {
        Outcome out;
        out.firstRing = firstRing;
        int maxRepairs = orbsOnly ? kMaxOrbRepairs : kMaxRepairs;
        for (int i = 0; i < maxRepairs && s != kSurvived; ++i) {
            std::vector<std::pair<int, bool>> tries; // tick, on an orb
            if (!orbsOnly) {
                for (int off : kRepairOffsets) {
                    int k = s - off;
                    if (k < last + reaction) break;
                    tries.push_back({k, false});
                }
            }
            for (int k : orbCandidates(orbs, last, s)) tries.push_back({k, true});
            if (tries.empty()) break; // dies before you could do anything

            int best = s, bestK = -1;
            sim::Schedule bestSched;
            std::vector<int> bestOrbs;
            for (auto [k, orb] : tries) {
                if (sim::overBudget()) break;
                sim::Schedule sc = sched;
                if (!orb || !sched[k]) {
                    holdFrom(sc, k, !sched[k]); // press if released, let go if held
                } else if (k - 1 > last) {
                    sc[k - 1] = 0;              // holding into an orb: let go a tick
                    holdFrom(sc, k, true);      // and press it fresh
                } else {
                    continue;
                }
                int s2 = ctx.survival(sc);
                // Cut off by the time limit before getting past the old death: no news.
                if (sim::timedOut && s2 == kSurvived && sim::cutAt <= s) s2 = s;
                if (s2 > best) { best = s2; bestK = k; bestSched = std::move(sc); bestOrbs = ctx.orbs; }
                if (best == kSurvived) break;
            }
            if (bestK < 0) break;
            sched = std::move(bestSched);
            orbs = std::move(bestOrbs);
            last = bestK;
            s = best;
            ++out.presses;
        }
        out.death = s;
        return out;
    }

    Outcome salvage(Ctx& ctx, int d, bool target, int horizon, int reaction, bool orbsOnly) {
        sim::Schedule sched(d + horizon, ctx.startHeld);
        holdFrom(sched, d, target);
        int s = ctx.survival(sched);
        return salvageFrom(ctx, std::move(sched), s, ctx.orbs, ctx.firstRing, d, reaction, orbsOnly);
    }

    // Picks the delay (in ticks) for a press/release.
    //
    // For each tick in the buffer window it simulates sending the change on
    // that tick with no follow-up input except orb presses (an orb press can
    // always be timed). Then, from the earliest tick on:
    //
    // - If the change uses an orb right away (before you could react), there
    //   are no take-backs, so only its best timing counts: it is used only if
    //   no later tick beats it (survives, with fewer follow-up presses, or
    //   lives longer). An early or wrong-orb click waits for the right one.
    // - Otherwise it is used once it is clear: no later tick gives clearly
    //   more room (time until you'd hit something, beyond the ticks waited
    //   plus the reaction time), and you can still be saved after it. An
    //   early click into a tight gap waits; in open space it goes through.
    //
    // If no tick qualifies, the best outcome is used.
    // `other` is the second player when one button controls both (dual mode
    // without 2-player): then the worse of the two counts.
    // How much the mod may hold an input back.
    enum class Style {
        Clear,     // wave: wait for the clear tick (room comparison, orb timing)
        NearDeath, // spamming, ship: wait only if you couldn't react in time
        AnyWay,    // cube-like modes: wait only if no later inputs at all could save you
    };

    int bestDelay(GJBaseGameLayer* gl, PlayerObject* p, PlayerObject* other,
                  PlayerBuffer const& b, bool target, Style style) {
        int window = windowTicks();
        int horizon = survivalTicks();
        // AnyWay: follow-up inputs may come on any later tick, not just after
        // your reaction time ("any conceivable way to survive").
        int reaction = style == Style::AnyWay ? 1 : reactionTicks();
        sim::startClock(thinkMs());
        Ctx ctx{gl, p, other, b.gdHeld, {}};

        // Outcome per candidate tick (orb presses only as follow-ups), measured as needed.
        std::vector<Outcome> res;
        int limit = window; // last usable candidate tick
        auto known = [&](int d) {
            while (d <= limit && static_cast<int>(res.size()) <= d) {
                int e = static_cast<int>(res.size());
                if (e > 0 && sim::overBudget()) { limit = e - 1; break; }
                Outcome o = salvage(ctx, e, target, horizon, reaction, true);
                if (o.death != kSurvived && o.death < e) { limit = e - 1; break; } // dies before it would be sent
                res.push_back(o);
            }
            return d <= limit;
        };
        auto room = [&](int d) { return res[d].death == kSurvived ? horizon : res[d].death - d; };
        // Savable after tick d? -1 = not checked yet (ran out of time), 0 = no, 1 = yes.
        std::vector<signed char> sav;
        auto check = [&](int d) -> int {
            if (res[d].death == kSurvived) return 1;
            if (static_cast<int>(sav.size()) <= d) sav.resize(d + 1, -1);
            if (sav[d] < 0 && !sim::overBudget())
                sav[d] = salvage(ctx, d, target, horizon, reaction, false).death == kSurvived;
            return sav[d];
        };
        auto savable = [&](int d) { return check(d) == 1; };

        // Sending now is checked first, so running out of time can never make
        // the mod hold back an input that works right away. A later tick is
        // only used once it's proven savable too; otherwise the input is sent
        // now (or if it couldn't be checked).
        known(0);
        bool nowSafe = check(0) != 0;

        int bestD = -1;
        bool orb = false;
        for (int d = 0; bestD < 0 && known(d); ++d) {
            bool better = false;
            if (style != Style::AnyWay && res[d].firstRing < d + reaction) {
                for (int e = d + 1; !better && known(e); ++e) better = beats(res[e], res[d]);
                if (!better && savable(d)) { bestD = d; orb = true; }
                continue;
            }
            if (res[d].death == kSurvived) { bestD = d; break; } // full room, and orb presses alone save you
            // NearDeath / AnyWay: skip the room comparison, so the input goes
            // through unless you couldn't be saved after it.
            for (int e = d + 1; style == Style::Clear && !better && known(e); ++e)
                better = room(e) - room(d) > (e - d) + reaction;
            if (!better && savable(d)) bestD = d;
        }
        bool clear = bestD >= 0;
        if (!clear) {
            bestD = 0;
            // Only when sending now is sure to kill you: use the tick that does best.
            if (!nowSafe)
                for (int d = 1; d < static_cast<int>(res.size()); ++d) if (beats(res[d], res[bestD])) bestD = d;
        }
        if (sim::timedOut) {
            // A single run hit the time limit: the results can't be trusted, so
            // don't interfere and send the input now.
            if (debugLog()) log::info("PIB: {} sent now (look-ahead hit the time limit after {} steps)",
                target ? "press" : "release", sim::stepsUsed);
            return 0;
        }

        if (debugLog() && (bestD > 0 || !clear)) {
            log::info("PIB: {} sent {} tick(s) late ({}{}{}; now: {}, room {}; sent: {}, room {}, {} follow-up press(es); {} steps)",
                target ? "press" : "release", bestD,
                clear ? "clear" : "no clear tick, best outcome", orb ? ", orb timing" : "",
                style == Style::AnyWay ? ", any way to survive" : style == Style::NearDeath ? ", near death only" : "",
                fmtSurv(res[0].death), room(0), fmtSurv(res[bestD].death), room(bestD),
                res[bestD].presses, sim::stepsUsed);
        }
        return bestD;
    }

    // Cube-like modes: is there any way to survive if the change is sent on
    // the next tick? Follow-up inputs may come on any later tick. `end` is
    // when the plain runs (a tap / holding on) die, to tell whether waiting
    // is still helping. Never interferes when unsure: a run cut off by the
    // time limit before it died counts as surviving.
    struct NowCheck { bool ok = false; int end = 0; };

    NowCheck checkNow(GJBaseGameLayer* gl, PlayerObject* p, PlayerObject* other,
                      bool startHeld, bool target, int softUs) {
        int horizon = survivalTicks();
        sim::startClock(softUs, softUs + thinkMs() * 1000);
        Ctx ctx{gl, p, other, startHeld, {}};
        NowCheck r;

        struct Start { sim::Schedule sc; int s; std::vector<int> orbs; int ring; };
        std::vector<Start> starts;
        auto start = [&](sim::Schedule sc) {
            int s = ctx.survival(sc);
            r.end = std::max(r.end, s);
            if (s == kSurvived) r.ok = true;
            starts.push_back({std::move(sc), s, ctx.orbs, ctx.firstRing});
        };
        // A tap first: it leaves the most room for follow-ups, and in these
        // modes how long you hold rarely matters. Then holding on.
        if (target) {
            sim::Schedule tap(horizon, 0);
            tap[0] = 1;
            start(std::move(tap));
        }
        if (!r.ok && !sim::overBudget()) start(sim::Schedule(horizon, target));
        // Then follow-up inputs, starting from the run that lived longest.
        std::sort(starts.begin(), starts.end(), [](Start const& a, Start const& b) { return a.s > b.s; });
        for (auto& st : starts) {
            if (r.ok || sim::overBudget()) break;
            r.ok = salvageFrom(ctx, st.sc, st.s, st.orbs, st.ring, 0, 1, false).death == kSurvived;
        }
        return r;
    }
}

// ---- orbs/pads used by the hidden player don't count for the real one ---------
#define PIB_ACTIVATION_HOOKS(Class)                                              \
    void activatedByPlayer(PlayerObject* p) {                                    \
        if (sim::isSim(p)) {                                                     \
            if (!sim::wasUsed(this)) sim::used.push_back(this);                  \
            if (typeinfo_cast<RingObject*>(static_cast<GameObject*>(this)))      \
                sim::ringUses.push_back(sim::curTick);                           \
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
class $modify(PIBEnhancedObject, EnhancedGameObject) {
    PIB_ACTIVATION_HOOKS(EnhancedGameObject)

    // An orb lights up ("powers on") while a player overlaps it, and goes dark
    // when they leave. The hidden player's touches must not change that: it
    // would light up orbs in your future path, or turn off the one you're in.
    void powerOnObject(int state) {
        if (sim::running) return;
        EnhancedGameObject::powerOnObject(state);
    }
    void powerOffObject() {
        if (sim::running) return;
        EnhancedGameObject::powerOffObject();
    }
};

// Orbs override the light-up with their white glow, and burst a circle when used.
class $modify(PIBRing, RingObject) {
    void powerOnObject(int state) {
        if (sim::running) return;
        RingObject::powerOnObject(state);
    }
    void spawnCircle() {
        if (sim::running) return;
        RingObject::spawnCircle();
    }
};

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
        if (down != b.realHeld) noteChange(b);
        b.realHeld = down;

        if (!applies(p)) {
            b.pending = false;
            if (down != b.gdHeld) setGame(down, idx);
            return;
        }
        if (b.pending) {
            if (b.target == down) return;        // already on its way
            if (b.target && !down) return;       // a tap: the press still lands, then the release is timed
            b.pending = false;                   // pressed again while a release was held back:
            b.incremental = false;
            return;                              // the game still sees it held
        }
        if (down == b.gdHeld) return;
        if (b.changedThisTick) return;           // decided next tick, so a press lasts at least one tick
        decide(idx, p, down);
    }

    // In dual mode without 2-player, one button moves both players.
    PlayerObject* otherFor(int idx) {
        bool shared = idx == 0 && m_gameState.m_isDualMode &&
            !(m_levelSettings && m_levelSettings->m_twoPlayerMode);
        return shared ? m_player2 : nullptr;
    }

    void send(int idx, bool target) {
        auto& b = g_buf[idx];
        b.pending = false;
        b.incremental = false;
        setGame(target, idx);
        b.changedThisTick = true;
    }

    void decide(int idx, PlayerObject* p, bool target) {
        auto& b = g_buf[idx];
        // While you spam, and in ship (by default), you're correcting all the
        // time, so the mod stays out of the way: a release always goes through
        // right away (it never holds longer than you), and a press only waits
        // if it would kill you before you could react (see bestDelay).
        bool nearDeathOnly = spamming(b) || (p->m_isShip && shipNearDeath());
        // Holding longer than you is only allowed where how long you hold
        // matters (wave direction, robot jump height, ship on Full timing).
        // In cube, ball, UFO, spider and swing it could only add an action you
        // didn't make, like a spider teleport or cube jump when you land.
        bool holdMatters = p->m_isDart || p->m_isRobot || (p->m_isShip && !shipNearDeath());
        // Cube, ball, UFO, robot, spider and swing: an input is only held back
        // if it would kill you no matter what you did afterwards. If any way to
        // survive exists, it goes through right away.
        bool cubeLike = !p->m_isShip && !p->m_isDart;
        Style style = cubeLike ? Style::AnyWay : nearDeathOnly ? Style::NearDeath : Style::Clear;
        if (!target && (nearDeathOnly || !holdMatters)) return send(idx, target);

        if (style == Style::AnyWay) {
            // Only "now" is checked here; if it can't be saved, the input is
            // re-checked on each following tick (recheck). That spreads the
            // look-ahead over several ticks instead of one big spike.
            NowCheck now = checkNow(this, p, otherFor(idx), b.gdHeld, target, thinkMs() * 1000);
            if (now.ok) return send(idx, target);
            b.pending = true;
            b.incremental = true;
            b.target = target;
            b.wait = windowTicks();
            b.waited = 0;
            b.bestEnd = now.end;
            if (debugLog()) log::info("PIB: {} held back (would die {} tick(s) later, no way out found; {} steps)",
                target ? "press" : "release", now.end, sim::stepsUsed);
            return;
        }

        int d = bestDelay(this, p, otherFor(idx), b, target, style);
        if (d == 0) return send(idx, target);
        b.pending = true;
        b.incremental = false;
        b.target = target;
        b.wait = d;
    }

    // A held-back cube-like input, once per tick: sent as soon as you can
    // survive after it, once waiting stops helping (the best moment has
    // passed: you would now die sooner than before), or when the buffer
    // window ends. The look-ahead shares Max Look-ahead Time per frame; a tick
    // with none left waits for the next one.
    void recheck(int idx, PlayerObject* p) {
        auto& b = g_buf[idx];
        ++b.waited;
        char const* why = nullptr;
        if (--b.wait <= 0) {
            why = "buffer window ended";
        } else {
            auto left = std::chrono::microseconds(thinkMs() * 1000) -
                std::chrono::duration_cast<std::chrono::microseconds>(sim::frameUsed);
            if (left.count() <= 0) return;
            NowCheck now = checkNow(this, p, otherFor(idx), b.gdHeld, b.target, static_cast<int>(left.count()));
            sim::frameUsed += sim::elapsed();
            int end = now.end == kSurvived ? kSurvived : now.end + b.waited;
            if (now.ok) why = "savable now";
            else if (end < b.bestEnd) why = "no way out found, waiting stopped helping";
            else b.bestEnd = end;
        }
        if (!why) return;
        if (debugLog()) log::info("PIB: {} sent {} tick(s) late ({})", b.target ? "press" : "release", b.waited, why);
        send(idx, b.target);
    }

    // ---- 2. the hidden player only touches what we can simulate --------------
    void collisionCheckObjects(PlayerObject* player, std::vector<GameObject*>* objects, int count, float dt) {
        if (!sim::running || player != sim::player || !objects) {
            return GJBaseGameLayer::collisionCheckObjects(player, objects, count, dt);
        }
        static std::vector<GameObject*> keep; // reused: this runs every simulated step
        keep.clear();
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

    // ---- 3. once per physics tick: send held-back input when its tick comes -
    void processCommands(float dt, bool isHalfTick, bool isLastTick) {
        syncLayer();
        ++g_tick;
        // Ticks within a frame run back to back; a gap means a new frame.
        if (sim::Clock::now() - sim::lastTickEnd > std::chrono::milliseconds(3)) sim::frameUsed = {};
        for (int idx = 0; idx < 2; ++idx) {
            auto& b = g_buf[idx];
            auto* p = playerFor(idx);
            b.changedThisTick = false;

            if (!applies(p)) {
                b.pending = false;
                if (b.realHeld != b.gdHeld) setGame(b.realHeld, idx);
                continue;
            }
            if (b.pending) {
                if (b.incremental) recheck(idx, p);
                else if (--b.wait <= 0) send(idx, b.target);
                continue;
            }
            // e.g. you let go while a tapped press was waiting: time the release now
            if (b.realHeld != b.gdHeld) decide(idx, p, b.realHeld);
        }
        GJBaseGameLayer::processCommands(dt, isHalfTick, isLastTick);
        if (isLastTick) sim::frameUsed = {}; // a new frame starts
        sim::lastTickEnd = sim::Clock::now();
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

    // Note when the hidden player jumps off an orb (see bestDelay).
    void ringJump(RingObject* ring, bool skipCheck) {
        if (sim::isSim(this)) sim::ringUses.push_back(sim::curTick);
        PlayerObject::ringJump(ring, skipCheck);
    }

    // Effects the hidden player would draw into the level: never shown.
    // (The spider teleport line made one click look like several teleports.)
    void spawnCircle() {
        if (sim::isSim(this)) return;
        PlayerObject::spawnCircle();
    }
    void playSpiderDashEffect(CCPoint from, CCPoint to) {
        if (sim::isSim(this)) return;
        PlayerObject::playSpiderDashEffect(from, to);
    }
    void playBumpEffect(int objectType, GameObject* object) {
        if (sim::isSim(this)) return;
        PlayerObject::playBumpEffect(objectType, object);
    }
    void spawnPortalCircle(ccColor3B color, float startRadius) {
        if (sim::isSim(this)) return;
        PlayerObject::spawnPortalCircle(color, startRadius);
    }
    void spawnScaleCircle() {
        if (sim::isSim(this)) return;
        PlayerObject::spawnScaleCircle();
    }
    void spawnDualCircle() {
        if (sim::isSim(this)) return;
        PlayerObject::spawnDualCircle();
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
        clearPending();
        PlayLayer::resetLevel();
    }

    void onQuit() {
        for (auto& b : g_buf) b = PlayerBuffer{};
        sim::destroy();
        g_layer = nullptr;
        PlayLayer::onQuit();
    }
};

// Editor playtests: hazards don't kill you there, they only flash the player
// ("took damage"). Count that as the hidden player's death, and keep the
// editor's own handling away from it. Stopping the playtest clears our state.
class $modify(PIBEditorLayer, LevelEditorLayer) {
    void playerTookDamage(PlayerObject* player) {
        if (sim::running && player == sim::player) {
            sim::died = true;
            return;
        }
        LevelEditorLayer::playerTookDamage(player);
    }

    void onStopPlaytest() {
        for (auto& b : g_buf) b = PlayerBuffer{};
        sim::destroy();
        g_layer = nullptr;
        LevelEditorLayer::onStopPlaytest();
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

        int frames = windowFrames();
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
        clearPending();

        if (Mod::get()->getSettingValue<bool>("toggle-notification")) {
            showToggleOverlay(now);
        }
        return true; // consume the key
    });
}
