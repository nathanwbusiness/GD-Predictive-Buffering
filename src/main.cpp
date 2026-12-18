// Predictive Input Buffering v2
// ---------------------------------------------------------------------------
// You stay in control. A hidden copy of your player is run ahead through the
// game's own movement and collision code, and the mod only steps in when an
// input would get you killed or was clearly early.
//
// Cube, ball, UFO, spider, swing (and every press in robot and ship):
//   A press goes through right away if you can still be saved after it (by a
//   later click at any timing, or an orb). If not, it is held until the
//   first tick where you can be. If no tick in the buffer window works, it
//   goes through as normal.
//
// Wave (presses and releases), robot and ship (releases), and releases in
// any mode while dashing:
//   For each tick in the buffer window the mod works out how long you'd
//   survive if the input landed there ("the graph").
//   - The input kills you: it waits for the tick that survives longest.
//   - A later tick gets past the spot where the input now would crash,
//     through the same opening (no block or spike between the two paths):
//     it waits for that tick. Waiting only to hit the same thing later
//     doesn't count, so in open space and straight sections you're free.
//   - Otherwise it goes through. Your route.
//
// The mod never presses or releases for you (v2.1.17 removed the rescue
// release at Nathan's request): it only moves an input you made, later.
//
// Hooks (GD 2.2091, Geode 6.1.0):
//   GJBaseGameLayer::handleButton          your jump input
//   GJBaseGameLayer::processCommands       once per tick: sends held inputs,
//                                          releases, debug graph
//   GJBaseGameLayer::collisionCheckObjects what the hidden player may touch
//   EnhancedGameObject / RingObject        the hidden player's touches don't use or
//                                          light up orbs and pads
//   PlayerObject effects                   the hidden player draws nothing
//   PlayLayer / LevelEditorLayer           the hidden player's deaths, resets
// ---------------------------------------------------------------------------

#include "sim.hpp"
#include "plog.hpp"

#include <Geode/modify/GJBaseGameLayer.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/modify/LevelEditorLayer.hpp>
#include <Geode/modify/PlayerObject.hpp>
#include <Geode/modify/EnhancedGameObject.hpp>
#include <Geode/modify/RingObject.hpp>

#include <algorithm>
#include <cmath>
#include <map>

using look::Res;
using sim::kSurvived;

namespace {
    constexpr int kGraphTag = 0x50494201;
    constexpr int kWhyTag = 0x50494202;
    constexpr int kLegendTag = 0x50494203;
    constexpr int kJumpButton = 1;    // PlayerButton::Jump
    constexpr double kTickMs = 1000.0 / 240.0;

    // Look-ahead time limits, so inputs never cause lag spikes.
    constexpr long long kDecideSoftUs = 8000, kDecideHardUs = 12000;   // per input
    // v2.1.55 (2-1 vote): cube-like presses get a bigger look-ahead budget. In
    // Slaughterhouse (log 21.55.15) 45 presses timed out and were blind-held;
    // 20 deaths came while the click was still pending.
    constexpr long long kCubeSoftUs = 16000, kCubeHardUs = 22000;
    constexpr long long kFrameUs = 4000;                                // per frame, for re-checks
    constexpr long long kDebugUs = 3000;                                // per frame, debug graph
    constexpr long long kGraphReachUs = 10000;                          // debug graph, wave way-on search (every ~6 frames)

    // ---- settings ------------------------------------------------------------
    template <class T> T setting(char const* key) { return Mod::get()->getSettingValue<T>(key); }
    bool enabled()    { return setting<bool>("enabled"); }
    bool debugGraph() { return setting<bool>("debug-graph"); }
    bool verboseLog() { return setting<bool>("verbose-log"); }
    bool movingHazards() { return setting<bool>("moving-hazards"); }
    bool spamRules() { return setting<bool>("spam-rules"); }

    // The buffer window is set in physics ticks (GD's fixed 240 per second
    // steps), so it covers the same time on every PC: 1 tick to half a second.
    constexpr int kMaxWindowTicks = 120;
    int windowTicks(int raw) { return std::clamp(raw, 1, kMaxWindowTicks); }
    int windowTicks() { return windowTicks(static_cast<int>(setting<int64_t>("buffer-window"))); }
    std::string windowText(int raw) {
        int t = windowTicks(raw);
        return fmt::format("{} {} = {:.1f} ms", t, t == 1 ? "tick" : "ticks", t * kTickMs);
    }

    // ---- per-player input state ----------------------------------------------
    struct Buf {
        bool realHeld = false;   // your real button
        bool gdHeld = false;     // what the game has been told
        bool pending = false;    // an input is waiting for its tick
        bool target = false;     // what it will set the button to
        int wait = 0;            // fixed tick: ticks until it's sent
        bool recheck = false;    // cube rule: re-checked every tick instead
        int left = 0;            // recheck: ticks left in the window
        int leftStart = 0;       // recheck: window at the start (v2.1.54: for logging how long it was held)
        bool cubeRule = false;   // the pending input uses the cube rule
        bool rescued = false;    // the mod let go for you while you still hold
        int holdOkUntil = 0;     // rescue check: holding is known safe until this tick
        bool changedThisTick = false;
    };

    Buf g_buf[2];
    GJBaseGameLayer* g_layer = nullptr;
    int g_tick = 0;
    bool g_injecting = false;
    int g_inputSerial = 0;       // bumped whenever the game's button changes

    // Debug graph colors already worked out, by absolute tick. They stay
    // valid while you follow the predicted path with the button unchanged,
    // so each frame only checks the ticks it hasn't colored yet.
    struct GraphCache {
        GJBaseGameLayer* layer = nullptr;
        int serial = -1;
        std::unordered_map<int, ccColor4F> color;
        std::unordered_map<int, CCPoint> pos;
        std::unordered_map<int, int> room;       // green ticks: how long the input there lasts on its own
        std::unordered_set<int> blueChecked;
        std::unordered_set<int> green;
        std::unordered_map<int, Res> reach;      // wave: is there a way on from a click there (0.4 s past the window)
        int reachTick = -1000;
    };
    GraphCache g_graph;

    // Debug log self-check: the hidden player's path for "you change
    // nothing", compared tick by tick with what really happens to you.
    // Three guesses at how the game applies your input, checked side by side:
    // 0 = as the look-ahead does it now, 1 = the change lands one tick later,
    // 2 = starting held without pressing the button again.
    constexpr int kVariants = 3;
    struct Prediction {
        GJBaseGameLayer* layer = nullptr;
        int serial = -1;
        int start = 0;
        std::vector<CCPoint> pos[kVariants];
        int firstOff[kVariants] = {};
        int death = INT_MAX;
        std::string killer;
        bool reported = false;
        bool done = false;
    };
    // Tallies for the debug log.
    struct Stats {
        int predictions = 0;
        int matched[kVariants] = {};      // stayed within 1 unit for 10+ ticks
        int offAt1[kVariants] = {};       // off by the first tick
        std::map<std::string, int> steps; // player updates per processCommands, and dt
        int interp = 0, interpChecks = 0; // node position != physics position
        int falseDeaths = 0;              // hidden player crashed, you lived
        int lastLog = 0;
    };
    Stats g_stats;
    int g_realDeathLogs = 0;
    int g_updatesSinceCmd = 0;
    float g_lastDt = 0.f;
    int g_resetTick = -1000;
    Prediction g_pred;

    // v2.1.2 debug log: how the game applies one of your inputs, tick by tick
    // (Click Between Steps can apply it partway through a tick).
    struct InputLog {
        bool active = false;
        bool press = false;
        bool fromTick = false;     // sent while a tick ran (a held input), not between frames
        int sentTick = 0, sentStep = 0;
        bool queued = false;
        int qStep = 0;
        double qTs = 0, layerTs = 0;
        bool between = false;
        int appliedTick = -1, appliedStep = 0;
        bool appliedInTick = false, appliedBetween = false;
        CCPoint appliedPos;
        std::vector<CCPoint> real; // physics position after 0, 1, 2... ticks
        std::vector<std::string> upd;
        std::vector<CCPoint> hid;
    };
    InputLog g_in;
    int g_inLogged = 0;
    bool g_inOrigCmd = false;  // inside the game's own processCommands
    bool g_inOurCmd = false;   // inside the mod's part of processCommands
    std::string g_curUpd;      // player updates during the current tick
    GJBaseGameLayer* g_settingsLogged = nullptr;
    long long g_frameUsedUs = 0; // re-check look-ahead spent this frame
    std::string g_lastWhy;       // debug: the last decision

    void clearState() {
        ++g_inputSerial; // the debug graph starts over
        for (auto& b : g_buf) {
            b.pending = false; b.recheck = false; b.rescued = false;
            b.changedThisTick = false; b.holdOkUntil = 0;
        }
    }

    bool cubeLike(PlayerObject* p) { return !p->m_isShip && !p->m_isDart && !p->m_isRobot; }

    // How far ahead counts as "you survive". Wave needs constant corrections,
    // so it only looks a short way ahead; a cube jump needs the whole jump
    // and landing.
    int horizonFor(PlayerObject* p) {
        if (p->m_isDart) return 144;  // 0.6 s
        if (p->m_isShip) return 96;   // 0.4 s
        return 120;                   // 0.5 s
    }

    // A press that lands on a dash orb (it then needs release timing too).
    bool onDashOrb(PlayerObject* p) {
        auto* arr = p->m_touchingRings;
        if (!arr) return false;
        for (unsigned i = 0; i < arr->count(); ++i) {
            auto* o = typeinfo_cast<GameObject*>(arr->objectAtIndex(i));
            if (!o) continue;
            if (o->m_objectType == GameObjectType::DashRing || o->m_objectType == GameObjectType::GravityDashRing)
                return true;
        }
        return false;
    }

    // Releases matter (wave timing and rescue): wave, robot, ship, and any
    // mode while dashing.
    // Debug log: the orbs you're touching, by color.
    std::string orbsTouching(PlayerObject* p) {
        std::string out;
        auto* arr = p->m_touchingRings;
        if (!arr) return out;
        for (unsigned i = 0; i < arr->count(); ++i) {
            auto* o = typeinfo_cast<GameObject*>(arr->objectAtIndex(i));
            if (!o) continue;
            char const* n = "orb";
            switch (o->m_objectType) {
                case GameObjectType::YellowJumpRing: n = "yellow orb"; break;
                case GameObjectType::PinkJumpRing: n = "pink orb"; break;
                case GameObjectType::GravityRing: n = "blue orb"; break;
                case GameObjectType::GreenRing: n = "green orb"; break;
                case GameObjectType::DropRing: n = "black orb"; break;
                case GameObjectType::RedJumpRing: n = "red orb"; break;
                case GameObjectType::DashRing: n = "dash orb"; break;
                case GameObjectType::GravityDashRing: n = "pink dash orb"; break;
                case GameObjectType::SpiderOrb: n = "spider orb"; break;
                case GameObjectType::CustomRing: n = "custom orb"; break;
                case GameObjectType::TeleportOrb: n = "teleport orb"; break;
                default: break;
            }
            if (!out.empty()) out += " + ";
            out += fmt::format("{} (id {}, at {:.0f},{:.0f})", n, o->m_objectID, o->getPositionX(), o->getPositionY());
        }
        return out;
    }

    bool releaseMatters(PlayerObject* p) { return !cubeLike(p) || p->m_isDashing; }

    // Debug log: what killed the hidden player on its last traced run.
    std::string deathInfo() {
        if (!sim::killer) {
            if (!*sim::deathHow) return "";
            return fmt::format(" (hidden player: {} at {:.0f},{:.0f})", sim::deathHow, sim::deathPos.x, sim::deathPos.y);
        }
        auto* o = sim::killer;
        std::string how = *sim::deathHow ? sim::deathHow
            : o->m_objectType == GameObjectType::Solid ? "wall or block side" : "spike or hazard";
        return fmt::format(" (hidden player hit object {} type {}, {}, groups {}, at {:.0f},{:.0f}; it was at {:.0f},{:.0f})",
            o->m_objectID, static_cast<int>(o->m_objectType), how, static_cast<int>(o->m_groupCount), o->getPositionX(), o->getPositionY(),
            sim::deathPos.x, sim::deathPos.y);
    }
    char const* modeName(PlayerObject* p) {
        if (p->m_isShip) return "ship";
        if (p->m_isBird) return "UFO";
        if (p->m_isBall) return "ball";
        if (p->m_isDart) return "wave";
        if (p->m_isRobot) return "robot";
        if (p->m_isSpider) return "spider";
        if (p->m_isSwing) return "swing";
        return "cube";
    }

