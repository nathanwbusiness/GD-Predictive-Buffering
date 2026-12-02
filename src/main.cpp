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
#include <cstring>
#include <optional>
#include <unordered_map>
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
    bool fastLookahead()   { return setting<bool>("fast-lookahead"); }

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

    // Look-ahead cost of the current decision, for the debug log.
    std::string fmtCost() {
        double us = std::chrono::duration<double, std::micro>(sim::elapsed()).count();
        return fmt::format("{} steps in {:.2f} ms, {:.1f} us/step", sim::stepsUsed, us / 1000.0,
            sim::stepsUsed ? us / sim::stepsUsed : 0.0);
    }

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

    // ---- fast look-ahead ---------------------------------------------------
    //
    // The same questions as salvage(), answered with far fewer simulated
    // ticks:
    //
    // - Snapshots: the hidden player is saved on every tick (with GD's own
    //   practice-checkpoint save/load), so a candidate or follow-up input
    //   starts from its tick instead of replaying everything before it.
    // - Merging: two paths in the same state on the same tick have the same
    //   future, so once a state's result is known it is reused. A cube press
    //   anywhere in mid-air, or two jumps landing on the same block, collapse
    //   into one path this way.
    // - Searching: follow-ups that don't help (die no later) are dropped, the
    //   rest are tried best first, with backtracking while time is left, and
    //   the search stops as soon as one way to survive is found.
    //
    // Used for one player (not one button moving two players in dual mode,
    // which keeps the older salvage()), and only while "Fast Look-ahead" is on.
    namespace fast {
        struct Snap {
            PlayerCheckpoint* cp = nullptr;
            bool held = false;
            size_t used = 0, rings = 0;
            std::vector<CCObject*> touching;
        };

        enum class St { Alive, Died, Unknown, Timeout };

        bool heldNow = false;
        std::vector<std::vector<Snap>> levels; // snapshot buffers, one per search depth

        Snap& snapAt(int level, int i) {
            if (static_cast<int>(levels.size()) <= level) levels.resize(level + 1);
            auto& v = levels[level];
            if (static_cast<int>(v.size()) <= i) v.resize(i + 1);
            return v[i];
        }

        void releaseSnaps() {
            for (auto& v : levels) for (auto& s : v) if (s.cp) s.cp->release();
            levels.clear();
        }

        void save(Snap& s) {
            if (!s.cp) {
                s.cp = new PlayerCheckpoint(); // starts with one reference, ours
                if (!s.cp->init()) { s.cp->release(); s.cp = nullptr; return; }
            }
            sim::player->saveToCheckpoint(s.cp);
            s.held = heldNow;
            s.used = sim::used.size();
            s.rings = sim::ringUses.size();
            s.touching.clear();
            if (auto* arr = sim::player->m_touchingRings)
                for (unsigned i = 0; i < arr->count(); ++i) s.touching.push_back(arr->objectAtIndex(i));
        }

        void load(Snap const& s) {
            auto* p = sim::player;
            p->loadFromCheckpoint(s.cp);
            p->m_isDead = false;
            p->m_holdingButtons[static_cast<int>(PlayerButton::Jump)] = s.held;
            heldNow = s.held;
            sim::used.resize(s.used);
            sim::ringUses.resize(s.rings);
            if (auto* arr = p->m_touchingRings) {
                arr->removeAllObjects();
                for (auto* o : s.touching) arr->addObject(o);
            }
            sim::died = false;
            sim::unknown = false;
        }

        void setButton(bool want) {
            if (want == heldNow) return;
            if (want) sim::player->pushButton(PlayerButton::Jump);
            else sim::player->releaseButton(PlayerButton::Jump);
            heldNow = want;
        }

        St step(bool want, int t) {
            sim::curTick = t;
            setButton(want);
            sim::player->update(sim::stepDt);
            sim::owner->checkCollisions(sim::player, sim::stepDt, false);
            ++sim::stepsUsed;
            if ((sim::stepsUsed & 7) == 0 && sim::Clock::now() > sim::hardDeadline) {
                sim::timedOut = true;
                sim::cutAt = t;
                return St::Timeout;
            }
            if (sim::died) return St::Died;
            if (sim::unknown) return St::Unknown;
            return St::Alive;
        }

        bool touchingOrb() {
            return sim::player->m_touchingRings && sim::player->m_touchingRings->count() > 0;
        }

        template <class T> uint64_t bitsOf(T v) {
            uint64_t out = 0;
            std::memcpy(&out, &v, sizeof(T) < sizeof(out) ? sizeof(T) : sizeof(out));
            return out;
        }

        // Everything that decides the hidden player's future on tick t.
        uint64_t stateKey(int t) {
            auto* p = sim::player;
            uint64_t h = 0xcbf29ce484222325ull;
            auto mix = [&](uint64_t v) { h ^= v + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2); };
            mix(static_cast<uint64_t>(t));
            mix(bitsOf(p->m_position.x));
            mix(bitsOf(p->m_position.y));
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

        struct Known { int best; int death; int depth; };

        // One decision's search. Holds the hidden player from begin() to the
        // end of its life, with snapshots of the path with no change at all.
        struct Search {
            bool ok = false;
            int baseEnd = -1;            // last tick with a base snapshot
            int baseDeath = kSurvived;   // the base path (no change) dies here
            int end = 0;                 // ticks past this count as surviving
            int reaction = 1;
            bool orbsOnly = false;
            int rootFirstRing = INT_MAX; // first orb use after the change, no follow-ups
            int rootReach = 0;           // latest death of the plain runs (see NowCheck)
            int foundDepth = 0;
            bool cut = false;            // a result was cut short by the time limit
            std::vector<std::pair<int, int>> path, found; // follow-ups: tick, 0 release / 1 press / 2 re-press
            std::unordered_map<uint64_t, int> runEnd;    // state -> tick its no-change run dies
            std::unordered_map<uint64_t, Known> memo;    // state -> best result of a full search

            Search(GJBaseGameLayer* gl, PlayerObject* p, bool startHeld, int window) {
                if (!p || !sim::ensure(gl)) return;
                sim::copyState(p);
                sim::running = true;
                sim::died = false;
                sim::unknown = false;
                sim::source = p;
                sim::used.clear();
                sim::orbTicks.clear();
                sim::ringUses.clear();
                heldNow = false;
                if (startHeld) setButton(true);
                if (auto* arr = sim::player->m_touchingRings) {
                    arr->removeAllObjects();
                    if (p->m_touchingRings) arr->addObjectsFromArray(p->m_touchingRings);
                }
                ok = true;
                for (int u = 0; u <= window; ++u) {
                    save(snapAt(0, u));
                    baseEnd = u;
                    St st = step(startHeld, u);
                    if (st == St::Died) { baseDeath = u; break; }
                    if (st != St::Alive) break;
                }
            }
            ~Search() {
                if (!ok) return;
                setButton(false);
                sim::used.clear();
                sim::source = nullptr;
                sim::running = false;
            }

            uint64_t memoKey(uint64_t k, int last, int u) {
                int cooldown = std::max(0, last + reaction - u);
                return k ^ (static_cast<uint64_t>(cooldown) * 0x9e3779b97f4a7c15ull) ^
                    (orbsOnly ? 0x5bd1e995ull : 0) ^ (static_cast<uint64_t>(reaction) << 40);
            }

            // Apply a follow-up from a snapshot buffer: restores the tick and
            // sets the button. Returns false if it can't be done.
            bool apply(int level, int t0, int k, int act) {
                if (act == 2) { // holding into an orb: let go a tick, then press it fresh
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

            // The no-change run from here (tick t): when it dies, without snapshots.
            int probe(int t, int beat) {
                std::vector<uint64_t> keys;
                int death = kSurvived;
                bool held = heldNow;
                for (int u = t; u < end; ++u) {
                    uint64_t k = stateKey(u);
                    auto it = runEnd.find(k);
                    if (it != runEnd.end()) { death = it->second; break; }
                    keys.push_back(k);
                    St st = step(held, u);
                    if (st == St::Died) { death = u; break; }
                    if (st == St::Timeout) { cut = true; return std::min(u, beat); } // no news
                    if (st == St::Unknown) break;
                }
                for (auto k : keys) runEnd[k] = death;
                return death;
            }

            // Full search from the current state (tick t0, last input on `last`).
            // Returns kSurvived or the latest death reached.
            int search(int level, int t0, int last, int depthLeft) {
                bool held = heldNow;
                int n = 0, s = kSurvived, tail = -1, mergeAt = INT_MAX;
                std::vector<int> orbs;
                std::vector<uint64_t> keys, plain;
                size_t ring0 = sim::ringUses.size();
                for (int u = t0; u < end; ++u) {
                    uint64_t k = stateKey(u);
                    uint64_t mk = memoKey(k, last, u);
                    auto it = memo.find(mk);
                    if (it != memo.end() && (it->second.best == kSurvived || it->second.depth >= depthLeft)) {
                        mergeAt = u; tail = it->second.best; s = it->second.death;
                        break;
                    }
                    save(snapAt(level, n++));
                    keys.push_back(mk);
                    plain.push_back(k);
                    St st = step(held, u);
                    if (st == St::Died) { s = u; break; }
                    if (st == St::Timeout) {
                        if (level == 1) { s = kSurvived; break; } // the input itself: don't interfere when unsure
                        cut = true; s = u; break;
                    }
                    if (st == St::Unknown) break;
                    if (touchingOrb()) orbs.push_back(u);
                }
                if (!cut) for (auto k : plain) runEnd[k] = s;
                if (level == 1) {
                    rootFirstRing = sim::ringUses.size() > ring0 ? sim::ringUses[ring0] : INT_MAX;
                    rootReach = s;
                }
                if (tail == kSurvived || (tail < 0 && s == kSurvived)) {
                    if (found.empty() && foundDepth == 0) { found = path; foundDepth = static_cast<int>(path.size()); }
                    for (auto mk : keys) memo[mk] = {kSurvived, kSurvived, depthLeft};
                    return kSurvived;
                }
                int best = std::max(s, tail);
                std::vector<std::pair<int, int>> results; // tick, best from that follow-up

                int stop = std::min(s, mergeAt); // candidates before this (snapshots exist)
                if (depthLeft > 0 && !sim::overBudget()) {
                    struct Cand { int k; int act; int death; };
                    std::vector<Cand> cands;
                    auto add = [&](int k, int act) {
                        if (k < t0 || k >= stop) return;
                        if (act == 2 && k - 1 <= last) return;
                        for (auto& c : cands) if (c.k == k && c.act == act) return;
                        cands.push_back({k, act, 0});
                    };
                    if (!orbsOnly) {
                        int lo = last + reaction;
                        static constexpr int kOffsets[] = {1, 2, 3, 5, 7, 10, 14, 19, 25, 32, 40, 50, 62, 76, 92};
                        for (int off : kOffsets) {
                            int k = s - off;
                            if (k < lo) break;
                            add(k, held ? 0 : 1);
                        }
                        add(lo, held ? 0 : 1); // the earliest follow-up (a tap, for the first one)
                    }
                    for (int k : orbCandidates(orbs, last, stop)) {
                        bool heldThen = levels[level][k - t0].held;
                        add(k, heldThen ? 2 : 1);
                    }
                    // Plain runs first, then search the ones that live longer, best first.
                    for (auto& c : cands) {
                        if (sim::overBudget()) { cut = true; break; }
                        if (!apply(level, t0, c.k, c.act)) { c.death = -1; continue; }
                        c.death = probe(c.k, s);
                        if (level == 1) rootReach = std::max(rootReach, c.death);
                        if (c.death == kSurvived) {
                            path.push_back({c.k, c.act});
                            if (found.empty()) { found = path; foundDepth = static_cast<int>(path.size()); }
                            path.pop_back();
                            for (auto mk : keys) memo[mk] = {kSurvived, kSurvived, depthLeft};
                            return kSurvived;
                        }
                    }
                    std::sort(cands.begin(), cands.end(), [](Cand const& a, Cand const& b) { return a.death > b.death; });
                    for (auto& c : cands) {
                        if (c.death <= s) break; // doesn't help
                        if (sim::overBudget()) { cut = true; break; }
                        if (!apply(level, t0, c.k, c.act)) continue;
                        path.push_back({c.k, c.act});
                        int r = search(level + 1, c.k, c.k, depthLeft - 1);
                        path.pop_back();
                        results.push_back({c.k, r});
                        if (r == kSurvived) {
                            for (auto mk : keys) memo[mk] = {kSurvived, kSurvived, depthLeft};
                            return kSurvived;
                        }
                        best = std::max(best, r);
                    }
                }
                if (!cut) {
                    // A search from a later tick on this path only has the follow-ups after it.
                    std::sort(results.begin(), results.end());
                    int suffix = std::max(s, tail);
                    size_t j = results.size();
                    for (int i = static_cast<int>(keys.size()) - 1; i >= 0; --i) {
                        int u = t0 + i;
                        while (j > 0 && results[j - 1].first >= u) suffix = std::max(suffix, results[--j].second);
                        memo[keys[i]] = {suffix, s, depthLeft};
                    }
                }
                return best;
            }

            // Send the change (`target`) on tick d, then search follow-ups.
            Outcome evaluate(int d, bool target, int horizon, int reactionTicks, bool onlyOrbs) {
                Outcome out;
                if (!ok || d > baseEnd) { out.death = std::min(baseDeath, d - 1); return out; }
                reaction = reactionTicks;
                orbsOnly = onlyOrbs;
                end = d + horizon;
                path.clear();
                found.clear();
                foundDepth = 0;
                load(levels[0][d]);
                setButton(target);
                out.death = search(1, d, d, onlyOrbs ? kMaxOrbRepairs : kMaxRepairs);
                out.presses = foundDepth;
                out.firstRing = rootFirstRing;
                return out;
            }

            // The button schedule of the last way out found (for checking it).
            sim::Schedule foundSchedule(int d, bool startHeld, bool target, int horizon) const {
                sim::Schedule sc(d + horizon, startHeld);
                holdFrom(sc, d, target);
                for (auto [k, act] : found) {
                    if (act == 2) { if (k >= 1) sc[k - 1] = 0; holdFrom(sc, k, true); }
                    else holdFrom(sc, k, act == 1);
                }
                return sc;
            }
        };
    }

    // Debug log only: replay the way out the fast look-ahead found for tick
    // d from scratch (no snapshots). If the replay dies, snapshots disagree
    // with the real game somewhere: logged so it can be reported.
    void verifyWay(GJBaseGameLayer* gl, PlayerObject* p, bool startHeld,
                   std::unordered_map<int, sim::Schedule> const& ways, int d) {
        auto it = ways.find(d);
        if (it == ways.end()) return;
        auto soft = sim::softDeadline;
        auto hard = sim::hardDeadline;
        int steps = sim::stepsUsed;
        bool wasTimedOut = sim::timedOut;
        sim::hardDeadline = sim::Clock::now() + std::chrono::milliseconds(50);
        int r = sim::run(gl, p, startHeld, it->second);
        bool timedOut = sim::timedOut;
        sim::timedOut = wasTimedOut;
        sim::softDeadline = soft;
        sim::hardDeadline = hard;
        sim::stepsUsed = steps;
        if (r != kSurvived && !timedOut)
            log::warn("PIB: fast look-ahead mismatch: its way out after tick {} dies at tick {} when replayed. Please report this.", d, r);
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
        // The fast look-ahead keeps the hidden player for the whole decision.
        std::optional<fast::Search> fs;
        if (fastLookahead() && !other) {
            fs.emplace(gl, p, b.gdHeld, window);
            if (!fs->ok) fs.reset();
        }
        std::unordered_map<int, sim::Schedule> ways; // debug: the way out found per tick, to check
        auto measure = [&](int d, bool orbsOnly) {
            if (!fs) return salvage(ctx, d, target, horizon, reaction, orbsOnly);
            Outcome o = fs->evaluate(d, target, horizon, reaction, orbsOnly);
            if (debugLog() && o.death == kSurvived && !ways.count(d))
                ways[d] = fs->foundSchedule(d, b.gdHeld, target, horizon);
            return o;
        };

        // Outcome per candidate tick (orb presses only as follow-ups), measured as needed.
        std::vector<Outcome> res;
        int limit = window; // last usable candidate tick
        auto known = [&](int d) {
            while (d <= limit && static_cast<int>(res.size()) <= d) {
                int e = static_cast<int>(res.size());
                if (e > 0 && sim::overBudget()) { limit = e - 1; break; }
                Outcome o = measure(e, true);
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
                sav[d] = measure(d, false).death == kSurvived;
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
        bool usedFast = fs.has_value();
        fs.reset(); // done with the hidden player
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
            if (debugLog()) log::info("PIB: {} sent now (look-ahead hit the time limit; {})",
                target ? "press" : "release", fmtCost());
            return 0;
        }
        if (debugLog()) {
            std::string cost = fmtCost();
            if (usedFast) verifyWay(gl, p, b.gdHeld, ways, bestD);
            if (bestD > 0 || !clear) {
                log::info("PIB: {} sent {} tick(s) late ({}{}{}; now: {}, room {}; sent: {}, room {}, {} follow-up press(es); {}{})",
                    target ? "press" : "release", bestD,
                    clear ? "clear" : "no clear tick, best outcome", orb ? ", orb timing" : "",
                    style == Style::AnyWay ? ", any way to survive" : style == Style::NearDeath ? ", near death only" : "",
                    fmtSurv(res[0].death), room(0), fmtSurv(res[bestD].death), room(bestD),
                    res[bestD].presses, usedFast ? "fast, " : "", cost);
            } else {
                log::info("PIB: {} sent now ({}{})", target ? "press" : "release", usedFast ? "fast, " : "", cost);
            }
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

        if (fastLookahead() && !other) {
            std::unordered_map<int, sim::Schedule> ways;
            bool done = false;
            {
                fast::Search fs(gl, p, startHeld, 0);
                if (fs.ok) {
                    Outcome o = fs.evaluate(0, target, horizon, 1, false);
                    r.ok = o.death == kSurvived;
                    r.end = r.ok ? kSurvived : fs.rootReach;
                    if (r.ok && debugLog()) ways[0] = fs.foundSchedule(0, startHeld, target, horizon);
                    done = true;
                }
            }
            if (done) {
                if (debugLog()) verifyWay(gl, p, startHeld, ways, 0);
                return r;
            }
        }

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
            fast::releaseSnaps();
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
        fast::releaseSnaps();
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
        fast::releaseSnaps();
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