    // Same text on both sides of an equal sign, repeats written as "x7": a
    // log line that said the same thing 7 times now says it once.
    std::string rle(std::vector<std::string> const& v) {
        std::string r;
        for (size_t i = 0; i < v.size();) {
            size_t j = i;
            while (j < v.size() && v[j] == v[i]) ++j;
            r += ' ' + v[i];
            if (j - i > 1) r += fmt::format("x{}", j - i);
            i = j;
        }
        return r;
    }

    // v2.1.42 (Nathan: "classify my deaths as my fault or the mod's"): the
    // last wave decision is kept so a real death can be sorted at once.
    std::string g_decNote;
    int g_decTick = -1, g_decSerial = 0;
    std::vector<int> g_decRooms;
    std::string g_decReach;
    struct Verdicts { int yours = 0, held = 0, mod = 0, unknown = 0, beyond = 0; } g_verdicts;

    // At a real death: what the hidden player predicted at your last input,
    // and where its path first left yours. Same death tick = the simulation
    // was right and the click's later path (e.g. a release) wasn't foreseen.
    std::string predNote(GJBaseGameLayer* layer) {
        auto& pr = g_pred;
        if (pr.layer != layer || pr.serial != g_inputSerial) return " [no prediction from your last input]";
        int rel = g_tick - pr.start;
        std::string d = pr.death == INT_MAX ? "no crash within the predicted stretch" : fmt::format("crash predicted {} ticks after it", pr.death);
        std::string off = pr.firstOff[0] < 0 ? "path matched until the end" : pr.firstOff[0] >= 1000 ? "path matched all the way" :
            fmt::format("path left yours {} ticks after it", pr.firstOff[0]);
        return fmt::format(" [your last input was {} ticks ago; {}; {}]", rel, d, off);
    }

    // YOURS: the mod sent your click as it was and nothing in the window did
    // better, or no decision came before the death. HELD: the mod delayed
    // the click to the best tick it found; the death came after. MOD: the
    // mod held to a tick that wasn't the best one, or sent now when a tick
    // that survives everything (or lasts 16+ ticks longer) existed.
    std::string verdictNow() {
        auto& v = g_verdicts;
        std::string r;
        auto const& n = g_decNote;
        if (n.empty()) { ++v.yours; r = "YOURS (no mod decision before this death)"; }
        else {
            auto& R = g_decRooms;
            auto h = n.find(" held ");
            int hold = h != std::string::npos && h + 6 < n.size() && n[h + 6] >= '0' && n[h + 6] <= '9' ? std::atoi(n.c_str() + h + 6) : -1;
            int best = 0;
            for (size_t i = 0; i < R.size(); ++i)
                if (g_decReach.empty() || i >= g_decReach.size() || g_decReach[i] == 'Y' || i == 0) best = std::max(best, R[i]);
            if (n.find("rhythm stays yours") != std::string::npos) {
                // v2.1.56: the rhythm veto sent your click as pressed on purpose
                // (it lasts past your usual next click). Not the mod's choice.
                ++v.yours; r = "YOURS (rhythm veto kept your click; it lasts past your usual gap)";
            } else if (hold >= 0 && hold < static_cast<int>(R.size()) && static_cast<int>(g_decReach.size()) > hold &&
                       g_decReach[hold] == 'Y' && g_decReach[0] != 'Y') {
                // v2.1.56: every way from now on dies; the hold went to the first tick with a way through
                // (21.41.29 'wave test 1': held 9 to room 1, labelled MOD because room 8 existed at +0).
                ++v.held; r = fmt::format("HELD (held {} ticks: dead end now, a way through from that tick; the death came after)", hold);
            } else if (hold >= 0 && hold < static_cast<int>(R.size())) {
                int rr = R[hold];
                if (rr == INT_MAX && g_inputSerial - g_decSerial > 2) { ++v.yours; r = fmt::format("YOURS (held to a safe tick, but you clicked {} more times before dying)", g_inputSerial - g_decSerial); }
                else if (rr == INT_MAX) { ++v.mod; r = "MOD? (held to a tick the simulation said survives everything)"; }
                else if (best != INT_MAX && best > rr + 2) { ++v.mod; r = fmt::format("MOD (held to room {}, a tick with room {} existed)", rr, best); }
                else { ++v.held; r = fmt::format("HELD (held {} ticks to the best tick, room {}; the death came after)", hold, rr); }
            } else if (hold >= 0) { ++v.held; r = fmt::format("HELD ({} ticks)", hold); }
            else if (!R.empty()) {
                int r0 = R[0];
                if (best == INT_MAX && r0 != INT_MAX) { ++v.mod; r = fmt::format("MOD (sent now, room {}, but a tick surviving everything existed)", r0); }
                else if (best >= 20 && best >= r0 + 16 && r0 != INT_MAX) { ++v.mod; r = fmt::format("MOD? (sent now, room {}, a tick with room {} existed)", r0, best); }
                else { ++v.yours; r = fmt::format("YOURS (nothing in the window beat room {}; best {})", r0, best == INT_MAX ? 999 : best); }
            } else if (n.find("whole look-ahead") != std::string::npos || n.find("saved from it") != std::string::npos) {
                // The mod said this click survives the whole look-ahead (120
                // ticks). A death inside that stretch = the simulation was
                // wrong; a death after it = the look-ahead was too short.
                int dt = g_tick - g_decTick;
                int later = g_inputSerial - g_decSerial; // button changes since (the decided click itself counts 1-2)
                if (later > 2 || (later > 1 && dt > 12)) { ++v.yours; r = fmt::format("YOURS (judged safe, but you clicked {} more times before dying {} ticks after it)", later, dt); }
                else if (dt > look::kHorizon) { ++v.beyond; r = fmt::format("BEYOND-LOOK-AHEAD (the click was judged safe for {} ticks, you died {} ticks after it; {} button changes since)", look::kHorizon, dt, later); }
                else { ++v.mod; r = fmt::format("MOD? (judged safe for {} ticks, no later click of yours, died {} ticks after it)", look::kHorizon, dt); }
            } else if (n.find("no tick") != std::string::npos || n.find("window ended") != std::string::npos) {
                ++v.yours; r = "YOURS (the mod found no tick in the window that survives)";
            } else if (n.find("best") != std::string::npos && n.find("at +0)") != std::string::npos) {
                ++v.yours; r = "YOURS (best tick was now)";
            } else if (n.find("you can be saved now, after holding") != std::string::npos) {
                ++v.held; r = "HELD (a blind hold ended on a tick the look-ahead accepted; the death came after)";
            } else if (n.find("sent now") != std::string::npos || n.find("window ended") != std::string::npos) {
                // v2.1.57: cube/ship/ball notes carry no room data; "sent now" = your click as pressed.
                ++v.yours; r = "YOURS (the mod sent your click as pressed)";
            } else { ++v.unknown; r = "UNKNOWN (no room data; turn Verbose Log on)"; }
        }
        g_decNote.clear(); g_decRooms.clear(); g_decReach.clear();
        return r;
    }

    void note(std::string why) {
        // v2.1.53: holds and orb decisions are always logged, so a log from a
        // normal run (Debug Graph off) can still explain them. v2.1.54: the
        // decision is also always remembered, so death verdicts work with
        // Debug Graph off (117 of ~530 deaths were UNKNOWN for that reason).
        if (debugGraph() || why.find("held") != std::string::npos || why.find("orb") != std::string::npos)
            plog::info("PIB: {}", why);
        g_decNote = why; g_decTick = g_tick; g_decSerial = g_inputSerial; g_decRooms.clear(); g_decReach.clear();
        g_lastWhy = std::move(why);
    }

    // Always-on, tiny summary of how the mod behaves in real play (logged
    // every ~10 s of play while inputs happen), so one playtest's log shows
    // how often decisions were held, and how often the look-ahead ran out of
    // time and the mod had to fall back to your own timing.
    struct Tally {
        int decisions = 0, sentNow = 0, held = 0, outOfTime = 0;
        long long heldTicks = 0, totalUs = 0, maxUs = 0;
        int recheckSkipped = 0, recheckUnknown = 0, rescues = 0;
        long long stepsTotal = 0, stepsMax = 0;
        // "No way out" verdicts that were sent through, checked against what
        // really happened: did you live through the whole look-ahead?
        int doomed = 0, doomedSurvived = 0, doomedDied = 0, doomedFar = 0;
        int oneGoHeld = 0, dashHeld = 0;
        int reachHeld = 0, reachDoomed = 0, reachUnsure = 0;
        int spamDecisions = 0, spamWouldHold = 0;
        int slackHeld = 0, slackSent = 0, slackUnsure = 0, slackFar = 0;
        int dpOverrides = 0, dpUnsure = 0, dpExactNo = 0; // wave: exact search vs the quick one
        std::map<std::string, int> byMode;
        int lastLogTick = 0;
    };
    Tally g_tally;
    // A "no way out" verdict being checked: alive until this tick = false alarm.
    int g_doomUntil = -1;
    GJBaseGameLayer* g_doomLayer = nullptr;

    void flushTally(bool force) {
        auto& t = g_tally;
        if (t.decisions == 0 && t.rescues == 0) return;
        if (!force && g_tick - t.lastLogTick < 2400) return;
        std::string modes;
        for (auto const& [m, n] : t.byMode) modes += fmt::format(" {}={}", m, n);
        plog::info("PIB summary: {} inputs decided (sent as you pressed {}, held {} by {:.1f} ticks on average, "
            "look-ahead ran out of time on {}); decision time avg {} us, max {} us; held re-checks skipped for "
            "lack of time {}, unanswered {}; rescue releases {}; look-ahead steps avg {} max {}; "
            "judged 'no way out' {} (of which far away and ignored {}), then you survived {}, died {}; "
            "exact search: said no way out {}, found a way where the quick one said none {}, unsure {}; "
            "wave dead-end check: held {}, no way found {}, unsure {}; wave one-go held {}; dash releases held {}; wave slack: held {}, sent as pressed {}, unsure {}, crash too far {}; by mode:{}",
            t.decisions, t.sentNow, t.held, t.held ? double(t.heldTicks) / t.held : 0.0, t.outOfTime,
            t.decisions ? t.totalUs / t.decisions : 0, t.maxUs, t.recheckSkipped, t.recheckUnknown,
            t.rescues, t.decisions ? t.stepsTotal / t.decisions : 0, t.stepsMax, t.doomed, t.doomedFar,
            t.doomedSurvived, t.doomedDied, t.dpExactNo, t.dpOverrides, t.dpUnsure,
            t.reachHeld, t.reachDoomed, t.reachUnsure, t.oneGoHeld, t.dashHeld, t.slackHeld, t.slackSent, t.slackUnsure, t.slackFar, modes);
        // v2.1.30: where the look-ahead's time went (cycle counters, scaled
        // to real time against the wall clock over the same stretch).
        // v2.1.41: the speed lines were 30% of the bytes (one set per death);
        // counters keep adding up and print at most once per 30 s of play.
        static int lastProfTick = -100000;
        if (g_tick - lastProfTick >= 7200 || g_tick < lastProfTick) {
            lastProfTick = g_tick;
            static auto wall0 = sim::Clock::now();
            static unsigned long long cyc0 = prof::rd();
            static bool first = true;
            if (first) { first = false; prof::reset(); wall0 = sim::Clock::now(); cyc0 = prof::rd(); }
            double wallNs = std::chrono::duration<double, std::nano>(sim::Clock::now() - wall0).count();
            double perCyc = (prof::rd() - cyc0) > 0 ? wallNs / double(prof::rd() - cyc0) : 0.0;
            std::string pr;
            double sumUs = 0;
            for (int i = 0; i < prof::kCats; ++i) {
                double us = prof::cyc[i] * perCyc / 1000.0;
                if (i < 5) sumUs += us;
                pr += fmt::format(" {}={:.0f}us/{}={:.0f}ns;", prof::names[i], us, prof::cnt[i],
                    prof::cnt[i] ? prof::cyc[i] * perCyc / prof::cnt[i] : 0.0);
            }
            plog::info("PIB profile (all look-ahead incl. debug graph and re-checks; input decisions alone took {} us):{} total counted {:.0f} us",
                t.totalUs, pr, sumUs);
            std::string ph;
            unsigned long long all = 0;
            for (auto v : prof::phaseSteps) all += v;
            for (int i = 0; i < prof::kPhases; ++i)
                if (prof::phaseSteps[i]) ph += fmt::format(" {} {} ({:.0f}%);", prof::phaseNames[i], prof::phaseSteps[i], all ? 100.0 * prof::phaseSteps[i] / all : 0.0);
            plog::info("PIB steps by phase, input decisions only ({} in all):{}", all, ph);
            plog::info("PIB log cost: {}", plog::takeStats());
            plog::info("PIB rhythm veto: {} decisions with a known rhythm, {} left alone because the click lasts until your next one; ", t.spamDecisions, t.spamWouldHold);
            plog::info("PIB death verdicts so far: yours {}, held {}, mod {}, beyond look-ahead {}, unknown {}", g_verdicts.yours, g_verdicts.held, g_verdicts.mod, g_verdicts.beyond, g_verdicts.unknown);
            prof::reset();
        }
        t = Tally{};
        t.lastLogTick = g_tick;
    }
}

namespace {
    // ---- wave rule ----------------------------------------------------------------
    // Nathan's tight-gap rule (v2.1.11). An input that survives on its own
    // through the look-ahead goes through. One that survives only with more
    // inputs soon after (dark green) is held when there's a later run of
    // ticks where one input alone gets past the spot it would crash at, and
    // either that run is tight (8 ticks or fewer) or the input now would
    // crash within 8 ticks. Then it goes on the first tick of that run
    // (blue on the Debug Graph). Otherwise your timing wins.
    constexpr int kTightGap = 8;
    constexpr int kAlmostWall = 8;
    // v2.1.16 (Nathan: wave "takes over for you" in open space). The look-ahead
    // can only prove "no way out" when the crash is close; far away it
    // misses timings, and the Dec 15 log shows holds of 50-116 ticks from
    // verdicts like that. So: a wave input is never moved by more than
    // kWaveMaxHold ticks, and a "no way out" farther than kTrustedDoom ticks
    // is not acted on (your timing wins).
    constexpr int kWaveMaxHold = 12;
    constexpr int kTrustedDoom = 28;
    constexpr int kLongHold = 20;      // one-go rule: a single held input must last this many ticks
    constexpr int kLongGain = 16;      // ... and this many more than your own timing
    constexpr int kOneGoNear = 48;     // one-go rule: your input crashes within this many ticks
    constexpr int kSlackH = 24;        // wave slack search: ticks after the window
    constexpr size_t kSlackCap = 96;   // wave slack search: different paths kept per tick
    constexpr long long kWaveSoftUs = 20000, kWaveHardUs = 30000; // wave look-ahead time limits
    constexpr int kDpHorizon = 30;   // exact search: ticks to live after the input
    constexpr size_t kDpCap = 16;
    constexpr int kReachH = 96;       // reach search: ticks to stay alive after the window (0.4 s)
    constexpr size_t kReachCap = 48;  // reach search: different paths kept per tick    // exact search: different paths kept per tick

    struct OneGo { int first = -1; int width = 0; bool tight = false; };

    // The first run of ticks after d (up to `last` for its first tick) where
    // an input alone gets past the spot where an input on d crashes.
    // roomAt(t) returns how long an input on t lasts on its own (kSurvived,
    // or < 0 when unknown).
    template <class F>
    OneGo findOneGo(int d, int roomD, int last, int scanEnd, F&& roomAt) {
        OneGo g;
        int endD = d + roomD;
        for (int t = d + 1; t <= scanEnd; ++t) {
            int r = roomAt(t);
            if (r < 0) break;
            bool past = r == kSurvived || t + r > endD + (t - d) + 1;
            if (past) {
                if (g.first < 0) {
                    if (t > last) break;
                    g.first = t;
                }
                if (++g.width > kTightGap) return g; // wide: not tight
            } else if (g.first >= 0) {
                g.tight = true; // the run ended within kTightGap ticks
                return g;
            }
        }
        return g; // ran out of look-ahead: width unknown, not tight
    }

    // Nathan's pointless-click test (v2.1.12): click on tick d, hold until
    // the tick before it would hit something, then let go. Does that end up
    // on the same path (same height, same direction, within 0.25 s) as never
    // clicking? Then the click does nothing useful there. `plain` is the path
    // with no input, position before each tick.
    bool pointlessClick(look::Engine& e, int d, bool target, std::vector<CCPoint> const& plain) {
        constexpr int kMeetTicks = 60;
        constexpr float kMeetY = 10.f;
        int room = e.room(d, target);
        if (room < 2 || room == kSurvived) return false; // dies at once, or never meets an obstacle
        int rel = d + room - 1;
        int len = rel + kMeetTicks + 2;
        std::vector<std::pair<int, int>> acts{{rel, 0}};
        auto path = e.follow(d, target, acts, len);
        int n = static_cast<int>(std::min(path.size(), plain.size()));
        if (n < rel + 3) return false; // one of the two paths crashes first
        for (int u = rel + 1; u + 1 < n; ++u) {
            if (std::abs(path[u].y - plain[u].y) > kMeetY) continue;
            float da = path[u + 1].y - path[u].y, db = plain[u + 1].y - plain[u].y;
            bool sameWay = (da > 0.01f && db > 0.01f) || (da < -0.01f && db < -0.01f) ||
                (std::abs(da) <= 0.01f && std::abs(db) <= 0.01f);
            if (sameWay) return true;
        }
        return false;
    }

}

// v2.1.59 (Nathan: a hazard moves out of the way after an orb click). Log-only:
// with Verbose Log on, hazards that belong to a group (so a trigger can move
// them) are watched, and every move is logged. This shows what moves, when and
// where, before any rule is built on it.
namespace {
    struct Mover { GameObject* o; float x, y, sx, sy; int logs; bool everMoved = false; };
    std::vector<Mover> g_movers;
    GJBaseGameLayer* g_moversLayer = nullptr;
    int g_moversCount = -1, g_moverLogs = 0, g_swingLogs = 0;

    // v2.1.63 (Nathan: the saw above the yellow orb swings, so the frozen
    // look-ahead showed red where a later click lives). Hazards like it move
    // as a function of YOUR x (log 15.16.06: 1734 at 18 passes of x 3446-3585
    // differed by 0.03 units at the same player x). So each real tick we record
    // where such a hazard is for the player's current x; in the look-ahead the
    // hidden player is tested against the hazard where it was at the hidden
    // player's x. A hazard whose recording ever disagrees with itself is dropped.
    struct Track {
        GameObject* o = nullptr;
        std::map<int, std::pair<float, float>> at;  // floor(player x) -> hazard x,y
        int lo = 0, hi = 0, conflicts = 0;
        bool bad = false;
    };
    std::vector<Track> g_tracks;
    int g_trackOverrides = 0;

    Track* trackFor(GameObject* o) {
        for (auto& t : g_tracks) if (t.o == o) return &t;
        if (g_tracks.size() >= 48) return nullptr;
        g_tracks.emplace_back();
        g_tracks.back().o = o;
        return &g_tracks.back();
    }

    bool predicted(Track const& t, float hx, float& ox, float& oy) {
        if (t.bad || t.at.empty() || hx < t.lo || hx > t.hi + 1) return false;
        int k = static_cast<int>(std::floor(hx));
        auto a = t.at.find(k);
        if (a == t.at.end()) return false;
        float f = hx - static_cast<float>(k);
        auto b = t.at.find(k + 1);
        if (b != t.at.end() && f > 0.f) {
            ox = a->second.first + (b->second.first - a->second.first) * f;
            oy = a->second.second + (b->second.second - a->second.second) * f;
        } else { ox = a->second.first; oy = a->second.second; }
        return true;
    }
}

class $modify(PIBGameLayer, GJBaseGameLayer) {
    PlayerObject* playerFor(int idx) { return idx == 0 ? m_player1 : m_player2; }

    void trackMovers() {
        bool verbose = verboseLog();
        if ((!verbose && !movingHazards()) || !m_objects || static_cast<GJBaseGameLayer*>(PlayLayer::get()) != this) return;
        if (g_moversLayer != this || g_moversCount != static_cast<int>(m_objects->count())) {
            g_movers.clear(); g_tracks.clear();
            g_moversLayer = this;
            g_moversCount = static_cast<int>(m_objects->count());
            g_moverLogs = 0; g_swingLogs = 0;
            int haz = 0;
            for (auto* o : CCArrayExt<GameObject*>(m_objects)) {
                if (!o) continue;
                if (o->m_objectType != GameObjectType::Hazard && o->m_objectType != GameObjectType::AnimatedHazard) continue;
                ++haz;
                if (o->m_groupCount > 0 && o->m_groups) g_movers.push_back({o, o->getPositionX(), o->getPositionY(), o->getPositionX(), o->getPositionY(), 0});
            }
            std::sort(g_movers.begin(), g_movers.end(), [](Mover const& a, Mover const& b) { return a.sx < b.sx; });
            if (verbose) plog::info("PIB hazards: {} in the level, {} belong to a group (a trigger may move them)", haz, g_movers.size());
            return;
        }
        if (g_movers.empty() || !m_player1) return;
        float px = m_player1->getPositionX();
        float py = m_player1->getPositionY();
        // Record where moving hazards near you are for this x (every tick).
        if (movingHazards() && !m_player1->m_isDead) {
            auto first = std::lower_bound(g_movers.begin(), g_movers.end(), px - 900.f, [](Mover const& m, float v) { return m.sx < v; });
            for (auto it = first; it != g_movers.end() && it->sx <= px + 900.f; ++it) {
                auto pos = it->o->getPosition();
                if (std::fabs(pos.x - it->sx) + std::fabs(pos.y - it->sy) > 8.f) it->everMoved = true;
                if (!it->everMoved || std::fabs(pos.x - px) + std::fabs(pos.y - py) > 150.f) continue;
                auto* t = trackFor(it->o);
                if (!t || t->bad) continue;
                int k = static_cast<int>(std::floor(px));
                auto f = t->at.find(k);
                if (f == t->at.end()) {
                    t->at[k] = {pos.x, pos.y};
                    if (t->at.size() == 1) t->lo = t->hi = k; else { t->lo = std::min(t->lo, k); t->hi = std::max(t->hi, k); }
                } else if (std::fabs(f->second.first - pos.x) + std::fabs(f->second.second - pos.y) > 0.8f) {
                    if (++t->conflicts >= 3) {
                        t->bad = true;
                        if (verbose) plog::info("PIB moving hazard {} is not the same on every pass; not predicted", it->o->m_objectID);
                    }
                }
            }
        }
        if (!verbose) return;
        // v2.1.61 (log-only): every tick, the 3 closest grouped hazards that have ever
        // moved 8+ units and are within 150 units of you.
        if (g_swingLogs < 6000) {
            struct Near { float d; GameObject* o; float x, y; };
            Near best[3]; int nb = 0;
            for (auto& m : g_movers) {
                if (!m.everMoved) continue;
                auto pos = m.o->getPosition();
                float d = std::fabs(pos.x - px) + std::fabs(pos.y - py);
                if (d > 150.f) continue;
                Near n{d, m.o, pos.x, pos.y};
                int i = nb < 3 ? nb++ : 3;
                if (i == 3) { if (d >= best[2].d) continue; i = 2; }
                best[i] = n;
                while (i > 0 && best[i].d < best[i - 1].d) { std::swap(best[i], best[i - 1]); --i; }
            }
            if (nb > 0) {
                ++g_swingLogs;
                std::string line;
                for (int i = 0; i < nb; ++i)
                    line += fmt::format(" {}:{:.1f},{:.1f},r{:.1f}", best[i].o->m_objectID, best[i].x, best[i].y, best[i].o->getRotation());
                plog::info("PIB swing t{} px{:.0f},{:.0f}{}", g_tick, px, py, line);
            }
        }
        if ((g_tick & 3) != 0) return;
        for (auto& m : g_movers) {
            auto pos = m.o->getPosition();
            // v2.1.60: the first log (23.37.13) filled its 600 lines with 0.5-3 unit
            // decorative bobbing at the start of the level. Now only moves that took
            // the hazard 6+ units from where it started, at most 8 lines per hazard.
            if (std::fabs(pos.x - m.x) + std::fabs(pos.y - m.y) <= 1.5f) continue;
            if (std::fabs(pos.x - m.sx) + std::fabs(pos.y - m.sy) > 6.f && m.logs < 8 &&
                std::fabs(pos.x - px) < 700.f && g_moverLogs < 600) {
                ++g_moverLogs; ++m.logs;
                plog::info("PIB moved: hazard {} (group {}) from {:.1f},{:.1f} to {:.1f},{:.1f} (started at {:.1f},{:.1f}) at tick {}; you are at x {:.0f}",
                    m.o->m_objectID, m.o->m_groups ? static_cast<int>((*m.o->m_groups)[0]) : -1, m.x, m.y, pos.x, pos.y, m.sx, m.sy, g_tick, px);
            }
            m.x = pos.x; m.y = pos.y;
        }
    }

    // In dual mode without 2-player, one button moves both players. The mod
    // stays out of that case.
    bool sharedDual() {
        return m_gameState.m_isDualMode && !(m_levelSettings && m_levelSettings->m_twoPlayerMode);
    }

    bool applies(PlayerObject* p) {
        // Right after a (re)spawn the game ignores what you're touching for a
        // moment; the look-ahead would think you die on the spot.
        return enabled() && p && !p->m_isDead && !p->m_isPlatformer && !sharedDual() &&
            g_tick - g_resetTick >= 10;
    }

    void setGame(bool down, int idx) {
        bool watch = idx == 0 && debugGraph() && applies(m_player1) && g_inLogged < 600;
        if (watch) {
            if (g_in.active) flushInput();
            g_in = InputLog{};
            g_in.active = true;
            g_in.press = down;
            g_in.fromTick = g_inOurCmd;
            g_in.sentTick = g_tick;
            g_in.sentStep = m_currentStep;
            g_in.real.push_back(m_player1->getPosition());
        }
        size_t before = m_queuedButtons.size();
        g_injecting = true;
        GJBaseGameLayer::handleButton(down, kJumpButton, idx == 0);
        g_injecting = false;
        if (watch) {
            if (m_queuedButtons.size() > before) {
                auto const& c = m_queuedButtons.back();
                g_in.queued = true;
                g_in.qStep = c.m_step;
                g_in.qTs = c.m_timestamp;
            }
            g_in.layerTs = m_timestamp;
            g_in.between = m_isBetweenSteps;
        }
        g_buf[idx].gdHeld = down;
        ++g_inputSerial;
    }

    void syncLayer() {
        if (g_layer != this) {
            for (auto& b : g_buf) b = Buf{};
            look::releaseSnaps();
            sim::destroy();
            g_layer = this;
        }
    }

    void send(int idx, bool target) {
        auto& b = g_buf[idx];
        b.pending = false;
        b.recheck = false;
        b.holdOkUntil = 0;
        setGame(target, idx);
        b.changedThisTick = true;
    }

    void hold(int idx, bool target, int d, bool cubeRule) {
        auto& b = g_buf[idx];
        b.pending = true;
        b.recheck = false;
        b.target = target;
        b.wait = d;
        b.left = windowTicks();
        b.cubeRule = cubeRule;
    }

    void startRecheck(int idx, bool target, int left) {
        auto& b = g_buf[idx];
        b.pending = true;
        b.recheck = true;
        b.target = target;
        b.left = left;
        b.leftStart = left;
        b.cubeRule = true;
    }

    // ---- your input ------------------------------------------------------------
    void handleButton(bool down, int button, bool isPlayer1) {
        if (g_injecting || button != kJumpButton) {
            return GJBaseGameLayer::handleButton(down, button, isPlayer1);
        }
        syncLayer();

        int idx = (isPlayer1 || !m_gameState.m_isDualMode) ? 0 : 1;
        auto& b = g_buf[idx];
        auto* p = playerFor(idx);
        b.realHeld = down;

        if (!applies(p)) {
            b.pending = false;
            b.rescued = false;
            if (down != b.gdHeld) setGame(down, idx);
            return;
        }
        if (b.rescued) {
            // The mod already let go for you; your own release just catches up.
            if (!down) b.rescued = false;
            return;
        }
        if (b.pending) {
            if (b.target == down) return; // already on its way
            if (b.target && !down) {
                // A tap while the press waits: the press still lands on its
                // tick, then the release is timed. Under the cube rule the
                // press is re-checked as a tap from now on.
                if (b.cubeRule && !b.recheck) startRecheck(idx, true, std::max(1, b.left));
                return;
            }
            // Pressed again while a release waits: the game still sees it held.
            b.pending = false;
            b.recheck = false;
            return;
        }
        if (down == b.gdHeld) return;
        if (b.changedThisTick) return; // decided next tick, so a press lasts at least one tick
        decide(idx, p, down);
    }

    void decide(int idx, PlayerObject* p, bool target) {
        auto started = sim::Clock::now();
        sim::timedOut = false;
        sim::steps = 0;
        prof::inDecision = true;
        decideInner(idx, p, target);
        prof::inDecision = false;
        auto& t = g_tally;
        auto us = std::chrono::duration_cast<std::chrono::microseconds>(sim::Clock::now() - started).count();
        auto& b = g_buf[idx];
        ++t.decisions;
        t.totalUs += us;
        t.maxUs = std::max<long long>(t.maxUs, us);
        t.byMode[modeName(p)]++;
        t.stepsTotal += sim::steps;
        t.stepsMax = std::max<long long>(t.stepsMax, sim::steps);
        if (sim::timedOut || sim::Clock::now() > sim::hardDeadline) ++t.outOfTime;
        if (b.pending) { ++t.held; t.heldTicks += b.recheck ? 0 : b.wait; }
        else ++t.sentNow;
    }

    void decideInner(int idx, PlayerObject* p, bool target) {
        if (target) {
            if (p->m_isDart && !onDashOrb(p)) return decideWave(idx, p, true);
            return decideCube(idx, p);
        }
        if (p->m_isDashing) return decideDashRelease(idx, p);
        if (!releaseMatters(p)) return send(idx, false); // never holds longer than you here
        decideWave(idx, p, false);
    }

    // ---- dash orb: letting go ----------------------------------------------------
    // v2.1.26 (Nathan, Dec 16: let go of a dash a bit early, fell onto a
    // spike). If letting go now kills you, the release waits for the first
    // tick in the Buffer Window where letting go lets you live (on its own
    // or with clicks after it). Still dashing is what you're doing anyway,
    // so waiting never adds a risk you didn't take; if no tick works, your
    // release goes through as you made it.
    void decideDashRelease(int idx, PlayerObject* p) {
        auto& b = g_buf[idx];
        int window = windowTicks();
        sim::startClock(kDecideSoftUs, kDecideHardUs);
        look::Engine e(this, p, b.gdHeld, window, horizonFor(p));
        if (!e.ok) return send(idx, false);
        int room0 = e.room(0, false);
        if (room0 < 0 || room0 == kSurvived) return send(idx, false);
        Res s0 = e.savable(0, false);
        if (s0 != Res::No) {
            if (s0 == Res::Unknown) note(fmt::format("dash release sent now (look-ahead ran out of time, crash in {})", room0));
            return send(idx, false);
        }
        int maxD = std::min(window, e.baseEnd);
        for (int d = 1; d <= maxD; ++d) {
            if (sim::overBudget()) break;
            int r = e.room(d, false);
            Res ok = r == kSurvived ? Res::Yes : e.savable(d, false);
            if (ok == Res::Yes) {
                ++g_tally.dashHeld;
                note(fmt::format("dash release held {} tick(s): letting go now drops you into a crash in {} ticks", d, room0));
                return hold(idx, false, d, false);
            }
            if (ok == Res::Unknown) break;
        }
        note(fmt::format("dash release sent now: no tick within {} ticks survives (crash in {})", maxD, room0));
        send(idx, false);
    }

    // ---- cube rule: first tick you can still be saved from -------------------
    void decideCube(int idx, PlayerObject* p) {
        auto& b = g_buf[idx];
        int window = windowTicks();
        sim::startClock(kCubeSoftUs, kCubeHardUs);
        look::Engine e(this, p, b.gdHeld, window, horizonFor(p));
        if (!e.ok) return send(idx, true);
        bool tap = !b.realHeld;
        int fire0 = -1;   // v2.1.55: does a press right now fire an orb?
        int maxD = std::min(window, e.baseEnd);
        // Green first (does something and you can be saved), then yellow (does
        // nothing at all), then your own timing.
        auto plain = e.trace(0, e.startHeld, maxD + look::kNoEffectTicks + 1).pos;
        int yellow = -1;
        std::string orbs = debugGraph() ? orbsTouching(p) : std::string();
        // v2.1.26: on an orb too (green orb, Dec 16), a click that would kill
        // you is held to the first tick you can be saved from. v2.1.25 sent
        // it if that tick needed more clicks after it; with the hidden player
        // no longer crashing on the spot, the search can be trusted here.
        for (int d = 0; d <= maxD; ++d) {
            if (e.inputChangesNothing(d, true, tap, plain, look::kNoEffectTicks)) {
                if (yellow < 0) yellow = d;
                continue;
            }
            // A held press that runs into an orb fires it there; clicks
            // after your press only count from then on.
            int fire = tap ? -1 : e.orbFireTick(d, window);
            if (d == 0) fire0 = fire;
            Res r = e.savable(d, true, tap, fire >= 0 ? fire : INT_MIN);
            if (fire >= 0 && d == 0 && debugGraph() && orbs.empty()) orbs = fmt::format("an orb {} ticks ahead, held into", fire);
            if (r == Res::Yes) {
                if (d == 0) {
                    // v2.1.28 debug log for the green orb case: what a click
                    // on an orb right now does on its own.
                    if (debugGraph() && !orbs.empty() && !sim::overBudget()) {
                        int hold = e.room(0, true, false), tp = e.room(0, true, true);
                        auto s = [](int r) { return r == kSurvived ? std::string("the whole look-ahead") : fmt::format("{} ticks", r); };
                        note(fmt::format("{} press on {} sent now: you can be saved from it (holding on lasts {}, a tap {}; you were at {:.0f},{:.0f})",
                            modeName(p), orbs, s(hold), s(tp), p->getPositionX(), p->getPositionY()));
                    }
                    return send(idx, true);
                }
                note(fmt::format("{} press held {} tick(s): first tick you can be saved from{}", modeName(p), d,
                    orbs.empty() ? std::string() : " (on " + orbs + ")"));
                return hold(idx, true, d, true);
            }
            if (r == Res::Unknown) {
                if (d == 0) {
                    // v2.1.29 (green orb: an early click into an orb went
                    // through on a timeout and the orb killed you). If the
                    // press fires an orb, it moves only to a tick where it
                    // gets you through the whole look-ahead on its own.
                    if (fire >= 0 && !tap) {
                        int r0 = e.room(0, true);
                        if (r0 != kSurvived && r0 >= 0) {
                            for (int dd = 1; dd <= maxD; ++dd) {
                                int rr = e.room(dd, true);
                                if (rr < 0) break;
                                if (rr == kSurvived) {
                                    note(fmt::format("{} press held {} tick(s): it fires an orb that kills you in {} ticks; from then on it gets you through (look-ahead ran out of time)",
                                        modeName(p), dd, r0));
                                    return hold(idx, true, dd, true);
                                }
                            }
                        }
                    }
                    note(fmt::format("{} press sent now (look-ahead ran out of time, {} us)", modeName(p), sim::elapsedUs()));
                    return send(idx, true);
                }
                // v2.1.55 (3-0 vote): a click that fires an orb right now is never
                // blind-held; delaying it even a few ticks misses the orb (the
                // yellow orb in Slaughterhouse: 20 deaths with the click pending).
                if (fire0 >= 0) {
                    note(fmt::format("{} press sent now: it fires an orb and the look-ahead ran out of time at +{}, so it is not held blind", modeName(p), d));
                    return send(idx, true);
                }
                note(fmt::format("{} press held, re-checking every tick (look-ahead ran out of time at +{})", modeName(p), d));
                return startRecheck(idx, true, window);
            }
        }
        if (yellow > 0) {
            note(fmt::format("{} press held {} tick(s): no tick in the window survives, a click there changes nothing",
                modeName(p), yellow));
            return hold(idx, true, yellow, true);
        }
        note(fmt::format("{} press sent now: {}", modeName(p),
            yellow == 0 ? "no green tick in the window, and a click now changes nothing" : "no tick in the window survives"));
        send(idx, true);
    }

    // A held cube-rule press, once per tick: sent as soon as you can be saved
    // after it, or when the window ends.
    void recheck(int idx, PlayerObject* p) {
        auto& b = g_buf[idx];
        if (--b.left <= 0) {
            note(fmt::format("{} press sent: window ended after holding {} ticks (blind hold)", modeName(p), b.leftStart));
            return send(idx, b.target);
        }
        long long left = kFrameUs - g_frameUsedUs;
        if (left <= 0) { ++g_tally.recheckSkipped; return; }
        sim::startClock(left, left + 2000);
        Res r;
        {
            look::Engine e(this, p, b.gdHeld, 0, horizonFor(p));
            if (!e.ok) r = Res::Yes;
            else {
                int fire = (b.target && b.realHeld) ? e.orbFireTick(0, windowTicks()) : -1;
                r = e.savable(0, b.target, !b.realHeld, fire >= 0 ? fire : INT_MIN);
            }
        }
        g_frameUsedUs += sim::elapsedUs();
        if (r == Res::Unknown) ++g_tally.recheckUnknown;
        if (r == Res::Yes) {
            note(fmt::format("{} press sent: you can be saved now, after holding {} of {} ticks", modeName(p), b.leftStart - b.left, b.leftStart));
            send(idx, b.target);
        }
    }

    // ---- wave rule: the survival graph ------------------------------------------
    void decideWave(int idx, PlayerObject* p, bool target) {
        auto& b = g_buf[idx];
        char const* what = target ? "press" : "release";
        int window = windowTicks();
        bool wave = p->m_isDart;
        int fullWindow = window;
        if (wave) {
            window = std::min(window, kWaveMaxHold);
            sim::startClock(kWaveSoftUs, kWaveHardUs);
        } else {
            sim::startClock(kDecideSoftUs, kDecideHardUs);
        }
        look::Engine e(this, p, b.gdHeld, (wave ? fullWindow : window) + kTightGap + 1, horizonFor(p));
        if (!e.ok) return send(idx, target);

        int room0 = e.room(0, target);
        // v2.1.37: optional detailed record of this wave decision for offline
        // analysis (Settings > Verbose Log). The look-ahead run for it is
        // extra, so it only happens when the setting is on.
        // v2.1.51 rhythm veto (Nathan: the mod "fights" him in spam entry,
        // slow up/down and curves; 3-0 vote after replaying ~1700 logged
        // holds from 12 logs). A click that would last until your usual next
        // click anyway (by 8 ticks) is never held: usual = median of your last 3 gaps
        // when they are fairly even (longest <= 3x shortest + 2), or the
        // average of 2 gaps that are both <= 30 ticks and within 40% of each
        // other (a spam starting). +3 ticks of margin. Holds that save you
        // (sending now would crash before that click) still happen. Replay:
        // 18 of ~770 needed holds lost, ~400 unneeded holds dropped; older
        // logs: 3 of 202 lost. Settings > Spam Rules off = old rules.
        {
            static std::vector<int> inTicks;
            if (!inTicks.empty() && g_tick < inTicks.back()) inTicks.clear();
            inTicks.push_back(g_tick);
            while (inTicks.size() > 4) inTicks.erase(inTicks.begin());
            int usual = -1;
            if (inTicks.size() == 4) {
                int g0 = inTicks[1] - inTicks[0], g1 = inTicks[2] - inTicks[1], g2 = inTicks[3] - inTicks[2];
                int lo = std::min({g0, g1, g2}), hi = std::max({g0, g1, g2});
                if (lo > 0 && hi <= 3 * lo + 2) usual = std::max(std::min(g0, g1), std::min(std::max(g0, g1), g2));
            }
            if (usual < 0 && inTicks.size() >= 3) {
                int g1 = inTicks[inTicks.size() - 2] - inTicks[inTicks.size() - 3];
                int g2 = inTicks[inTicks.size() - 1] - inTicks[inTicks.size() - 2];
                int hi = std::max(g1, g2), lo = std::min(g1, g2);
                if (lo > 0 && hi <= 30 && hi - lo <= hi * 4 / 10) usual = (g1 + g2) / 2;
            }
            if (wave && spamRules() && usual > 0 && room0 >= 0 && room0 != kSurvived) {
                ++g_tally.spamDecisions;
                if (room0 >= usual + 8) {
                    ++g_tally.spamWouldHold;
                    note(fmt::format("wave {} sent now: your usual gap is {} ticks and this click lasts {}, so your rhythm stays yours",
                        what, usual, room0));
                    if (verboseLog() && !sim::overBudget()) {
                        // v2.1.54: vetoed decisions get a record too, so a replay can
                        // count what a hold would have done.
                        std::string rooms; std::vector<int> ri;
                        int Wv = std::min(fullWindow, e.baseEnd);
                        for (int d = 0; d <= Wv && d < 64; ++d) {
                            int r = e.room(d, target);
                            ri.push_back(r < 0 ? 0 : r);
                            rooms += r < 0 ? "?" : r == kSurvived ? "S" : fmt::format("{}", r);
                            rooms += ' ';
                            if (sim::overBudget()) break;
                        }
                        g_decRooms = ri; g_decReach.clear();
                        plog::info("PIB V(veto): tick {} {} at {:.1f},{:.1f} usual {} window {} baseEnd {} room[d]= {}",
                            g_tick, what, p->getPositionX(), p->getPositionY(), usual, fullWindow, e.baseEnd, rooms);
                    }
                    return send(idx, target);
                }
            }
        }
        // v2.1.41: the verbose line reuses the dead-end search the decision
        // runs anyway (v2.1.40's log showed the separate search cost 10 ms a
        // line); it is written when this function returns.
        struct VLog {
            std::string head;
            std::vector<Res> rc;
            std::vector<int> roomsI;
            bool on = false;
            ~VLog() {
                if (!on) return;
                std::string reachs;
                for (auto r : rc) reachs += r == Res::Yes ? 'Y' : r == Res::No ? 'N' : '?';
                g_decRooms = roomsI; g_decReach = reachs;
                plog::info("{}| reach[d]= {}", head, reachs.empty() ? "-" : reachs);
            }
        } vlog;
        if (wave && verboseLog() && !sim::overBudget()) {
            auto vT0 = std::chrono::steady_clock::now();
            int Wv = std::min(fullWindow, e.baseEnd);
            std::string rooms;
            for (int d = 0; d <= Wv && d < 64; ++d) {
                int r = e.room(d, target);
                vlog.roomsI.push_back(r < 0 ? 0 : r);
                rooms += r < 0 ? "?" : r == kSurvived ? "S" : fmt::format("{}", r);
                rooms += ' ';
                if (sim::overBudget()) break;
            }
            vlog.head = fmt::format("PIB V: tick {} {} at {:.1f},{:.1f} yvel {:.2f} speed {:.2f} size {:.2f} held {} window {} baseEnd {} room[d]= {}",
                g_tick, target ? "press" : "release", p->getPositionX(), p->getPositionY(), p->m_yVelocity, p->m_playerSpeed,
                p->m_vehicleSize, b.gdHeld, fullWindow, e.baseEnd, rooms);
            vlog.on = true;
            plog::addExtra(static_cast<unsigned long long>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - vT0).count()));
            sim::startClock(kWaveSoftUs, kWaveHardUs);
        }
        // The wave rules below don't use the heuristic follow-up search for
        // "now" (it can eat most of the time budget before the scan starts,
        // v2.1.25): survive-on-its-own is all they need.
        Res s0 = wave ? (room0 == kSurvived ? Res::Yes : Res::No) : e.savable(0, target);
        if (room0 < 0 || s0 == Res::Unknown) {
            note(fmt::format("{} {} sent now (look-ahead ran out of time)", modeName(p), what));
            return send(idx, target);
        }
        if (s0 == Res::Yes && room0 == kSurvived) return send(idx, target); // gets through on its own: your timing
        if (wave) {
            // v2.1.28 (Nathan, Dénouement): an input can survive the next
            // stretch and still lead into a dead end at the gap after it,
            // where only one timing reaches the next clicks. If no way of
            // clicking after your input stays alive for 0.4 s past the
            // window, but an input a little later does, the input waits for
            // the first such tick. Proven both ways: "dead end" only counts
            // when no path was thrown away.
            {
                std::vector<Res> rc;
                int deadAt = -1;
                int W = std::min(fullWindow, e.baseEnd);
                if (room0 != kSurvived && e.reach(target, W, kReachH, kReachCap, true, rc, &deadAt) && !rc.empty()) {
                    if (vlog.on) vlog.rc = rc;
                    if (rc[0] == Res::No) {
                        int at = -1;
                        for (int d = 1; d < static_cast<int>(rc.size()); ++d) if (rc[d] == Res::Yes) { at = d; break; }
                        // v2.1.39 (Nathan: held to a "safe" tick and died):
                        // the first tick with a way through can still die
                        // one tick later unless the next click is perfect
                        // (room 1 at 2454 vs 19 one tick on). Among the
                        // ticks with a way through, take the one that
                        // lasts longest on its own; the earliest on ties.
                        if (at > 0) {
                            int bestR = e.room(at, target);
                            for (int d = at + 1; d < static_cast<int>(rc.size()) && !sim::overBudget(); ++d) {
                                if (rc[d] != Res::Yes) continue;
                                int r = e.room(d, target);
                                if (r >= 0 && bestR != kSurvived && (r == kSurvived || r > bestR + 2)) { bestR = r; at = d; }
                            }
                        }
                        if (at > 0) {
                            ++g_tally.reachHeld;
                            note(fmt::format("wave {} held {} tick(s): from now every way on dies within {} ticks; from then on there's a way through",
                                what, at, deadAt));
                            return hold(idx, target, at, false);
                        }
                        ++g_tally.reachDoomed;
                        note(fmt::format("wave {}: no tick in {} leads anywhere (every way on dies within {} ticks); rules below decide", what, W, deadAt));
                    }
                } else if (room0 != kSurvived) {
                    ++g_tally.reachUnsure;
                }
            }
            // v2.1.21, Nathan's "wave test 1" goal: click early, hold all the
            // way, and survive. If your input now crashes soon (holding on),
            // the first tick in the Buffer Window where one input and no
            // more gets through the whole look-ahead is the tick it goes on.
            // That's proven (it simulates holding all the way), so it may use
            // the whole window.
            std::vector<int> sl;
            bool slDone = false, slOk = false;
            auto countRoom = [&]() {
                if (!slDone) { slOk = e.slack(target, window, kSlackH, kSlackCap, sl) && !sl.empty(); slDone = true; }
                return slOk;
            };
            // Far-off crash: only look for a better tick when the stretch is
            // tight (few different paths survive), not in open space.
            bool closeCrash = room0 != kSurvived && room0 <= kOneGoNear;
            bool tight = room0 != kSurvived && !closeCrash && countRoom();
            if (closeCrash || tight) {
                // First tick where one input and nothing else lives through
                // the whole look-ahead; failing that, the tick where a single
                // held input lasts longest, if that's a long time (the end of
                // a tight stretch often comes before the look-ahead's end:
                // v2.1.22 found no tick on wave test 1 for that reason).
                int found = -1, bestD = -1, bestRoom = room0, scanned = 0;
                bool cutShort = false;
                for (int d = 1; d <= std::min(fullWindow, e.baseEnd); ++d) {
                    if (sim::overBudget()) { cutShort = true; break; }
                    int r = e.room(d, target);
                    if (r < 0) { cutShort = true; break; }
                    scanned = d;
                    if (r == kSurvived) { found = d; break; }
                    if (r > bestRoom) { bestRoom = r; bestD = d; }
                }
                bool longHold = found < 0 && bestD > 0 && bestRoom >= kLongHold && bestRoom >= room0 + kLongGain;
                if (found > 0 || longHold) {
                    int at = found > 0 ? found : bestD;
                    ++g_tally.oneGoHeld;
                    note(fmt::format("wave {} held {} tick(s): one input from then on lasts {}, from now only {}",
                        what, at, found > 0 ? std::string("the whole look-ahead") : fmt::format("{} ticks", bestRoom), room0));
                    return hold(idx, target, at, false);
                }
                std::string killer;
                if (room0 != kSurvived && !sim::overBudget()) {
                    e.trace(0, target, e.horizon);
                    killer = deathInfo();
                }
                note(fmt::format("wave {}: no tick in {} ticks lasts long enough (now {}, best {} at +{}){}{}",
                    what, std::min(fullWindow, e.baseEnd), room0, bestRoom, bestD,
                    cutShort ? fmt::format(" [ran out of time after {} of them, {} us]", scanned, sim::elapsedUs()) : std::string(), killer));
            }
            // v2.1.20 (replaces the older wave rules): compare how much room
            // each timing in the window leaves you. Hold your input only to
            // a tick that clearly leaves more room; in open space (too many
            // paths to count) or when unsure, your timing wins.
            if (room0 != kSurvived && room0 > window + kSlackH && !tight) {
                ++g_tally.slackFar;
                note(fmt::format("wave {} sent now: your click crashes {} ticks away and the stretch is open", what, room0));
                return send(idx, target);
            }
            if (!countRoom()) {
                ++g_tally.slackUnsure;
                note(fmt::format("wave {} sent now: can't count your room (open space or out of time)", what));
                return send(idx, target);
            }
            int bestD = 0;
            for (int d = 1; d < static_cast<int>(sl.size()); ++d)
                if (sl[d] > sl[bestD]) bestD = d;
            int s0n = sl[0], best = sl[bestD];
            bool clearly = best > s0n && (best - s0n >= 2 || s0n == 0) && (s0n == 0 || 2 * best >= 3 * s0n);
            if (bestD == 0 || !clearly) {
                ++g_tally.slackSent;
                note(fmt::format("wave {} sent now: room now {} (best {} at +{})", what, s0n, best, bestD));
                return send(idx, target);
            }
            ++g_tally.slackHeld;
            note(fmt::format("wave {} held {} tick(s): room {} now, {} then", what, bestD, s0n, best));
            return hold(idx, target, bestD, false);
        }
        if (s0 == Res::No && room0 != kSurvived && room0 > kTrustedDoom) {
            ++g_tally.doomedFar;
            note(fmt::format("{} {} sent now: the crash is {} ticks away, too far to be sure nothing saves you", modeName(p), what, room0));
            return send(idx, target);
        }

        auto endOf = [&](int d, int room) { return room == kSurvived ? INT_MAX : d + room; };
        int maxD = std::min({window, e.baseEnd, kWaveMaxHold});
        std::string why0;
        auto why = [&] {
            if (debugGraph() && why0.empty()) {
                e.trace(0, target, e.horizon);
                why0 = fmt::format("now: crash after {} ticks{}", room0, deathInfo());
            }
            return why0;
        };

        // v2.1.19: "no way out" is only acted on when the exact search agrees
        // (every timing, every tick, paths merged). If it finds a way out, the
        // quick search was wrong. If it can't be sure (open space has far too
        // many paths, or out of time), your timing wins.
        if (s0 == Res::No) {
            Res x = e.dp(0, target, kDpHorizon, kDpCap, true);
            if (x == Res::Yes) {
                ++g_tally.dpOverrides;
                note(fmt::format("{} {}: the quick search said no way out, the exact one found one; your timing stands", modeName(p), what));
                s0 = Res::Yes;
            } else if (x == Res::Unknown) {
                ++g_tally.dpUnsure;
                note(fmt::format("{} {} sent now: can't be sure there's no way out (crash in {} ticks)", modeName(p), what, room0));
                return send(idx, target);
            } else {
                ++g_tally.dpExactNo;
            }
        }

        if (s0 == Res::No) {
            // Exactly doomed on your timing: the earliest tick within a few
            // ticks where the exact search finds a way out.
            int best = -1;
            for (int d = 1; d <= maxD; ++d) {
                Res r = e.dp(d, target, kDpHorizon, kDpCap, false);
                if (r == Res::Yes) { best = d; break; }
                if (r == Res::Unknown) break;
            }
            if (best < 0) {
                note(fmt::format("{} {} sent now: no tick within {} ticks survives; {}", modeName(p), what, maxD, why()));
                ++g_tally.doomed;
                g_doomUntil = g_tick + horizonFor(p);
                g_doomLayer = this;
                return send(idx, target);
            }
            note(fmt::format("{} {} held {} tick(s): now would kill you; {}", modeName(p), what, best, why()));
            return hold(idx, target, best, false);
        }

        // Pointless clicks: held up to the obstacle and let go, you'd end up
        // where you'd be by not clicking. Not here: the first tick in the
        // window where the click does something and you can be saved (blue
        // on the Debug Graph), else your timing.
        {
            auto plain = e.trace(0, e.startHeld, window + 200).pos;
            // Only when the obstacle is close (2 of 3 reviewers, Dec 16): in
            // open space a click isn't "pointless", it's just early.
            constexpr int kPointlessNear = 12;
            if (!sim::overBudget() && room0 != kSurvived && room0 <= kPointlessNear &&
                pointlessClick(e, 0, target, plain)) {
                for (int d = 1; d <= maxD && !sim::overBudget(); ++d) {
                    if (pointlessClick(e, d, target, plain)) continue;
                    Res r = e.savable(d, target);
                    if (r == Res::Yes) {
                        note(fmt::format("{} {} held {} tick(s): a click now ends up on the same path as not clicking; {}",
                            modeName(p), what, d, why()));
                        return hold(idx, target, d, false);
                    }
                    if (r == Res::Unknown) break;
                }
                note(fmt::format("{} {} sent now: a click now changes nothing lasting, but no later tick in the window is better", modeName(p), what));
                return send(idx, target);
            }
        }

        // Dark green: survives only with more inputs soon.
        int scanEnd = std::min(maxD + kTightGap + 1, e.baseEnd);
        std::map<int, int> rooms;
        auto roomAt = [&](int t) {
            auto it = rooms.find(t);
            if (it != rooms.end()) return it->second;
            int r = sim::overBudget() ? -1 : e.room(t, target);
            rooms[t] = r;
            return r;
        };
        OneGo g = findOneGo(0, room0, maxD, scanEnd, roomAt);
        bool wall = room0 <= kAlmostWall;
        if (g.first < 0 || !(g.tight || wall)) {
            if (g.first >= 0) {
                note(fmt::format("{} {} sent now: a later {} gets through in one go, but the gap is wide ({}+ ticks), so your timing wins",
                    modeName(p), what, what, g.width));
            }
            return send(idx, target);
        }
        // The first tick of the run you can still be saved from.
        int pick = -1;
        for (int t = g.first; t < g.first + g.width && t <= maxD; ++t) {
            Res r = e.savable(t, target);
            if (r == Res::Yes) { pick = t; break; }
            if (r == Res::Unknown) break;
        }
        if (pick < 0) return send(idx, target);
        note(fmt::format("{} {} held {} tick(s): {}; {}", modeName(p), what, pick,
            g.tight ? fmt::format("tight gap ({} ticks) where one {} gets through", g.width, what)
                    : fmt::format("you'd hit a wall within {} ticks", room0),
            why()));
        hold(idx, target, pick, false);
    }

    // ---- the hidden player changes nothing in the level ------------------------
    // v2.1.33 (Nathan: the look-ahead player clicked toggle orbs when you
    // jumped). A toggle or spawn orb runs its group action from the
    // player's touch, and the hidden player touches it too. While the
    // hidden player is being stepped or pressed (sim::hiddenBusy), every
    // group toggle, group spawn and touch-trigger raised is its own: drop
    // them. Your own click is sent outside those moments, so your orbs
    // work (v2.1.33 dropped them too: it filtered on the engine being alive).
    void toggleGroupTriggered(int group, bool activate, std::vector<int> const& remapKeys, int triggerID, int controlID) {
        if (sim::hiddenBusy > 0) return;
        GJBaseGameLayer::toggleGroupTriggered(group, activate, remapKeys, triggerID, controlID);
    }
    void spawnGroup(int group, bool ordered, double delay, std::vector<int> const& remapKeys, int triggerID, int controlID) {
        if (sim::hiddenBusy > 0) return;
        GJBaseGameLayer::spawnGroup(group, ordered, delay, remapKeys, triggerID, controlID);
    }
    void playerTouchedTrigger(PlayerObject* player, EffectGameObject* object) {
        if (sim::hiddenBusy > 0) return;
        GJBaseGameLayer::playerTouchedTrigger(player, object);
    }

    // ---- the hidden player only touches what we can simulate ------------------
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
                case sim::Kind::Keep:
                    keep.push_back(o);
                    if (sim::collect && sim::isObstacle(o)) sim::seen.insert(o);
                    break;
                case sim::Kind::Stop:
                    if (rect.intersectsRect(o->getObjectRect())) sim::unknown = true;
                    break;
                case sim::Kind::Ignore: break;
            }
        }
        // v2.1.63: moving hazards are tested where they are at the hidden player's x.
        // v2.1.64: written straight into the object's position (setPosition in
        // v2.1.63 also moves every child sprite and cost ~2.7 us per look-ahead
        // step, 2.4x a whole step). From GeometryDash.exe: m_positionX/Y are what
        // getRealPosition and the rect / oriented box are built from, and the
        // two dirty flags make them rebuild.
        struct Moved { GameObject* o; double x, y; };
        static std::vector<Moved> moved;
        moved.clear();
        if (!g_tracks.empty() && g_moversLayer == this) {
            float hx = player->getPositionX(), hy = player->getPositionY();
            for (auto& t : g_tracks) {
                float ox, oy;
                if (!t.o || !predicted(t, hx - 1.f, ox, oy)) continue;
                double cx = t.o->m_positionX, cy = t.o->m_positionY;
                if (std::fabs(cx - ox) + std::fabs(cy - oy) < 0.05) continue;
                moved.push_back({t.o, cx, cy});
                t.o->m_positionX = ox; t.o->m_positionY = oy;
                t.o->m_isObjectRectDirty = true; t.o->m_isOrientedBoxDirty = true;
                if (std::fabs(ox - hx) + std::fabs(oy - hy) < 120.f && std::find(keep.begin(), keep.end(), t.o) == keep.end())
                    keep.push_back(t.o);
                ++g_trackOverrides;
            }
        }
        GJBaseGameLayer::collisionCheckObjects(player, &keep, static_cast<int>(keep.size()), dt);
        for (auto it = moved.rbegin(); it != moved.rend(); ++it) {
            it->o->m_positionX = it->x; it->o->m_positionY = it->y;
            it->o->m_isObjectRectDirty = true; it->o->m_isOrientedBoxDirty = true;
        }
    }

    // ---- once per physics tick -----------------------------------------------------
    void processCommands(float dt, bool isHalfTick, bool isLastTick) {
        syncLayer();
        ++g_tick;
        trackMovers();
        if (g_doomUntil >= 0 && g_tick >= g_doomUntil) {
            if (g_doomLayer == this) ++g_tally.doomedSurvived;
            g_doomUntil = -1;
        }
        g_inOurCmd = true;
        if (g_settingsLogged != this) {
            g_settingsLogged = this;
            // v2.1.54: always stamps the version and the level, so a log says what produced it.
            plog::info("PIB version {}; level \"{}\"; debug graph {}, verbose log {}", Mod::get()->getVersion().toVString(),
                m_level ? std::string(m_level->m_levelName) : std::string("?"), debugGraph() ? "on" : "off", verboseLog() ? "on" : "off");
            plog::info("PIB setting: Click Between Steps {}, click on steps {}",
                m_clickBetweenSteps ? "on" : "off", m_clickOnSteps ? "on" : "off");
        }
        if (g_in.active) {
            g_in.upd.push_back(g_curUpd.empty() ? "-" : g_curUpd);
            g_in.real.push_back(m_player1 ? m_player1->getPosition() : CCPoint{});
            if (g_in.real.size() >= 8) flushInput();
        }
        g_curUpd.clear();
        if (debugGraph()) {
            g_stats.steps[fmt::format("{} x dt {:.4f}{}", g_updatesSinceCmd, g_lastDt, isHalfTick ? " half" : "")]++;
            g_updatesSinceCmd = 0;
        }
        for (int idx = 0; idx < 2; ++idx) {
            auto& b = g_buf[idx];
            auto* p = playerFor(idx);
            b.changedThisTick = false;

            if (!applies(p)) {
                b.pending = false;
                b.rescued = false;
                if (b.realHeld != b.gdHeld) setGame(b.realHeld, idx);
                continue;
            }
            if (b.pending) {
                if (b.recheck) recheck(idx, p);
                else { --b.left; if (--b.wait <= 0) send(idx, b.target); }
                continue;
            }
            if (b.rescued) continue; // never presses for you
            // e.g. you let go while a tapped press waited: time the release now
            if (b.realHeld != b.gdHeld) { decide(idx, p, b.realHeld); continue; }
        }
        if (debugGraph() && applies(m_player1)) { predictionCheck(m_player1); logStats(); }
        flushTally(false);
        if (isLastTick) {
            drawDebugGraph();
            g_frameUsedUs = 0; // a new frame starts
        }
        g_inOurCmd = false;
        g_inOrigCmd = true;
        GJBaseGameLayer::processCommands(dt, isHalfTick, isLastTick);
        g_inOrigCmd = false;
    }

    void flushInput() {
        auto& in = g_in;
        in.active = false;
        ++g_inLogged;
        std::vector<std::string> real, hid, upd;
        for (size_t i = 1; i < in.real.size(); ++i)
            real.push_back(fmt::format("({:.2f},{:.2f})", in.real[i].x - in.real[i - 1].x, in.real[i].y - in.real[i - 1].y));
        for (size_t i = 1; i < in.hid.size() && i < in.real.size(); ++i)
            hid.push_back(fmt::format("({:.2f},{:.2f})", in.hid[i].x - in.hid[i - 1].x, in.hid[i].y - in.hid[i - 1].y));
        for (auto const& u : in.upd) upd.push_back(u);
        bool same = real == hid;
        std::string start = in.hid.empty() ? "none" :
            fmt::format("{:.2f},{:.2f} vs yours {:.2f},{:.2f}", in.hid[0].x, in.hid[0].y, in.real[0].x, in.real[0].y);
        std::string applied = in.appliedTick < 0 ? "not seen" : fmt::format(
            "{} tick(s) after sending, at step {}, {}, between steps {}, at {:.2f},{:.2f}",
            in.appliedTick - in.sentTick, in.appliedStep, in.appliedInTick ? "inside the tick" : "outside a tick",
            in.appliedBetween, in.appliedPos.x, in.appliedPos.y);
        plog::info("PIB input: {} sent {} at tick {} step {}; queued {} (step {}, time {:.5f}, layer time {:.5f}, between steps {}); "
            "applied {}; moves per tick (yours{}):{}{}; hidden start {}; player updates per tick:{}",
            in.press ? "press" : "release", in.fromTick ? "during a tick" : "between frames", in.sentTick, in.sentStep,
            in.queued ? "yes" : "no", in.qStep, in.qTs, in.layerTs, in.between, applied, same ? " = hidden" : "", rle(real),
            same ? std::string() : "; hidden moves:" + rle(hid), start, rle(upd));
    }

    // ---- debug log self-check ------------------------------------------------------
    void predictionCheck(PlayerObject* p) {
        auto& pr = g_pred;
        auto& st = g_stats;
        constexpr int kTrack = 60; // v2.1.46: followed for 60 ticks (was 10) so a death can be compared with the path predicted at your last input
        if (pr.layer == this && pr.serial == g_inputSerial) {
            if (pr.done) return;
            int rel = g_tick - pr.start;
            CCPoint real = p->getPosition();
            bool any = false;
            for (int v = 0; v < kVariants; ++v) {
                if (pr.firstOff[v] >= 0) continue;
                if (rel >= static_cast<int>(pr.pos[v].size())) { pr.firstOff[v] = 1000; continue; }
                if (ccpDistance(pr.pos[v][rel], real) > 1.f) pr.firstOff[v] = rel;
                else any = true;
            }
            if (!pr.reported && pr.firstOff[0] >= 0 && pr.firstOff[0] < 1000) {
                plog::warn("PIB check: the hidden player's path left yours {} ticks after your last input "
                    "(you at {:.2f},{:.2f}, it at {:.2f},{:.2f})", pr.firstOff[0], real.x, real.y,
                    pr.pos[0][pr.firstOff[0]].x, pr.pos[0][pr.firstOff[0]].y);
                pr.reported = true;
            }
            if (pr.death != INT_MAX && rel == pr.death + 1 && (pr.firstOff[0] < 0 || pr.firstOff[0] == 1000)
                && !p->m_isDead) {
                ++st.falseDeaths;
                plog::warn("PIB check: the hidden player crashed {} ticks after your last input{}, but you're still alive",
                    pr.death, pr.killer);
            }
            if (rel >= kTrack || !any) {
                ++st.predictions;
                for (int v = 0; v < kVariants; ++v) {
                    if (pr.firstOff[v] < 0 || pr.firstOff[v] >= kTrack) ++st.matched[v];
                    if (pr.firstOff[v] == 1) ++st.offAt1[v];
                }
                pr.done = true;
            }
            return;
        }
        if (g_tick - g_resetTick < 10) return;
        bool held = g_buf[0].gdHeld;
        int h = std::min(horizonFor(p), 60);
        pr = Prediction{};
        pr.layer = this;
        pr.serial = g_inputSerial;
        pr.start = g_tick;
        for (int v = 0; v < kVariants; ++v) pr.firstOff[v] = -1;
        sim::startClock(3000, 4000);
        {
            look::Engine e(this, p, held, 0, h);
            if (e.ok) {
                look::Trace tr = e.trace(0, held, h);
                pr.pos[0] = std::move(tr.pos);
                if (g_in.active && g_in.hid.empty()) g_in.hid = pr.pos[0];
                pr.death = tr.death;
                pr.killer = deathInfo();
            }
        }
        {
            // the same path stepped straight through, without loading a snapshot
            look::Engine e(this, p, held, h - 1, h);
            if (e.ok) pr.pos[1] = e.basePos;
        }
        {
            look::Engine e(this, p, held, 0, h, true);
            if (e.ok) pr.pos[2] = e.trace(0, held, h).pos;
        }
        CCPoint np = p->getPosition();
        ++st.interpChecks;
        if (ccpDistance(np, p->m_position) > 0.01f) ++st.interp;
    }

    void logStats() {
        auto& st = g_stats;
        if (g_tick - st.lastLog < 2400) return; // every 10 s of play
        st.lastLog = g_tick;
        std::string steps;
        for (auto const& [k, n] : st.steps) steps += fmt::format(" [{}: {}]", k, n);
        plog::info("PIB stats: {} predictions; matched 10 ticks: as-is {}, without reloading {}, old re-press {}; "
            "off on the first tick: {}, {}, {}; node position differs from physics position {}/{}; "
            "player updates per tick:{}; hidden player wall/block deaths: {}; hidden crashes you lived through: {}",
            st.predictions, st.matched[0], st.matched[1], st.matched[2],
            st.offAt1[0], st.offAt1[1], st.offAt1[2], st.interp, st.interpChecks, steps,
            sim::wallDeaths, st.falseDeaths);
        sim::wallDeaths = 0;
        st = Stats{};
        st.lastLog = g_tick;
    }

    // ---- debug graph -------------------------------------------------------------
    // One dot per tick in the buffer window, along your upcoming path: green
    // where your next input (a press, or a release if you're holding) would
    // let you survive, brighter for longer; red where it wouldn't; yellow
    // where a click would change nothing (in the air, no orb); blue where the
    // mod would hold your input (it survives only with more inputs soon, and
    // a later tight gap of 8 ticks or fewer gets through in one go, or you'd
    // hit a wall within 8 ticks, or a click there held up to the obstacle
    // ends up on the same path as not clicking); grey
    // while not checked yet. Each frame checks only new ticks (3 ms at most)
    // and keeps the rest, so the dots fill in within a few frames.
    void drawDebugGraph() {
        auto* layer = m_objectLayer;
        if (!layer) return;
        auto* node = static_cast<CCDrawNode*>(layer->getChildByTag(kGraphTag));
        auto* scene = CCDirector::get()->getRunningScene();
        auto* why = scene ? static_cast<CCLabelBMFont*>(scene->getChildByTag(kWhyTag)) : nullptr;
        auto* p = m_player1;
        if (!debugGraph() || !applies(p)) {
            if (node) node->clear();
            if (why) why->setVisible(false);
            if (scene) if (auto* lg = scene->getChildByTag(kLegendTag)) lg->setVisible(false);
            return;
        }
        if (!node) {
            node = CCDrawNode::create();
            node->setTag(kGraphTag);
            layer->addChild(node, 9999);
        }
        node->clear();

        auto& b = g_buf[0];
        bool target = !b.gdHeld;
        int window = windowTicks();
        auto& gc = g_graph;
        if (gc.layer != this || gc.serial != g_inputSerial) {
            gc.color.clear();
            gc.pos.clear();
            gc.room.clear();
            gc.blueChecked.clear();
            gc.green.clear();
            gc.reach.clear();
            gc.reachTick = -1000;
            gc.layer = this;
            gc.serial = g_inputSerial;
        }
        sim::startClock(kDebugUs, kDebugUs + 1000);
        {
            // Looks further than the window: the blue check needs to know
            // how wide the gap after the last dot is.
            look::Engine e(this, p, b.gdHeld, 2 * window + kTightGap + 1, horizonFor(p));
            if (e.ok) {
                // You left the predicted path (a moving block, a portal...):
                // start over.
                auto it = gc.pos.find(g_tick);
                if (it != gc.pos.end() && ccpDistance(it->second, e.basePos[0]) > 0.5f) {
                    gc.color.clear();
                    gc.pos.clear();
                    gc.room.clear();
                    gc.blueChecked.clear();
                    gc.green.clear();
                    gc.reach.clear();
                    gc.reachTick = -1000;
                }
                std::erase_if(gc.reach, [](auto const& kv) { return kv.first < g_tick; });
                std::erase_if(gc.color, [](auto const& kv) { return kv.first < g_tick; });
                std::erase_if(gc.pos, [](auto const& kv) { return kv.first < g_tick; });
                std::erase_if(gc.room, [](auto const& kv) { return kv.first < g_tick; });
                std::erase_if(gc.blueChecked, [](int t) { return t < g_tick; });
                std::erase_if(gc.green, [](int t) { return t < g_tick; });
                int full = std::min(e.baseEnd, static_cast<int>(e.basePos.size()) - 1);
                int n = std::min(full, window);
                std::vector<CCPoint> plain; // your path with no input, for the yellow check
                bool needPlain = false;
                for (int d = 0; d <= n; ++d) if (!gc.color.count(g_tick + d)) needPlain = true;
                if (needPlain) plain = e.trace(0, b.gdHeld, n + look::kNoEffectTicks + 1).pos;
                // Wave: one search answers "is there a way on" for every dot
                // (v2.1.28), re-run every ~6 frames for the dots that are new.
                if (p->m_isDart) {
                    bool missing = false;
                    for (int d = 0; d <= n && !missing; ++d)
                        if (!gc.color.count(g_tick + d) && !gc.reach.count(g_tick + d)) missing = true;
                    if (missing && (gc.reach.empty() || g_tick - gc.reachTick >= 24)) {
                        std::vector<Res> rc;
                        sim::startClock(kGraphReachUs, kGraphReachUs + 2000);
                        if (e.reach(target, n, kReachH, kReachCap, false, rc))
                            for (int d = 0; d < static_cast<int>(rc.size()); ++d) gc.reach[g_tick + d] = rc[d];
                        gc.reachTick = g_tick;
                        sim::startClock(kDebugUs, kDebugUs + 1000);
                    }
                }
                for (int d = 0; d <= n; ++d) {
                    int abs = g_tick + d;
                    gc.pos[abs] = e.basePos[d];
                    if (gc.color.count(abs) || sim::overBudget()) continue;
                    if (e.inputChangesNothing(d, target, false, plain, look::kNoEffectTicks)) {
                        gc.color[abs] = {1.f, 0.85f, 0.1f, 0.9f}; // yellow: an input here changes nothing
                        continue;
                    }
                    // v2.1.22: colors say what happens if you click on this
                    // tick and nothing else is known: simulated, not guessed.
                    int room = e.room(d, target);
                    if (room < 0) continue; // out of time: grey for now, tried again next frame
                    gc.room[abs] = room;
                    if (room == kSurvived) {
                        gc.color[abs] = {0.1f, 0.9f, 0.2f, 0.95f}; // green: hold from here on and you live
                        gc.green.insert(abs);
                        continue;
                    }
                    Res r;
                    if (p->m_isDart) {
                        auto rr = gc.reach.find(abs);
                        if (rr == gc.reach.end()) continue; // not searched yet: grey for now
                        r = rr->second;
                    } else {
                        int fire = (target && cubeLike(p)) ? e.orbFireTick(d, window) : -1;
                        r = e.savable(d, target, false, fire >= 0 ? fire : INT_MIN);
                    }
                    if (r == Res::Yes) gc.color[abs] = {1.f, 0.55f, 0.1f, 0.95f};       // orange: lives only with more clicks
                    else if (r == Res::No) gc.color[abs] = {1.f, 0.15f, 0.15f, 0.95f};  // red: dead whatever you do
                    else gc.color[abs] = {0.55f, 0.55f, 0.55f, 0.7f};                    // grey: can't tell
                }
                // Ring: the tick the mod would send a click made now on.
                int ring = -1;
                auto colorAt = [&](int d) { auto it = gc.color.find(g_tick + d); return it == gc.color.end() ? ccColor4F{-1, -1, -1, -1} : it->second; };
                auto isGreen = [&](int d) { return gc.green.count(g_tick + d) > 0; };
                auto isOrange = [&](int d) { auto c = colorAt(d); return c.r == 1.f && c.g == 0.55f; };
                auto isYellow = [&](int d) { auto c = colorAt(d); return c.r == 1.f && c.g == 0.85f; };
                if (p->m_isDart && target && !onDashOrb(p)) {
                    ring = 0;
                    auto r0 = gc.room.find(g_tick);
                    if (!isGreen(0) && r0 != gc.room.end() && r0->second <= kOneGoNear) {
                        for (int d = 1; d <= n; ++d) if (isGreen(d)) { ring = d; break; }
                    }
                } else if (cubeLike(p) && target) {
                    for (int d = 0; d <= n && ring < 0; ++d) if (isGreen(d) || isOrange(d)) ring = d;
                    for (int d = 0; d <= n && ring < 0; ++d) if (isYellow(d)) ring = d;
                    if (ring < 0) ring = 0;
                }
                if (ring >= 0 && ring <= n) node->drawDot(e.basePos[ring], 6.f, {1.f, 1.f, 1.f, 1.f});
                for (int d = 0; d <= n; ++d) {
                    auto c = gc.color.find(g_tick + d);
                    node->drawDot(e.basePos[d], 2.5f,
                        c != gc.color.end() ? c->second : ccColor4F{0.5f, 0.5f, 0.5f, 0.6f});
                }
            }
        }

        if (scene) {
            if (!why) {
                why = CCLabelBMFont::create("", "chatFont.fnt");
                why->setTag(kWhyTag);
                why->setAnchorPoint({0.f, 0.f});
                why->setScale(0.6f);
                why->setPosition({6.f, 6.f});
                scene->addChild(why, 10000);
            }
            why->setVisible(true);
            why->setString(g_lastWhy.empty() ? "PIB debug: no input held back yet" : g_lastWhy.c_str());
            auto* legend = static_cast<CCLabelBMFont*>(scene->getChildByTag(kLegendTag));
            if (!legend) {
                legend = CCLabelBMFont::create(
                    "PIB dots = a click on that tick:  green: hold from there and you live  |  orange: you live only with more clicks  |  "
                    "red: dead whatever you do  |  yellow: the click changes nothing  |  grey: can't tell  |  white ring: where the mod sends a click made now",
                    "chatFont.fnt");
                legend->setTag(kLegendTag);
                legend->setAnchorPoint({0.f, 0.f});
                legend->setScale(0.42f);
                legend->setPosition({6.f, 24.f});
                scene->addChild(legend, 10000);
            }
            legend->setVisible(true);
        }
    }
};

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

class $modify(PIBEnhancedObject, EnhancedGameObject) {
    PIB_ACTIVATION_HOOKS(EnhancedGameObject)

    // Orbs light up while a player overlaps them. The hidden player's
    // touches must not change that.
    void powerOnObject(int state) {
        if (sim::running) return;
        EnhancedGameObject::powerOnObject(state);
    }
    void powerOffObject() {
        if (sim::running) return;
        EnhancedGameObject::powerOffObject();
    }
};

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

class $modify(PIBPlayer, PlayerObject) {
    void update(float dt) {
        // Learn the step size the game really uses, for the hidden player.
        if (!sim::running && this != sim::player && dt > 0.f && m_gameLayer && this == m_gameLayer->m_player1) {
            // A click with Click Between Steps on gets a short update of its
            // own; the hidden player keeps the normal step size.
            // v2.1.14: the most common of the last 32 update sizes. The old
            // "two equal in a row" rule locked onto the half-size updates
            // that follow a click (they come in pairs), and the hidden
            // player then moved at half speed for the next prediction
            // (38 of 106 inputs in the Dec 11 log).
            static float recent[32] = {};
            static int pos = 0, filled = 0;
            recent[pos] = dt;
            pos = (pos + 1) % 32;
            filled = std::min(filled + 1, 32);
            float best = sim::stepDt;
            int bestN = 0;
            for (int i = 0; i < filled; ++i) {
                int n = 0;
                for (int j = 0; j < filled; ++j) n += recent[j] == recent[i];
                if (n > bestN || (n == bestN && recent[i] > best)) { bestN = n; best = recent[i]; }
            }
            if (filled >= 8) sim::stepDt = best;
            ++g_updatesSinceCmd;
            g_lastDt = dt;
            if (g_in.active) {
                if (!g_curUpd.empty()) g_curUpd += " ";
                g_curUpd += fmt::format("{:.4f}{}", dt, g_inOrigCmd ? "" : " outside");
            }
        }
        PlayerObject::update(dt);
    }

    // In case the game destroys the hidden player directly.
    void playerDestroyed(bool noEffects) {
        if (sim::running && this == sim::player) {
            if (!sim::died) {
                sim::killer = m_collidedObject;
                sim::deathPos = getPosition();
                sim::deathHow = "destroyed directly";
            }
            sim::died = true;
            return;
        }
        PlayerObject::playerDestroyed(noEffects);
    }

    // Debug log: when the game really applies your input to you.
    void noteApplied(PlayerButton button, bool press) {
        if (sim::running || sim::isSim(this) || button != PlayerButton::Jump) return;
        if (!g_in.active || g_in.appliedTick >= 0 || g_in.press != press) return;
        if (!m_gameLayer || this != m_gameLayer->m_player1) return;
        g_in.appliedTick = g_tick;
        g_in.appliedStep = m_gameLayer->m_currentStep;
        g_in.appliedInTick = g_inOrigCmd;
        g_in.appliedBetween = m_gameLayer->m_isBetweenSteps;
        g_in.appliedPos = getPosition();
    }
    bool pushButton(PlayerButton button) {
        noteApplied(button, true);
        return PlayerObject::pushButton(button);
    }
    bool releaseButton(PlayerButton button) {
        noteApplied(button, false);
        return PlayerObject::releaseButton(button);
    }

    void ringJump(RingObject* ring, bool skipCheck) {
        if (sim::isSim(this)) sim::ringUses.push_back(sim::curTick);
        PlayerObject::ringJump(ring, skipCheck);
    }

    // Effects the hidden player would draw into the level: never shown.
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

namespace {
    void resetAll() {
        for (auto& b : g_buf) b = Buf{};
        look::releaseSnaps();
        sim::destroy();
        g_layer = nullptr;
        g_lastWhy.clear();
    }
}

class $modify(PIBPlayLayer, PlayLayer) {
    void destroyPlayer(PlayerObject* player, GameObject* object) {
        if (sim::running && player == sim::player) {
            if (!sim::died) {
                sim::killer = object;
                sim::deathPos = player->getPosition();
                sim::deathHow = "";
            }
            sim::died = true;
            return;
        }
        // Only when you really die (the game also calls this while you
        // can't die yet, right after a respawn, which filled the log).
        bool wasDead = player && player->m_isDead;
        PlayLayer::destroyPlayer(player, object);
        if (debugGraph() && !sim::running && player == m_player1 && !wasDead && player->m_isDead && g_realDeathLogs++ < 300) {
            auto pos = player->getPosition();
            // v2.1.47: where the killer is now against where the level put it
            // (a moved or rotated hazard is one the look-ahead can't foresee).
            std::string obj;
            if (object) {
                auto op = object->getPosition();
                obj = fmt::format(" [killer now at {:.1f},{:.1f}, placed at {:.1f},{:.1f}, rotation {:.0f}, groups {}]", op.x, op.y,
                    object->m_startPosition.x, object->m_startPosition.y, object->getRotation(), static_cast<int>(object->m_groupCount));
            }
            plog::urgent("PIB real death: object {} type {} at {:.0f},{:.0f} ({}) -> {}{}", object ? object->m_objectID : -1,
                object ? static_cast<int>(object->m_objectType) : -1, pos.x, pos.y, modeName(player), verdictNow() + predNote(this), obj);
        }
    }

    void resetLevel() {
        if (g_doomUntil >= 0) { ++g_tally.doomedDied; g_doomUntil = -1; }
        flushTally(true);
        clearState();
        g_decNote.clear(); g_decRooms.clear(); g_decReach.clear();
        PlayLayer::resetLevel();
        g_resetTick = g_tick;
    }

    void onQuit() {
        g_movers.clear(); g_tracks.clear(); g_moversLayer = nullptr; g_moversCount = -1;
        flushTally(true);
        resetAll();
        PlayLayer::onQuit();
    }
};

// Editor playtests: hazards only flash the player there ("took damage").
// That counts as the hidden player's death.
class $modify(PIBEditorLayer, LevelEditorLayer) {
    void playerTookDamage(PlayerObject* player) {
        if (sim::running && player == sim::player) {
            if (!sim::died) { sim::killer = nullptr; sim::deathHow = "spike or hazard (editor)"; sim::deathPos = player->getPosition(); }
            sim::died = true;
            return;
        }
        LevelEditorLayer::playerTookDamage(player);
    }

    void onStopPlaytest() {
        resetAll();
        LevelEditorLayer::onStopPlaytest();
    }
};

// ---- toggle overlay -------------------------------------------------------------
// Short top-left text, e.g. "PIB: Enabled | 16 ticks = 66.7 ms".
namespace {
    constexpr int kOverlayTag = 0x50494200;
    constexpr int kWindowLabelTag = 0x50494203;

    void showToggleOverlay(bool on) {
        auto* scene = CCDirector::get()->getRunningScene();
        if (!scene) return;
        if (auto* old = scene->getChildByTag(kOverlayTag)) old->removeFromParent();

        auto text = fmt::format("PIB: {} | {}", on ? "Enabled" : "Disabled",
            windowText(static_cast<int>(setting<int64_t>("buffer-window"))));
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

$on_mod(Loaded) {
    // F8 (by default): turn the mod on or off during a level.
    listenForKeybindSettingPresses("toggle-key", [](Keybind const&, bool down, bool repeat, double) {
        if (!down || repeat) return false;
        if (!PlayLayer::get()) return false;
        bool now = !enabled();
        Mod::get()->setSettingValue<bool>("enabled", now);
        clearState();
        showToggleOverlay(now);
        return true;
    });

    // Buffer Window: show the time it covers beside the slider.
    SettingNodeValueChangeEventV3(Mod::get(), "buffer-window").listen([](SettingNodeV3* node, bool) {
        if (!node) return false;
        auto* n = static_cast<SettingValueNodeV3<IntSettingV3>*>(node);
        auto text = windowText(static_cast<int>(n->getValue()));
        auto* label = static_cast<CCLabelBMFont*>(node->getChildByTag(kWindowLabelTag));
        if (!label) {
            label = CCLabelBMFont::create("", "bigFont.fnt");
            label->setTag(kWindowLabelTag);
            label->setAnchorPoint({0.f, 0.5f});
            label->setScale(0.3f);
            node->addChild(label, 10);
        }
        label->setString(text.c_str());
        label->setPosition({12.f, 9.f});
        return false;
    }).leak();
}
