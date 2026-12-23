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
//   A press in the air that does nothing until it runs into an orb waits
//   until it gets there, so letting go early doesn't lose the click.
//
// Wave (presses and releases):
//   An input is moved only if that makes your next click easier: it waits
//   while hardly any next click could save you, or for a gap a few ticks
//   ahead that it would miss now. Otherwise your timing goes through. See
//   pickWave.
//
// Robot and ship (releases):
//   For each tick in the buffer window the mod works out how long you'd
//   survive if the input landed there, and moves a release that would kill
//   you, or (robot) that is a few ticks early for a tight gap.
//
// Letting go of a dash orb waits until that doesn't drop you into a crash.
//
// The mod never presses or releases for you (v2.1.17 removed the rescue
// release at Nathan's request): it only moves an input you made, later. The
// settings Wave Spam, Ship Straight Fly and Let Go for You, all off by
// default, are the exceptions Nathan asked for.
//
// Hooks (GD 2.2091, Geode 6.1.0):
//   GJBaseGameLayer::handleButton          your jump input
//   GJBaseGameLayer::processCommands       once per tick: sends held inputs,
//                                          releases, debug graph
//   GJBaseGameLayer::collisionCheckObjects what the hidden player may touch
//   EnhancedGameObject / RingObject        the hidden player's touches don't use or
//                                          light up orbs and pads
//   canBeActivatedByPlayer, teleportPlayer, playerTouchedTrigger
//                                          portals for the hidden player, without
//                                          using them up or moving your camera
//   gameEventTriggered, lightningFlash, toggleGlitter
//                                          nothing visible, no triggers set off
//   PlayerObject effects, icon and art     the hidden player draws nothing
//   PlayLayer / LevelEditorLayer           the hidden player's deaths, resets
// ---------------------------------------------------------------------------

#include "sim.hpp"
#include "plog.hpp"

#include <unordered_set>
#include <Geode/modify/GJBaseGameLayer.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/modify/LevelEditorLayer.hpp>
#include <Geode/modify/PlayerObject.hpp>
#include <Geode/modify/EnhancedGameObject.hpp>
#include <Geode/modify/RingObject.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <map>
#include <numeric>
#include <utility>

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
    constexpr long long kYellowUs = 1500; // after a timeout, to ask about a click that does nothing yet
    constexpr double kFirstShare = 0.8; // of a press's time, for the first look at your own timing
    constexpr int kOrbCrashSoon = 48; // ticks (0.2 s): an orb that kills you within this is worth avoiding unproven
    inline constexpr double kLookAgainShare = 0.2; // of that, for a second look at your own timing
    constexpr long long kCubeSoftUs = 16000, kCubeHardUs = 22000;
    constexpr long long kFrameUs = 4000;                                // per frame, for re-checks
    constexpr long long kDebugUs = 3000;                                // per frame, debug graph
    constexpr long long kGraphReachUs = 10000;                          // debug graph, wave way-on search (every ~6 frames)

    // ---- settings ------------------------------------------------------------
    template <class T> T setting(char const* key) { return Mod::get()->getSettingValue<T>(key); }
    bool enabled()    { return setting<bool>("enabled"); }
    bool debugGraph() { return setting<bool>("debug-graph"); }
    bool verboseLog() { return setting<bool>("verbose-log"); }
    // Experimental settings: Nathan's answers to the design interview (Dec 22).
    int settingInt(char const* key) { return static_cast<int>(setting<int64_t>(key)); }
    int waveClickLimit() { return std::max(1, settingInt("wave-click-limit")); } // shortest click counted on, in ticks
    int farGap() { return settingInt("far-gap"); }            // a crash this close may move an input by more than 4 ticks
    int mostWait() { int const t = settingInt("wave-wait"); return t > 0 ? t : 8; } // a wave input waits no longer than this, unless your clicks from last time or the hold-through rule say so
    int unsureDelay() { return settingInt("unsure-delay"); }  // out of time: the mod's better tick wins if it's this close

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
        int scan = 0;            // recheck: ticks from now already known to doom you
        bool scanTap = false;    // recheck: that was worked out for a tap
        bool nothing = false;    // fixed tick: nothing saves you, there the press at least changes nothing
        int nothingIn = 0;       // recheck: ticks until that tick, 0 = there is none
        bool cubeRule = false;   // the pending input uses the cube rule
        bool rescued = false;    // the mod let go for you while you still hold
        int holdOkUntil = 0;     // rescue check: holding is known safe until this tick
        int holdSerial = -1;     // ... as long as the button hasn't changed since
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
    struct Prediction {
        GJBaseGameLayer* layer = nullptr;
        int serial = -1;
        int start = 0;
        std::vector<CCPoint> pos;
        int firstOff = -1;
        int death = INT_MAX;
        std::string killer;
        bool reported = false;
        bool done = false;
    };
    // Tallies for the debug log.
    struct Stats {
        int predictions = 0;
        int matched = 0;      // stayed within 1 unit for 10+ ticks
        int offAt1 = 0;       // off by the first tick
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
    std::string g_settingsLine;
    long long g_frameUsedUs = 0; // re-check look-ahead spent this frame
    long long g_takeoverUs = 0;  // spent by Wave Spam and Straight Fly lately, see kSpamTickUs
    std::string g_lastWhy;       // debug: the last decision

    // Your own clicks (when you made them, not when the mod sent them), for
    // guessing when the next one comes.
    struct Clicks {
        std::vector<int> t;
        unsigned held = 0; // one bit per wave input, newest first: did it have to wait? Kept over deaths.
        void addHeld(bool h) { held = held << 1 | (h ? 1u : 0u); }
        bool oftenEarly() const { return std::popcount(held & 63u) >= 2; } // 2 of the last 6
        // The last input is the first one in a while.
        bool rested() const { return t.size() < 2 || t.back() - t[t.size() - 2] > kRested; } // the same after a real pause
        bool fresh() const { return t.size() < 2 || t.back() - t[t.size() - 2] > kFresh; }
        static constexpr int kFresh = 30, kRested = 60;
        void add(int tick, float x = -1.f, bool down = false, int state = 0) {
            if (!t.empty() && tick < t.back()) t.clear();
            if (x >= 0) {
                int const g = t.empty() ? INT_MAX : tick - t.back();
                if (!now.empty() && g <= kSlowest) now.back().gap = g;
                now.push_back({x, down, 0, state});
            }
            t.push_back(tick);
            if (t.size() > 5) t.erase(t.begin());
        }
        // How long this input will last if you go on as you did, and the one
        // after it: as long as the last two of their kind. The last entry is
        // the input that's being decided. 0 = not known.
        std::pair<int, int> lengths() const {
            size_t const n = t.size();
            return n < 3 ? std::pair{0, 0} : std::pair{t[n - 2] - t[n - 3], t[n - 1] - t[n - 2]};
        }
        // Your rhythm: how many ticks after this click the next one usually
        // comes, or 0 when your last gaps were too uneven to say. Presses and
        // releases can have different lengths, so the gap two back (the same
        // kind as the one coming up) counts double.
        int usualIf(int tick) const { Clicks c = *this; c.add(tick); return c.usual(); }
        int usual() const {
            int n = static_cast<int>(t.size());
            if (n < 3) return 0;
            int lo = INT_MAX, hi = 0, sum = 0, cnt = 0;
            for (int i = std::max(1, n - 3); i < n; ++i) { int g = t[i] - t[i - 1]; lo = std::min(lo, g); hi = std::max(hi, g); sum += g; ++cnt; }
            if (lo <= 0 || hi > 90 || hi * 10 > lo * 17 + 40) return 0;
            sum += t[n - 2] - t[n - 3];
            return std::max(1, sum / (cnt + 1));
        }
        // Where you clicked in this try and in the ones before it. The first
        // click of a spam looks just like an early click for one opening, and
        // a good click just like an early one. But where you clicked in a try
        // that got past this spot tells them apart. (Three agents debated
        // this on Dec 23: 3 to 0 for keeping it.)
        struct Place {
            float x; bool down;
            int gap;             // how soon the next click came, 0 = not soon
            int state;           // your speed, size and gravity: the same spot flown another way is another spot
            float land = -1.f, y = 0.f; // where the game got it
            bool good = false;   // you got well past it
        };
        std::vector<Place> now, before; // before: by place, the latest try that got past it
        struct Held { float land, until; };
        std::vector<Held> trusted; // clicks of this try that waited because of an earlier one, and how far that should have got you
        float at = 0.f;         // where you are
        void sent(bool down, float x, float y) {
            for (auto p = now.rbegin(); p != now.rend(); ++p)
                if (p->down == down) { if (p->land < 0) { p->land = x; p->y = y; } return; }
        }
        void newTry() {
            t.clear();
            // Going by an old click and crashing anyway: that one doesn't help
            // you any more, so the normal rules decide there from now on.
            for (auto const& h : trusted)
                if (at < h.until)
                    for (auto& p : before)
                        if (std::abs(p.land - h.land) < kForget) p.good = false;
            trusted.clear();
            if (!now.empty() && now.back().gap == 0) now.pop_back(); // you crashed before the next one, maybe
            if (now.empty()) return;
            float const sure = at - kWellPast;
            for (auto& p : now) p.good = p.land >= 0 && p.land < sure;
            // A longer try still knows the way on from where this one ended.
            bool ahead = false;
            for (auto const& p : before) ahead |= p.good && p.x > sure;
            std::vector<Place> all;
            for (auto const& p : now) if (p.good || !ahead) all.push_back(p);
            float const from = !ahead ? now.back().x + kSamePlace : std::max(sure, all.empty() ? 0.f : all.back().x);
            for (auto const& p : before) if (p.x > from) all.push_back(p);
            now.clear();
            before = std::move(all);
            if (before.size() > kMostPlaces) before.erase(before.begin(), before.end() - kMostPlaces);
        }
        // The same input in the last try that got well past here, and the (up
        // to 3) ones after it. n = 0: not known.
        struct Way { float land = 0.f; std::array<float, 3> next{}; size_t n = 0; };
        // `height(x)`: how high you are there if you don't click. The same place
        // in the level at another height is another click.
        Way way(bool down, float x, int state, float reach, auto&& height) const {
            size_t found = before.size();
            for (size_t i = 0; i < before.size(); ++i) {
                auto const& p = before[i];
                if (!p.good || p.down != down || p.state != state || std::abs(p.land - x) >= reach || std::abs(p.y - height(p.land)) > kSameHeight) continue;
                reach = std::abs(p.land - x);
                found = i;
            }
            Way w;
            if (found == before.size()) return w;
            w.land = before[found].land;
            for (size_t i = found + 1; i < before.size() && w.n < w.next.size() && before[i].land > 0 && (w.n == 0 || before[i].land > w.next[w.n - 1]); ++i)
                w.next[w.n++] = before[i].land;
            return w;
        }
        static constexpr float kSamePlace = 30.f, kSameHeight = 30.f;
        static constexpr float kWellPast = 60.f; // a good click isn't followed by a crash this close
        static constexpr float kForget = 12.f;
        static constexpr size_t kMostPlaces = 4000;
        static constexpr int kSlowest = 30;
    };
    Clicks g_clicks;
    std::string g_clicksLevel; // the level those places are in

    // ---- Wave Spam and Straight Fly (off by default) ----------------------------
    // The only places where the mod presses and lets go for you, and only to
    // save you. While you spam in wave, or tap to keep a ship level, your
    // clicks go through as you make them for as long as anything could still
    // save you after them (Nathan: never take control of something that would
    // survive). Only when staying as you are for longer would lose the last way
    // out does the mod change the button. Your next click gives it back.
    constexpr int kSpamStart = 3;      // this many inputs in a row, each within kSpamRhythm ticks of the last, is a spam
    constexpr int kSpamRhythm = 26;    // Wave Spam: a corridor one block high takes 23 ticks from wall to wall at normal speed
    constexpr int kSpamPatience = 10;  // you've stopped if nothing comes for one and a half of your gaps and this
    constexpr int kSpamBeatLook = 72;  // a steady rhythm works if it gets this far
    constexpr int kSpamReach = 40;     // latest next click tried, in ticks from now
    constexpr int kSpamShift = 3;      // your rhythm, started a bit sooner or later
    constexpr int kSpamAgain = 8;      // nothing to do for a while: look again after this
    constexpr int kSpamAhead = 5;      // your button is fine for now if it can stay this long; then looks again
    constexpr long long kSpamLookUs = 800, kSpamTickUs = 200; // time to look: this much at most, and it comes back this much a tick (Nathan: 5 ms each tick was extremely laggy)
    constexpr int kDeadEndLook = 300; // spamming on leads nowhere if it always ends at the same spot within this many ticks
    constexpr int kDeadEndPast = 10;  // the other way must get this much further
    constexpr int kDeadEndAgain = 24; // how often it looks for one
    constexpr int kDeadEndBack = 20;  // no clicks may get past it from this many ticks before it
    constexpr int kDropStraight = 30; // the way out goes straight for this long at least
    constexpr long long kDeadEndUs = 250; // only looked for when the rest took no longer than this
    constexpr int kDropTurn = 12;     // on the way out: your next input must go straight for this long
    constexpr int kLastChance = 72;   // how far ahead another way out may come
    constexpr int kDropLook = 48;     // you stopped spamming: staying with your button must last this long
    constexpr int kFlyRhythm = 60;     // ship: taps up to this far apart
    constexpr int kFlySoon = 36, kFlySoonest = 32; // ship: it steps in only for a crash this close, further on you still have time. The second: when you're climbing or diving
    constexpr int kShipNext = 8;       // ship: your next click comes this many ticks after this one, at least
    constexpr int kFlySilence = 120;   // it only acts when you'd crash, so it can go on watching this long after your last input
    constexpr float kFlyRange = 24.f;  // ship: flying level = no more up and down than this over those inputs (30 is a block)
    constexpr float kFlyDrift = 8.f;   // and no further than this from the first of them to the last: more is climbing or diving
    constexpr int kFlyLook = 120, kFlyAgain = 6; // ticks it must get through at a height, how often it checks
    constexpr float kFlySteps[] = {0, 2, 4, 7, 11, 17, 26, 40}; // how much higher and lower than that it tries
    struct AutoSpam {
        bool ship = false;     // Straight Fly, not Wave Spam
        std::vector<int> mine; // when your last inputs came
        std::vector<float> at; // and how high you were
        float home = 0, height = 0; // ship: the height you flew at, the one the mod flies at
        bool on = false;       // it's a spam: the mod watches
        bool mod = false;      // the mod changed the button and you haven't clicked since
        int gap = 0;           // your rhythm: ticks between two inputs
        int flipped = 0;       // when the button last changed in the game
        int wait = -1;         // ticks until it changes, -1 = not worked out
        int look = 0;          // ticks until the mod looks again, when no change is needed
        bool close = false;    // the last look found no way on a few ticks later
        int wall = 0;          // wave: the tick a dead end stops you on if you spam on, 0 = none known
        int wallAt = 0;        // when that was last checked
        bool leaving = false;  // the mod took the last way out before the wall
        int notWall = 0;       // a crash then that some clicks do get past
        int lucky = 0;         // ship: which of the heights worked last, tried first
        void stop() { *this = AutoSpam{}; }
        // One of your inputs. True once it's a spam.
        bool add(int tick, float y, int most) {
            if (!mine.empty() && (tick < mine.back() || tick - mine.back() > most) && !on) { mine.clear(); at.clear(); }
            mine.push_back(tick);
            at.push_back(y);
            if (static_cast<int>(mine.size()) > kSpamStart) { mine.erase(mine.begin()); at.erase(at.begin()); }
            if (static_cast<int>(mine.size()) < kSpamStart) return false;
            gap = std::clamp((mine.back() - mine.front() + (kSpamStart - 1) / 2) / (kSpamStart - 1), 2, most);
            return true;
        }
        float up() const { return *std::max_element(at.begin(), at.end()) - *std::min_element(at.begin(), at.end()); }
        bool level() const { return up() <= kFlyRange && std::abs(at.back() - at.front()) <= kFlyDrift; }
        bool over(int tick) const { return mine.empty() || tick < mine.back() || tick - mine.back() > std::max(gap * 3 / 2, ship ? kFlySilence : 0) + kSpamPatience; }
    };
    AutoSpam g_spam;

    // Let Go for You (off by default, Nathan): you hold in wave and that would
    // crash. The mod lets go on the last tick that still gets you away.
    constexpr int kLetGoLook = 16;    // it looks this many ticks ahead for a crash
    constexpr int kLetGoNext = 48;    // it waits longer if your next click could still save you after it, for this many ticks
    constexpr int kLetGoLasts = 24;   // letting go must last this long to be a way out; if nothing does, what lasts longest

    // ---- situations worth asking about ------------------------------------------
    // Nathan's interview: the log should always look for cases the rules
    // don't settle, so they can become new questions. One line each, with
    // how it ended. Not many per level, and one per kind and spot.
    struct Moment {
        std::string text;
        int tick = -1;
    };
    Moment g_moment;
    std::unordered_set<std::string> g_momentsSeen;
    constexpr size_t kMostMoments = 80;
    constexpr int kMomentEnd = 240; // alive this long after it: it ended well
    void endMoment(std::string const& how) {
        if (g_moment.tick < 0) return;
        plog::info("PIB case: {} -> {}", g_moment.text, how);
        g_moment = Moment{};
    }

    // At the start of a level, and again when you changed something.
    void logSettings(bool always) {
        std::string const now = fmt::format("PIB settings: mod {}, buffer window {}, wave spam {}, straight fly {}, let go for you {}, shortest wave click {}{}, holding on wins {}, far gap {}, first spam click {}, remembers clicks {}, shift fast spam {}, unsure delay {}, longest wave wait {}",
            enabled() ? "on" : "off", windowTicks(), setting<bool>("wave-spam") ? "on" : "off", setting<bool>("ship-straight-fly") ? "on" : "off", setting<bool>("wave-let-go") ? "on" : "off", waveClickLimit(), setting<bool>("limit-all-modes") ? " (every mode)" : "", setting<bool>("hold-through") ? "on" : "off",
                farGap(), setting<bool>("spam-first-click") ? "on" : "off", setting<bool>("remember-clicks") ? "on" : "off", setting<bool>("shift-fast-spam") ? "on" : "off", unsureDelay(), mostWait());
        if (std::exchange(g_settingsLine, now) != now || always) plog::info("{}", now);
    }

    void clearState() {
        if (!setting<bool>("remember-clicks")) g_clicks.now.clear(), g_clicks.before.clear();
        g_clicks.newTry();
        g_spam.stop();
        endMoment("the attempt ended");
        ++g_inputSerial; // the debug graph starts over
        for (auto& b : g_buf) {
            b.pending = false; b.recheck = false; b.rescued = false;
            b.changedThisTick = false; b.holdOkUntil = 0;
        }
    }

    bool isCube(PlayerObject* p) { return !p->m_isShip && !p->m_isDart && !p->m_isRobot && !p->m_isBall && !p->m_isBird && !p->m_isSpider && !p->m_isSwing; }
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
    struct Verdicts { int yours = 0, held = 0, mod = 0, unknown = 0, beyond = 0; } g_verdicts;

    // At a real death: what the hidden player predicted at your last input,
    // and where its path first left yours. Same death tick = the simulation
    // was right and the click's later path (e.g. a release) wasn't foreseen.
    std::string predNote(GJBaseGameLayer* layer) {
        auto& pr = g_pred;
        if (pr.layer != layer || pr.serial != g_inputSerial) return " [no prediction from your last input]";
        int rel = g_tick - pr.start;
        std::string d = pr.death == INT_MAX ? "no crash within the predicted stretch" : fmt::format("crash predicted {} ticks after it", pr.death);
        std::string off = pr.firstOff < 0 ? "path matched until the end" : pr.firstOff >= 1000 ? "path matched all the way" :
            fmt::format("path left yours {} ticks after it", pr.firstOff);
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
                best = std::max(best, R[i]);
            if (hold >= 0 && hold < static_cast<int>(R.size())) {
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
        g_decNote.clear(); g_decRooms.clear();
        return r;
    }

    void note(std::string why) {
        // v2.1.53: holds and orb decisions are always logged, so a log from a
        // normal run (Debug Graph off) can still explain them. v2.1.54: the
        // decision is also always remembered, so death verdicts work with
        // Debug Graph off (117 of ~530 deaths were UNKNOWN for that reason).
        if (debugGraph() || why.find("held") != std::string::npos || why.find("orb") != std::string::npos)
            plog::info("PIB: {}", why);
        g_decNote = why; g_decTick = g_tick; g_decSerial = g_inputSerial; g_decRooms.clear();
        g_lastWhy = std::move(why);
    }

    // Always-on, tiny summary of how the mod behaves in real play (logged
    // every ~10 s of play while inputs happen), so one playtest's log shows
    // how often decisions were held, and how often the look-ahead ran out of
    // time and the mod had to fall back to your own timing.
    enum WaveCase { WaveSent, WaveFew, WaveEdge, WaveOneGo, WaveUnsure, WaveSpam };
    struct Tally {
        int decisions = 0, sentNow = 0, held = 0, outOfTime = 0;
        long long heldTicks = 0, totalUs = 0, maxUs = 0;
        int recheckSkipped = 0, recheckUnknown = 0, rescues = 0;
        long long stepsTotal = 0, stepsMax = 0;
        // "No way out" verdicts that were sent through, checked against what
        // really happened: did you live through the whole look-ahead?
        int doomed = 0, doomedSurvived = 0, doomedDied = 0, doomedFar = 0;
        int dashHeld = 0;
        int orbTaps = 0; // presses that waited until they reached an orb
        int wave[6] = {}; // by WaveCase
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
            "dash releases held {}; wave: sent as pressed {}, held for your next click {}, held past an edge {}, held for one long go {}, unsure {}, held for the start of a spam {}; by mode:{}",
            t.decisions, t.sentNow, t.held, t.held ? double(t.heldTicks) / t.held : 0.0, t.outOfTime,
            t.decisions ? t.totalUs / t.decisions : 0, t.maxUs, t.recheckSkipped, t.recheckUnknown,
            t.rescues, t.decisions ? t.stepsTotal / t.decisions : 0, t.stepsMax, t.doomed, t.doomedFar,
            t.doomedSurvived, t.doomedDied, t.dpExactNo, t.dpOverrides, t.dpUnsure,
            t.dashHeld, t.wave[WaveSent], t.wave[WaveFew], t.wave[WaveEdge], t.wave[WaveOneGo], t.wave[WaveUnsure], t.wave[WaveSpam], modes);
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
            std::string checks;
            for (int i = 0; i < fast::kModes; ++i)
                if (fast::checked[i]) checks += fmt::format(" {} {} of {}{};", fast::modeNames[i], fast::differed[i], fast::checked[i], fast::off[i] ? " (switched off)" : "");
            plog::info("PIB quick ticks: {} quick, {} by the game's code; self-check, how many differed:{}{}", fast::quickTicks, fast::fullTicks, checks,
                fast::report[0] ? std::string(" first difference: ") + fast::report : std::string());
            plog::info("PIB log cost: {}", plog::takeStats());
            plog::info("PIB death verdicts so far: yours {}, held {}, mod {}, beyond look-ahead {}, unknown {}", g_verdicts.yours, g_verdicts.held, g_verdicts.mod, g_verdicts.beyond, g_verdicts.unknown);
            prof::reset();
        }
        t = Tally{};
        t.lastLogTick = g_tick;
    }
}

namespace {
    // ---- rules --------------------------------------------------------------------
    // Ship and robot releases. Nathan's tight-gap rule (v2.1.11). An input that survives on its own
    // through the look-ahead goes through. One that survives only with more
    // inputs soon after (dark green) is held when there's a later run of
    // ticks where one input alone gets past the spot it would crash at, and
    // either that run is tight (8 ticks or fewer) or the input now would
    // crash within 8 ticks. Then it goes on the first tick of that run
    // (blue on the Debug Graph). Otherwise your timing wins.
    constexpr int kOrbTap = 36;        // a tap this far (0.15 s) before an orb still hits it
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
    // Wave rule (v2.2.0), tuned with tests/play.cpp.
    constexpr int kWaveCheck = 120;   // before a wave input waits: ticks looked ahead for a dead end it would lead into
    constexpr int kFarLook = 150;     // a hold that gets through is looked at for this long too
    constexpr int kWaveLook = 78;      // ticks looked ahead; lasting that long counts as getting through
constexpr int kNextSoonest = 13;   // fast spam, Shift Fast Spam on: a next click sooner than this isn't counted on
    constexpr int kPastFirstWait = 4;  // after a wait up to this, go one tick past the first one that works
    constexpr int kFastRhythm = 18, kNextSoonestFast = 6; // fast spam: a usual gap up to this. With that setting off, this soon counts
    constexpr int kFastest = 8;        // ... and the very fast ones: a click waits for a quarter of that at most
    constexpr int kOwnSpam = 16;      // a click every so many ticks or fewer: a wait must make the spam itself last longer
    constexpr int kOwnSpamLook = 72;  // ... looked at for this many ticks
    constexpr int kSpamSpare = 2;      // ... and how close to a wall it turns
    constexpr int kBeatMin = 3, kBeatLook = 48; // spam corridors: fastest clicks tried, ticks they must last
    constexpr int kLongDelay = 12, kFewClicks = 3; // what the log calls a long delay / hardly any next click
    constexpr long long kNudgeUs = 1500; // extra time to look at the next ticks when unsure
    constexpr int kTinyWait = 5, kTinyNear = 60; // a wait this short is worth it for a little more room, if you crash this soon
    constexpr int kTinyJump = 4;       // the room must grow this much in one tick: along a flat wall it only creeps
    constexpr int kSteadyGaps = 2, kSteadyLook = 72; // this many rhythms must work for this long to count as a corridor to spam through
    constexpr int kUnsureWait = 3;     // ... and this, where your clicks from last time say nothing clear
    constexpr int kNextLikely = 10;    // you hardly click again sooner than this after a click that isn't part of a fast spam
    // Going by where you clicked last time:
    constexpr int kWayNear = 20;       // it was the same click if it's this close (ticks)
    constexpr int kWayLook = 90;       // and it must get you this far
    constexpr int kWayWait = 16, kWayPast = 3; // longest wait, also counted from where that click went last time
    constexpr int kWaySure = 5, kWayFair = 3, kWayGain = 2; // of 5 timings of your next click: enough to send or wait for / to send / that a wait must win
    constexpr int kNextNeed = 20;      // a next click works if you live this long after it
    constexpr int kNextEnough = 10;    // this many ticks that work are plenty for a person
    constexpr int kNextGain = 3;       // a move must win at least this many
    constexpr int kEdgeJump = 10;      // a crash moving this much further in one tick is an edge
    constexpr int kEdgeOnward = 4;     // a second edge this close behind the first one is worth the extra ticks
    constexpr int kEdgeRoom = 20;      // past the edge you must last this long
    constexpr int kEdgeRoomSoon = 10;  // the same when you're about to crash: 19 ticks beat none
    constexpr int kSoonCrash = 24;     // "soon": crash within this, or before your usual next click
    constexpr int kEdgeHoldFar = 8, kEdgeHoldEarly = 12; // longest wait when the crash is further off, normally / for early clickers
    constexpr int kEdgeHoldThrough = 12; // the same for a tick that lasts the whole look-ahead
    constexpr int kEdgeGain = 12, kEdgeGainFar = 24, kEdgeGainThrough = 16; // ticks a move must win
    constexpr int kRhythmSpare = 8, kRhythmSpareEarly = 20; // your click lasts this much past your usual next one: leave it
    constexpr int kSpamGap = 30;       // clicks closer together than this are spam: no extra reach
    constexpr int kPastPortal = 300; // a portal out of the wave leads somewhere if you can get on this long
    constexpr long long kWaveSoftUs = 20000, kWaveHardUs = 30000; // wave look-ahead time limits
    constexpr int kDpHorizon = 30;   // exact search: ticks to live after the input
    constexpr size_t kDpCap = 16;    // exact search: different paths kept per tick
    constexpr int kReachH = 96;       // reach search: ticks to stay alive after the window (0.4 s)
    constexpr size_t kReachCap = 48;  // reach search: different paths kept per tick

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
}

class $modify(PIBGameLayer, GJBaseGameLayer) {
    PlayerObject* playerFor(int idx) { return idx == 0 ? m_player1 : m_player2; }

    void trackMovers() {
        if (!verboseLog() || !m_objects || static_cast<GJBaseGameLayer*>(PlayLayer::get()) != this) return;
        if (g_moversLayer != this || g_moversCount != static_cast<int>(m_objects->count())) {
            g_movers.clear();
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
            plog::info("PIB hazards: {} in the level, {} belong to a group (a trigger may move them)", haz, g_movers.size());
            return;
        }
        if (g_movers.empty() || !m_player1) return;
        float px = m_player1->getPositionX();
        // v2.1.61 (log-only): every tick, the 3 closest grouped hazards that have ever
        // moved 1.5+ units and are within 150 units of you. Lets Claude fit the swing
        // (period, phase, amplitude) of a hazard like 1734 offline. Max 6000 lines.
        if (g_swingLogs < 6000) {
            struct Near { float d; GameObject* o; float x, y; };
            Near best[3]; int nb = 0;
            for (auto& m : g_movers) {
                auto pos = m.o->getPosition();
                if (std::fabs(pos.x - m.sx) + std::fabs(pos.y - m.sy) > 8.f) m.everMoved = true;
                if (!m.everMoved) continue;
                float d = std::fabs(pos.x - px) + std::fabs(pos.y - m_player1->getPositionY());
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
                plog::info("PIB swing t{} px{:.0f},{:.0f}{}", g_tick, px, m_player1->getPositionY(), line);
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

    // A situation the rules don't settle (see Moment).
    void moment(char const* kind, PlayerObject* p, std::string const& what) {
        if (!setting<bool>("find-cases") || g_momentsSeen.size() >= kMostMoments) return;
        if (!g_momentsSeen.insert(fmt::format("{} {} {:.0f}", kind, modeName(p), p->getPositionX() / 30.f)).second) return;
        endMoment(fmt::format("still alive {} ticks later", g_tick - g_moment.tick));
        g_moment.text = fmt::format("[{}] {} at {:.0f},{:.0f} in \"{}\", speed {:.2f}, size {:.2f}, window {}: {}", kind, modeName(p),
            p->getPositionX(), p->getPositionY(), m_level ? std::string(m_level->m_levelName) : std::string("?"), p->m_playerSpeed, p->m_vehicleSize, windowTicks(), what);
        g_moment.tick = g_tick;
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
        look::defaultGap = waveClickLimit();
        look::defaultLimitAll = setting<bool>("limit-all-modes");
        if (g_layer != this) {
            for (auto& b : g_buf) b = Buf{};
            look::releaseSnaps();
            sim::destroy();
            sim::portalsOf = nullptr;
            g_layer = this;
        }
    }

    void send(int idx, bool target) {
        auto& b = g_buf[idx];
        b.pending = false;
        b.recheck = false;
        b.holdOkUntil = 0;
        if (idx == 0 && m_player1) g_clicks.sent(target, m_player1->getPositionX(), m_player1->getPositionY());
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
        b.nothing = false;
        b.nothingIn = 0;
    }

    // You let go while the press waits. In cube-like modes your release
    // follows on the next tick, so the click is a tap. In robot and ship the
    // release gets its own tick, so the press can still be a long one.
    static bool asTap(Buf const& b, PlayerObject* p) {
        return !b.realHeld && !p->m_isRobot && !p->m_isShip;
    }

    // `scan`: how many ticks from now on are already known to doom you.
    void startRecheck(int idx, bool target, int left, int scan = 0) {
        auto& b = g_buf[idx];
        b.pending = true;
        b.recheck = true;
        b.target = target;
        b.left = left;
        b.leftStart = left;
        b.nothingIn = 0;
        b.scan = scan;
        b.scanTap = asTap(b, playerFor(idx));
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
        bool const caughtUp = std::exchange(b.rescued, false) && !down; // the mod had let go for you, now you did
        if (idx == 0 && takeoverInput(p)) return;
        if (caughtUp) { g_clicks.add(g_tick, p->getPositionX(), false, stateOf(p)); return; } // still part of your rhythm
        if (b.pending) {
            if (b.target == down) return; // already on its way
            if (b.target && !down) {
                // A tap while the press waits: the press still lands on its
                // tick, then the release is timed. Under the cube rule the
                // press is re-checked as a tap from now on.
                if (b.cubeRule && !b.recheck && asTap(b, p)) {
                    int const at = b.nothing ? b.wait : 0; // still where it goes if nothing better turns up
                    startRecheck(idx, true, std::max(1, b.left));
                    b.nothingIn = at;
                }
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

    // ---- Let Go for You ---------------------------------------------------------
    // Once a tick while you hold in wave. True if the mod let go. It stays let
    // go until you press again.
    bool letGoTick(int idx, PlayerObject* p) {
        auto& b = g_buf[idx];
        if (!b.realHeld || !b.gdHeld || !p->m_isDart || p->m_isDashing || !setting<bool>("wave-let-go")) return false;
        if (b.holdSerial == g_inputSerial && g_tick < b.holdOkUntil) return false;
        b.holdSerial = g_inputSerial;
        b.holdOkUntil = g_tick + 1;
        if (!takeoverClock()) return false;
        struct End { ~End() { takeoverClockEnd(); } } end;
        look::Engine e(this, p, true, kLetGoLook, kLetGoLasts);
        if (!e.ok) return false;
        if (e.baseDeath > kLetGoLook) return false;
        int const crash = e.baseDeath;
        int best = -1, lasts = crash;
        bool away = false;
        for (int d = crash; d >= 0 && !away; --d) {
            int const r = e.room(d, false);
            if (r < 0) break; // out of time
            away = r == kSurvived || r >= kLetGoLasts;
            if (away || d + r > lasts) { lasts = d + r; best = d; }
        }
        if (away && best > 0) return false;
        // Letting go later doesn't last, but if your next click can still save
        // you after it, holding on is fine.
        e.horizon = kLetGoNext;
        for (int d = 1; d <= crash && !sim::overBudget(); ++d) if (e.savable(d, false) == Res::Yes) return false;
        if (best < 0) return false; // letting go doesn't help
        if (best > 0 && (sim::overBudget() || e.savable(0, false) != Res::Yes)) return false;
        note(fmt::format("wave: the mod lets go for you, holding on would crash in {} ticks", crash));
        setGame(false, idx);
        b.changedThisTick = true;
        b.rescued = true;
        ++g_tally.rescues;
        return true;
    }

    // ---- Wave Spam and Straight Fly --------------------------------------------
    bool takeoverFits(PlayerObject* p) {
        if (p->m_isDashing || m_gameState.m_isDualMode) return false;
        return p->m_isDart ? setting<bool>("wave-spam") : p->m_isShip && setting<bool>("ship-straight-fly");
    }

    // Is there a way on if the button changes on tick d? The mod does the
    // clicking from there, so any clicks count.
    bool wayOn(look::Engine& e, int d) {
        auto& a = g_spam;
        if (d < 0 || d > e.baseEnd || sim::overBudget()) return false;
        bool const target = !g_buf[0].gdHeld;
        if (!a.ship) {
            // Your own rhythm first, then an even one, then any clicks.
            size_t const n = a.mine.size();
            int const one = n < 3 ? a.gap : a.mine[n - 1] - a.mine[n - 2], two = n < 3 ? a.gap : a.mine[n - 2] - a.mine[n - 3];
            return e.rhythm(d, target, one, two, kSpamBeatLook) > 0 || e.rhythm(d, target, two, one, kSpamBeatLook) > 0
                || e.beat(d, target, a.gap, a.gap, kSpamBeatLook) > 0
                || e.bounce(d, target, 2, kWaveCheck) > 0 || e.bounce(d, target, 1, kWaveCheck) > 0 || e.bounce(d, target, 4, kWaveCheck) > 0
                || e.savable(d, target) == Res::Yes;
        }
        return levelOn(e, d, target) || (!sim::overBudget() && e.savable(d, target) == Res::Yes); // not only level ones
    }

    // Nathan: a corridor can end in a wall, with a gap in the floor before it
    // that you have to drop through. So: follow the corridor until that
    // crashes, and check that no clicks at all get past that spot.
    void findWall(look::Engine& e) {
        auto& a = g_spam;
        if (a.ship || a.wall || g_tick - a.wallAt < kDeadEndAgain || sim::elapsedUs() > kDeadEndUs) return;
        sim::softDeadline = sim::hardDeadline;
        a.wallAt = g_tick;
        for (bool on : {g_buf[0].gdHeld, !g_buf[0].gdHeld}) {
            int const end = e.follow(on, kDeadEndLook);
            if (end < 0) { a.wallAt -= kDeadEndAgain * 2 / 3; return; } // no time: try again soon
            if (end == kDeadEndLook || end < 2 * kDeadEndBack) continue;
            Res const past = std::abs(g_tick + end - a.notWall) <= 2 ? Res::Yes : e.pastEnd(end, kDeadEndBack, 4);
            if (past == Res::Unknown) { a.wallAt -= kDeadEndAgain * 2 / 3; return; }
            if (past == Res::Yes) { a.notWall = g_tick + end; continue; }
            a.wall = g_tick + end;
            a.leaving = false;
            plog::info("PIB: spamming on ends at a wall in {} ticks", end);
            return;
        }
    }

    // Does this get past the wall: straight on with the button going to `on`
    // on tick d, no change for a while?
    bool pastWall(look::Engine& e, int d, bool on) {
        int const len = g_spam.wall + kDeadEndPast - g_tick - d;
        return g_spam.wall && len > 0 && d >= 0 && d <= e.baseEnd && !sim::overBudget() && e.bounce(d, on, 2, len, nullptr, kDropStraight) > 0;
    }

    // Ship: does flying level get through, with the button going to `on` on
    // tick d? `a.lucky` = the height that worked last.
    bool levelOn(look::Engine& e, int d, bool on, bool quick = false, int stay = 0) {
        auto& a = g_spam;
        int const since = on == g_buf[0].gdHeld ? g_tick - a.flipped + d : -stay; // `stay`: it can't change again for that long
        int const soon = a.level() ? kFlySoon : kFlySoonest;
        auto lasts = [&](int k) { // 0 = the height you fly at, then a step up, a step down, ...
            float const y = a.home + (k % 2 ? 1.f : -1.f) * kFlySteps[(k + 1) / 2];
            return e.fly(d, on, y, since, soon) >= soon;
        };
        if (lasts(a.lucky)) return true;
        if (quick) return false;
        for (int k = 0; k < 2 * std::ssize(kFlySteps) - 1 && !sim::overBudget(); ++k)
            if (k != a.lucky && lasts(k)) { a.lucky = k; return true; }
        return false;
    }

    // Starts the clock for one look, or false if there's no time to spend yet.
    bool takeoverClock() {
        long long const left = kSpamLookUs - g_takeoverUs;
        if (left < kSpamTickUs) return false;
        sim::startClock(left * 3 / 4, left);
        return true;
    }
    static void takeoverClockEnd() { g_takeoverUs += sim::elapsedUs(); }

    // The button changes in the game, by you or by the mod.
    void takeoverSend() {
        auto& a = g_spam;
        send(0, !g_buf[0].gdHeld);
        a.flipped = g_tick;
        a.wait = -1;
        a.look = 0;
        bool const mod = g_buf[0].gdHeld != g_buf[0].realHeld;
        if (mod && !a.mod) {
            a.height = a.home;
            plog::info("PIB: {} steps in, your clicks would crash here", a.ship ? "Straight Fly" : "Wave Spam");
        }
        a.mod = mod;
    }

    // Your input in wave or ship. True if it's part of a spam the mod watches.
    bool takeoverInput(PlayerObject* p) {
        auto& a = g_spam;
        if (!takeoverFits(p) || a.ship != p->m_isShip) a.stop();
        if (!takeoverFits(p)) return false;
        a.ship = p->m_isShip;
        auto& b = g_buf[0];
        bool const enough = a.add(g_tick, p->getPositionY(), a.ship ? kFlyRhythm : kSpamRhythm);
        if (a.mod) a.at.assign(a.at.size(), p->getPositionY()); // those heights were the mod's
        if (!a.on) {
            if (!enough) return false;
            a.on = true;
            a.flipped = g_tick - look::kSteerRest;
            b.pending = false;
            b.recheck = false;
            plog::info("PIB: {} watches your clicks", a.ship ? "Straight Fly" : "Wave Spam");
        }
        // The height to keep if your clicks would crash: the one you were
        // flying at, or where you are if you're climbing or diving.
        if (a.ship && !a.mod) a.home = a.level() ? std::accumulate(a.at.begin(), a.at.end(), 0.f) / static_cast<float>(a.at.size()) : p->getPositionY();
        a.mod = false;
        a.wait = -1;
        a.look = 0;
        if (b.realHeld == b.gdHeld) return true; // the mod was there first, or you took it back
        if (!takeoverClock()) { takeoverSend(); return true; }
        int const most = std::min(windowTicks(), kSpamReach);
        look::Engine e(this, p, b.gdHeld, most, a.ship ? kFlyLook : kWaveCheck);
        e.waveGap = 2;
        int d = 0;
        // Ship: your click is fine if the mod could still keep the ship level
        // after it, or if some next click of yours works that isn't too quick.
        if (a.ship && e.ok && !levelOn(e, 0, !b.gdHeld, false, 2) && e.savable(0, !b.gdHeld, false, kShipNext) != Res::Yes) {
            // This would crash. The mod keeps the ship level instead, if that
            // works: with the button as it still is in the game.
            sim::softDeadline = sim::hardDeadline;
            bool const saved = levelOn(e, 0, b.gdHeld);
            takeoverClockEnd();
            if (!saved) { takeoverSend(); return true; }
            a.mod = true;
            a.height = a.home;
            plog::info("PIB: Straight Fly steps in, your clicks would crash here");
            return true;
        }
        if (e.ok && a.wall > g_tick && pastWall(e, 0, b.gdHeld) && (a.leaving || e.laterWay(0, 0, a.gap, kLastChance, kDropStraight, a.wall + kDeadEndPast - g_tick) != 1)) {
            // You're on the last way out before a dead end. This waits until
            // it doesn't bring you back in there.
            sim::softDeadline = sim::hardDeadline;
            int const lastTick = std::min(most, e.baseEnd), len = a.wall + kDeadEndPast - g_tick;
            while (d < lastTick && !sim::overBudget() && e.bounce(d, !b.gdHeld, 2, len - d, nullptr, kDropTurn) <= 0) ++d;
            takeoverClockEnd();
            if (d == 0) takeoverSend(); else a.wait = d;
            return true;
        }
        while (e.ok && d <= most && !sim::overBudget() && !wayOn(e, d)) ++d;
        bool const sure = e.ok && d > 0 && d <= most && !sim::overBudget();
        takeoverClockEnd();
        if (!sure) takeoverSend();
        else a.wait = d;
        return true;
    }

    // Once a tick while it's on. False when it's over: the button then goes
    // back to where you have it.
    bool takeoverTick(PlayerObject* p) {
        auto& a = g_spam;
        if (!a.on) return false;
        bool const fits = takeoverFits(p) && a.ship == p->m_isShip;
        if (!fits || a.over(g_tick)) {
            plog::info("PIB: {} stops, {}", a.ship ? "Straight Fly" : "Wave Spam", fits ? "you stopped clicking" : "the part is over");
            a.stop();
            return false;
        }
        if (a.mod && a.ship) { flyLevel(p); return true; }
        if (a.look > 0 && --a.look > 0) return true;
        if (a.wait < 0) { if (a.mod) planSpam(p); else watch(p); }
        else --a.wait;
        if (a.wait == 0) takeoverSend();
        return true;
    }

    // The button is where you have it. How long can it stay there before
    // there's no way out anymore?
    void watch(PlayerObject* p) {
        auto& a = g_spam;
        a.look = 1;
        if (!takeoverClock()) return;
        look::Engine e(this, p, g_buf[0].gdHeld, kSpamAhead, a.ship ? kFlyLook : kWaveCheck);
        e.waveGap = 2;
        if (e.ok && a.ship) watchShip(e, p);
        else if (e.ok) {
            // Nearly always it can stay as it is for a few more ticks, and one
            // way on from there shows that. Only when there's none is it time
            // to find the last tick that has one. The soonest go first: that
            // there's no way on takes the longest to find out.
            int const last = std::min(kSpamAhead, e.baseEnd);
            int d = -1;
            if (a.wall && a.wall <= g_tick) a.wall = 0;
            if (a.wall && !pastWall(e, 0, g_buf[0].gdHeld)) {
                bool const target = !g_buf[0].gdHeld;
                while (d < last && pastWall(e, d + 1, target)) ++d;
                // Only when it's your last chance: if you spam on as you do,
                // there's no other way out later.
                int const later = d < 0 || d == kSpamAhead ? 1
                    : e.laterWay(d, a.mine.back() + a.gap - g_tick, a.gap, kLastChance, kDropStraight, a.wall + kDeadEndPast - g_tick);
                if (later == 0 || (later < 0 && d == 0)) {
                    a.leaving = true;
                    a.look = 0;
                    a.wait = d;
                    takeoverClockEnd();
                    return;
                }
                if (d == kSpamAhead) { a.look = kSpamAhead / 2; takeoverClockEnd(); return; } // still a way out from there
                d = -1;
            }
            if (!a.close && last == kSpamAhead && wayOn(e, last)) d = last;
            else while (d < last && wayOn(e, d + 1)) ++d;
            // The other button may have no way on because you're on your way
            // through an opening: then you stay as you are.
            if (!a.ship && d < last && !sim::overBudget() && e.bounce(0, g_buf[0].gdHeld, 2, kWaveCheck, nullptr, kDropLook) > 0) {
                a.look = kSpamAhead;
                takeoverClockEnd();
                return;
            }
            bool const unsure = sim::overBudget();
            a.close = !a.ship && d != kSpamAhead; // then don't start with the last one again
            if (d == kSpamAhead) { a.look = kSpamAhead; findWall(e); } // from there it still has this way on
            else if (d > 0 && unsure) a.look = d;       // not sure about later: look again then
            else if (d >= 0 && (!unsure || a.ship)) { a.look = 0; a.wait = d; }
        }
        takeoverClockEnd();
    }

    // Ship: you have the button. If there's still a way on in a few ticks, you
    // keep it. If not, the mod takes over on the last tick from which it can
    // keep the ship level.
    void watchShip(look::Engine& e, PlayerObject* p) {
        auto& a = g_spam;
        bool const held = g_buf[0].gdHeld;
        int const last = std::min(kSpamAhead, e.baseEnd);
        if (last == kSpamAhead && levelOn(e, last, held, true)) { a.look = last; return; }
        // Can it keep the ship level from now, and for how long still?
        int d = -1;
        while (d < last && levelOn(e, d + 1, held, d >= 0)) ++d;
        if (d > 0) { a.look = d; return; }
        if (d < 0) return;
        // It's the last tick for that. Still yours if you get through as you are.
        if (!sim::overBudget()) if (int const lasts = e.room(0, held); lasts == kSurvived || lasts >= kDropLook) { a.look = 2; return; }
        a.mod = true;
        a.look = 0;
        a.height = a.home;
        plog::info("PIB: Straight Fly steps in, your clicks would crash here");
        flyLevel(p, a.home + (a.lucky % 2 ? 1.f : -1.f) * kFlySteps[(a.lucky + 1) / 2]); // on this very tick
    }

    // Ship: stay at the height you were flying at. If something is in the way
    // there, the closest height that gets past it.
    void flyLevel(PlayerObject* p, std::optional<float> height = {}) { // `height` = known to work
        auto& a = g_spam;
        if (height) { a.height = *height; a.look = kFlyAgain; }
        else if (--a.look <= 0) {
            if (!takeoverClock()) a.look = 1;
            else {
            a.look = kFlyAgain;
            bool const held = g_buf[0].gdHeld;
            look::Engine e(this, p, held, 0, kFlyLook);
            int most = -1;
            float best = a.height;
            for (int k = 0; e.ok && k < std::ssize(kFlySteps) && most < kFlyLook; ++k)
                for (float y : {a.home + kFlySteps[k], a.home - kFlySteps[k]}) {
                    int const n = e.fly(0, held, y, g_tick - a.flipped, kFlyLook);
                    if (n > most) { most = n; best = y; }
                    if (k == 0) break;
                }
            a.height = best;
            takeoverClockEnd();
            }
        }
        bool const want = look::steer(a.height, p->getPositionY(), p->m_yVelocity, p->m_isUpsideDown);
        if (want != g_buf[0].gdHeld && g_tick - a.flipped >= look::kSteerRest) {
            send(0, want);
            a.flipped = g_tick;
        }
    }

    // The mod has the button until you click: when to change it next. Your own
    // rhythm wherever that gets through. Where the way goes up and down, the
    // rhythm the level asks for: the tick closest to yours from which there is
    // a way on.
    void planSpam(PlayerObject* p) {
        bool const target = !g_buf[0].gdHeld;
        int const since = std::max(0, g_tick - g_spam.flipped), gap = g_spam.gap;
        int const mine = std::max(0, gap - since);
        if (!takeoverClock()) { g_spam.look = 1; return; }
        struct End { ~End() { g_takeoverUs += sim::elapsedUs(); } } end;
        look::Engine e(this, p, g_buf[0].gdHeld, kSpamReach, kWaveCheck);
        if (!e.ok) { g_spam.wait = mine; return; }
        int const first = since >= 2 ? 0 : 2 - since, last = std::min(kSpamReach, e.baseEnd);
        // 0, 1 later, 1 sooner, 2 later, ...
        auto nearest = [&](int most, auto&& f) {
            for (int k = 0; k <= most; ++k)
                for (int d : {mine + k, mine - k}) {
                    if (d >= first && d <= last && !sim::overBudget() && f(d)) return d;
                    if (k == 0) break;
                }
            return -1;
        };
        int d = -1;
        if (g_spam.wall && g_spam.wall <= g_tick) g_spam.wall = 0;
        if (g_spam.wall) {
            if (pastWall(e, 0, !target)) { g_spam.look = kSpamAhead; return; }
            e.waveGap = 2;
            d = nearest(kSpamReach, [&](int t) { return pastWall(e, t, target); });
        }
        // You stopped, and this puts the button where you have it: the first
        // tick that lets it stay there.
        if (d < 0 && target == g_buf[0].realHeld && g_tick - g_spam.mine.back() > gap * 3 / 2) {
            for (int t = first; t <= last && d < 0 && !sim::overBudget(); ++t) if (int const r = e.room(t, target); r == kSurvived || r >= kDropLook) d = t;
        }
        if (d < 0) d = nearest(kSpamShift, [&](int t) { return e.beat(t, target, gap, gap, kSpamBeatLook) > 0; });
        if (d < 0) {
            e.waveGap = 2; // the mod does the clicking, so it can be quick
            auto way = [&](int t) { return t >= first && t <= last && wayOn(e, t); };
            d = nearest(kSpamReach, way);
            // Not right at the edge of what works, if there's room.
            if (d >= 0) {
                int const on = d >= mine ? 1 : -1;
                if (d != mine && !way(d - on) && way(d + on) && way(d + 2 * on)) d += on;
            }
        }
        if (d < 0 && e.baseEnd >= kSpamReach) { g_spam.look = kSpamAgain; return; } // staying as you are is the way
        if (d < 0) { // nothing is sure to work: what lasts longest
            int most = -1;
            sim::softDeadline = std::min(sim::hardDeadline, sim::Clock::now() + std::chrono::microseconds(kNudgeUs));
            for (int t = first; t <= last; ++t) if (int const r = e.room(t, target); r >= 0 && std::min(r, kWaveCheck) + t > most) { most = std::min(r, kWaveCheck) + t; d = t; }
            if (d < 0) d = mine;
        }
        g_spam.wait = d;
        if (d >= kSpamAhead) findWall(e);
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

    static int stateOf(PlayerObject* p) { return static_cast<int>(std::lround(p->m_playerSpeed * 100)) * 4 + (p->m_vehicleSize < 1.f ? 2 : 0) + (p->m_isUpsideDown ? 1 : 0); }
    void decideInner(int idx, PlayerObject* p, bool target) {
        int const state = stateOf(p);
        if (target) {
            g_clicks.add(g_tick, p->getPositionX(), true, state);
            if (p->m_isDart && !onDashOrb(p)) return decideWave(idx, p, true);
            return decideCube(idx, p);
        }
        g_clicks.add(g_tick, p->getPositionX(), false, state);
        if (p->m_isDashing) return decideDashRelease(idx, p);
        if (p->m_isDart) return decideWave(idx, p, false);
        if (!releaseMatters(p)) return send(idx, false); // never holds longer than you here
        decideRelease(idx, p, false);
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
        bool tap = asTap(b, p);
        int fire0 = -1;   // v2.1.55: does a press right now fire an orb?
        int maxD = std::min(window, e.baseEnd);
        // Green first (does something and you can be saved), then yellow (does
        // nothing at all), then your own timing.
        auto plain = e.trace(0, e.startHeld, maxD + look::kNoEffectTicks + 1).pos;
        int yellow = -1;
        // v2.2.0: a press in the air that does nothing until it reaches an orb
        // waits until it reaches the orb. Keep holding and nothing changes
        // (the orb fires on the same tick); let go early, a quick tap, and
        // the click still hits the orb instead of being lost before it.
        auto go = [&](int d, int fire) {
            int at = fire; // pressed just before the tick the orb fires on
            if (!tap && at > d + 1 && at <= maxD && fire - d <= kOrbTap && !sim::overBudget() &&
                e.inputChangesNothing(d, true, false, plain, fire - d) && e.orbFireTick(at, 1) == fire) {
                ++g_tally.orbTaps;
                note(fmt::format("{} press held {} tick(s): there's an orb {} ticks ahead and the click does nothing before it, so a tap can't miss it",
                    modeName(p), at, fire));
                return hold(idx, true, at, false);
            }
            if (d > 0) return hold(idx, true, d, true);
            send(idx, true);
        };
        std::string orbs = debugGraph() ? orbsTouching(p) : std::string();
        // v2.1.26: on an orb too (green orb, Dec 16), a click that would kill
        // you is held to the first tick you can be saved from. v2.1.25 sent
        // it if that tick needed more clicks after it; with the hidden player
        // no longer crashing on the spot, the search can be trusted here.
        for (int d = 0; d <= maxD; ++d) {
            if (e.inputChangesNothing(d, true, tap, plain, look::kNoEffectTicks)) {
                // Firing an orb is something, also when you'd have gone the
                // same way for now (a dash along the floor, a custom orb).
                int f = tap ? -1 : e.orbFireTick(d, look::kNoEffectTicks);
                if (f < 0) {
                    if (yellow < 0) yellow = d;
                    continue;
                }
            }
            // A held press that runs into an orb fires it there; clicks
            // after your press only count from then on.
            int fire = tap ? -1 : e.orbFireTick(d, window);
            if (d == 0) fire0 = fire;
            // v2.3.0: your own timing gets a second, closer look before the
            // mod decides it dooms you. The first may not use up its time.
            auto soft = sim::softDeadline;
            if (d == 0) sim::softDeadline = std::min(soft, sim::clockStart + std::chrono::microseconds(static_cast<long long>(sim::budgetUs() * kFirstShare)));
            Res r = e.savable(d, true, tap, fire >= 0 ? fire : INT_MIN);
            sim::softDeadline = soft;
            if (d == 0 && r != Res::Yes && e.lookAgain(0, true, tap, fire >= 0 ? fire : INT_MIN, kLookAgainShare)) r = Res::Yes;
            if (fire >= 0 && d == 0 && debugGraph() && orbs.empty()) orbs = fmt::format("an orb {} ticks ahead, held into", fire);
            if (r == Res::Yes) {
                if (d == 0) {
                    // v2.1.28 debug log for the green orb case: what a click
                    // on an orb right now does on its own.
                    if (debugGraph() && !orbs.empty() && !sim::overBudget()) {
                        int hold = e.room(0, true, false), tp = e.room(0, true, true);
                        auto s = [](int r) { return r == kSurvived ? std::string("the whole look-ahead") : fmt::format("{} ticks", r); };
                        note(fmt::format("{} press on {} is fine now: you can be saved from it (holding on lasts {}, a tap {}; you were at {:.0f},{:.0f})",
                            modeName(p), orbs, s(hold), s(tp), p->getPositionX(), p->getPositionY()));
                    }
                    return go(0, fire);
                }
                if (d > kLongDelay) moment("long delay", p, fmt::format("press delayed {} to the first tick you can be saved from", d));
                note(fmt::format("{} press held {} tick(s): first tick you can be saved from{}", modeName(p), d,
                    orbs.empty() ? std::string() : " (on " + orbs + ")"));
                return go(d, fire);
            }
            if (r == Res::Unknown && yellow >= 0) {
                // Out of time with nothing better found. A click that does
                // nothing yet can still be the right one (the jump comes when
                // you land): a moment more to ask that beats holding blind.
                sim::softDeadline = std::min(sim::hardDeadline, sim::Clock::now() + std::chrono::microseconds(kYellowUs));
                if (e.savable(yellow, true, tap) == Res::Yes) {
                    note(fmt::format("{} press held {} tick(s): it changes nothing at first and you can be saved from it (look-ahead ran out of time at +{})", modeName(p), yellow, d));
                    if (yellow > 0) return hold(idx, true, yellow, true);
                    return send(idx, true);
                }
            }
            if (r == Res::Unknown) {
                if (d == 0) {
                    // v2.1.29 (green orb: an early click into an orb went
                    // through on a timeout and the orb killed you). If the
                    // press fires an orb, it moves only to a tick where it
                    // gets you through the whole look-ahead on its own.
                    if (fire >= 0 && !tap) {
                        int r0 = e.room(0, true);
                        // Far off, you still have time to click your way out:
                        // then not knowing means your timing, as everywhere else.
                        if (r0 >= 0 && r0 < kOrbCrashSoon) {
                            for (int dd = 1; dd <= maxD; ++dd) {
                                int rr = e.room(dd, true);
                                if (rr < 0) break;
                                int f = rr == kSurvived ? -1 : e.orbFireTick(dd, window);
                                if (rr == kSurvived || e.savable(dd, true, false, f >= 0 ? f : INT_MIN) == Res::Yes) {
                                    note(fmt::format("{} press held {} tick(s): it fires an orb that kills you in {} ticks; from then on you can be saved (look-ahead ran out of time)",
                                        modeName(p), dd, r0));
                                    return hold(idx, true, dd, true);
                                }
                            }
                        }
                    }
                    if (int const dd = fire >= 0 ? 0 : nudge(e, true, window); dd > 0) {
                        note(fmt::format("{} press held {} tick(s): the look-ahead ran out of time, but from there it gets through on its own", modeName(p), dd));
                        return hold(idx, true, dd, true);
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
                // A tick where the click changes nothing yet was passed over, not
                // ruled out: with nothing better found, it's the next to ask about.
                return startRecheck(idx, true, window, yellow >= 0 ? yellow : d);
            }
        }
        // Dead whatever you do, unless you make a very quick click: better
        // that chance than none. It only counts when there's nothing else, and
        // only matters if there's wave ahead (e.g. behind a portal).
        bool const quick = e.gapUsed;
        if (quick) e.allowQuickClicks();
        for (int d = 0; quick && d <= maxD && !sim::overBudget(); ++d) {
            int fire = tap ? -1 : e.orbFireTick(d, window);
            Res r = e.savable(d, true, tap, fire >= 0 ? fire : INT_MIN);
            if (r == Res::Unknown) break;
            if (r != Res::Yes) continue;
            moment("only quick clicks", p, fmt::format("press delayed {}, only clicks shorter than {} ticks can save you", d, look::defaultGap));
            note(fmt::format("{} press {}: only clicks shorter than {} ticks after it can still save you", modeName(p),
                d ? fmt::format("held {} tick(s)", d) : std::string("sent now"), look::defaultGap));
            return go(d, fire);
        }
        if (yellow > 0) {
            note(fmt::format("{} press held {} tick(s): no tick in the window survives, a click there changes nothing",
                modeName(p), yellow));
            hold(idx, true, yellow, true);
            b.nothing = true;
            return;
        }
        if (yellow < 0) moment("no way out", p, fmt::format("a press on any of the next {} ticks dies, sent as pressed", maxD));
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
        bool const lastCall = b.nothingIn > 0 && --b.nothingIn == 0;
        if (recheckAhead(idx, p) || !lastCall) return;
        note(fmt::format("{} press sent: no tick in the window survives, a click here changes nothing", modeName(p)));
        send(idx, b.target);
    }

    // True if the press got its tick (or was sent).
    bool recheckAhead(int idx, PlayerObject* p) {
        auto& b = g_buf[idx];
        // Go on where the look-ahead stopped: the click waits anyway, so use
        // the time for the ticks still to come. v2.3.1 and earlier only asked
        // about the current tick, again from scratch.
        bool tap = asTap(b, p);
        if (b.scanTap != tap) { b.scanTap = tap; b.scan = 0; } // you let go: another question
        else if (b.scan > 0) --b.scan;
        if (b.scan >= b.left) return false; // nothing left to look at
        long long left = kFrameUs - g_frameUsedUs;
        if (left <= 0) { ++g_tally.recheckSkipped; return false; }
        sim::startClock(left, left + 2000);
        int found = -1;
        {
            look::Engine e(this, p, b.gdHeld, b.left - 1, horizonFor(p));
            if (!e.ok) found = 0;
            else {
                int maxD = std::min(b.left - 1, e.baseEnd);
                for (int d = b.scan, first = d; d <= maxD; ++d) {
                    int fire = (b.target && !tap) ? e.orbFireTick(d, windowTicks()) : -1;
                    Res r = e.savable(d, b.target, tap, fire >= 0 ? fire : INT_MIN);
                    if (r == Res::Yes) { found = d; break; }
                    if (r == Res::Unknown) {
                        ++g_tally.recheckUnknown;
                        if (d == first) b.scan = d + 1; // had the whole budget to itself: on to the next
                        break;
                    }
                    b.scan = d + 1;
                }
            }
        }
        g_frameUsedUs += sim::elapsedUs();
        if (found < 0) return false;
        int held = b.leftStart - b.left;
        note(fmt::format("{} press {}: you can be saved {}, after holding {} of {} ticks", modeName(p), found ? "gets its tick" : "sent",
            found ? "from " + std::to_string(found) + " tick(s) on" : std::string("now"), held + found, b.leftStart));
        if (found == 0) { send(idx, b.target); return true; }
        int rest = b.left;
        hold(idx, b.target, found, true);
        b.left = rest;
        return true;
    }

    // ---- wave ----------------------------------------------------------------------
    // v2.2.0, one rule instead of six. A wave input is worth moving only if
    // that makes your *next* click easier. For each tick in the window the
    // look-ahead counts how many ticks your next click could land on and
    // still find a way on (Engine::nextClick). Ten are plenty for a person,
    // so then your timing goes through; with fewer, the input waits for the
    // first tick that leaves enough. The second rule catches an input that is
    // a few ticks early for a gap.
    //
    // The rules before this (v2.1.20 to v2.1.62) compared how long you'd last
    // with NO next click. In a roomy corridor that is always longest right
    // before the far wall, so the mod kept dragging your clicks there:
    // offline (tests/play.cpp) a player who clears a roomy spam corridor 63%
    // of the time without the mod cleared it 11% with it.
    struct WavePick {
        int at = 0;                     // ticks to wait, 0 = your timing
        std::string why;
        std::vector<int> rooms, counts; // per tick, -2 = not worked out, -1 = out of time
        WaveCase kind = WaveSent;
        float land = -1.f, until = 0.f; // waits because of where you clicked last time: that place, and how far it must get you
    };
    // The rules below go by how long you last and how many ticks your next
    // click has. Neither sees a dead end further on: a later tick can last
    // longer just because it goes through a portal into one. So a wait that
    // leaves you with no way out is dropped if your own timing has one.
    //
    // Portals to another mode: going into one is getting through, unless you
    // could stay a wave and get on and the portal leads nowhere. Rings of cube
    // portals around saws are traps (Nathan, Ashley Wave Trials 2 at 79%); a
    // portal behind an opening in a wall is where you're meant to go, however
    // many of them there are.
    WavePick pickWave(look::Engine& e, bool target, int usual, int window) {
        struct Rule { sim::Leaving was = sim::leaving; ~Rule() { sim::leaving = was; } } rule;
        if (sim::leaving != sim::Leaving::Fine) e.setLeaving(sim::Leaving::Fine);
        sim::leftWave = sim::leftIntoTrap = false;
        WavePick w = pickWaveAs(e, target, usual, window);
        if (!sim::leftWave) return w;
        bool const looksLikeTrap = sim::leftIntoTrap;
        // Does it get on from there, for longer than the usual look?
        int const look = std::exchange(e.horizon, kPastPortal);
        Res const on = e.savable(w.at, target);
        e.horizon = look;
        if (on == Res::Yes && !looksLikeTrap) return w;
        if (on == Res::Unknown && !looksLikeTrap) return w;
        int const base = std::exchange(e.baseEnd, e.waveUntil());
        WavePick stay;
        bool way = false;
        if (e.baseEnd >= 0) {
            e.setLeaving(sim::Leaving::Never);
            stay = pickWaveAs(e, target, usual, window);
            e.horizon = kWaveCheck;
            way = (stay.at < std::ssize(stay.rooms) && stay.rooms[stay.at] == kSurvived) || e.savable(stay.at, target) == Res::Yes;
            e.horizon = look;
        }
        e.baseEnd = base;
        e.setLeaving(sim::Leaving::Fine);
        if (!way) return w;
        stay.why += " (staying a wave, the portal leads nowhere)";
        return stay;
    }
    WavePick pickWaveAs(look::Engine& e, bool target, int usual, int window) {
        WavePick w = pickWaveTick(e, target, usual, window);
        // It waits anyway, and a few ticks more would get all the way through.
        if (w.at > 0 && w.land < 0 && w.at < std::ssize(w.rooms) && w.rooms[w.at] != kSurvived && !sim::overBudget())
            for (int d = w.at + 1, last = std::min({w.at + kEdgeOnward, window, e.baseEnd}); d <= last; ++d) {
                if (d == std::ssize(w.rooms)) w.rooms.push_back(-2);
                if (d > std::ssize(w.rooms)) break;
                if (w.rooms[d] < 0) w.rooms[d] = e.room(d, target);
                if (w.rooms[d] != kSurvived) continue;
                w.at = d;
                w.why += ", and a bit later it gets all the way through";
                break;
            }
        lookFarther(e, w, target, usual, window);
        if (w.at <= 0) return w;
        // In a fast spam the clicks after this one come when they come. If the
        // spam doesn't last any longer with this one moved, waiting only
        // throws you off balance.
        if (usual > w.at && usual <= kOwnSpam && w.land < 0) {
            int const now = e.goesOn(0, target, usual, kOwnSpamLook), then = e.goesOn(w.at, target, usual, kOwnSpamLook);
            if (now >= 0 && now >= then && then >= 0) {
                w.at = 0;
                w.kind = WaveSent;
                w.why = fmt::format("waiting wouldn't get your spam any further (crash in {} ticks)", now);
                return w;
            }
        }
        int const look = std::exchange(e.horizon, kWaveCheck);
        bool const trap = e.savable(w.at, target) == Res::No && e.savable(0, target) == Res::Yes;
        e.horizon = look;
        if (trap) {
            w.why = fmt::format("waiting {} tick(s) would lead into a dead end, now you can still be saved", w.at);
            w.at = 0;
            w.kind = WaveSent;
        }
        return w;
    }
    // "Gets through on its own" means for kWaveLook ticks. A long diagonal can
    // still end in a spike just behind that (Nathan, Ashley Wave Trials 2 at
    // 2.85%: the mod's tick crashed 86 ticks later, one 14 ticks on didn't).
    // So if it does, the first tick that lasts the longer look wins. Your own
    // timing gives way by more than a few ticks only if that crash is within
    // Far Gaps, and never when you have a rhythm: you'd click again before it.
    void lookFarther(look::Engine& e, WavePick& w, bool target, int usual, int window) {
        int const at = w.at;
        if (at < 0 || at >= static_cast<int>(w.rooms.size()) || w.rooms[at] != kSurvived) return;
        if (!setting<bool>("hold-through") || usual > 0) return;
        int const look = std::exchange(e.horizon, kFarLook);
        int const crash = e.room(at, target);
        int const last = std::min({window, e.baseEnd, at > 0 || crash <= farGap() ? window : kEdgeOnward});
        int d = at;
        if (crash >= 0 && crash != kSurvived) {
            for (d = at + 1; d <= last; ++d) {
                int const r = e.room(d, target);
                if (r == kSurvived) break;
                if (r < 0) d = last;
            }
            if (d > last) d = at;
            else if (d + 2 <= last && e.room(d + 1, target) == kSurvived && e.room(d + 2, target) == kSurvived) ++d; // not right at its corner
        }
        e.horizon = look;
        if (d == at) return;
        w.why = fmt::format("holding from {} tick(s) later would crash in {} ticks, from here on it gets through", at, crash);
        w.kind = WaveOneGo;
        w.at = d;
        while (static_cast<int>(w.rooms.size()) <= d) w.rooms.push_back(-1);
        w.rooms[d] = kSurvived;
    }

    // Out of time, so nothing is proven. A look at the next few ticks costs
    // little: if this one crashes soon and one of those gets through (or
    // lasts much longer) with nothing else pressed, that one wins (Unsure
    // Delay). 0 = your timing.
    int nudge(look::Engine& e, bool target, int window) {
        int const most = std::min({unsureDelay(), window, e.baseEnd});
        if (most <= 0) return 0;
        sim::softDeadline = std::min(sim::hardDeadline, sim::Clock::now() + std::chrono::microseconds(kNudgeUs));
        int const now = e.room(0, target);
        if (now < 0 || now == kSurvived || now > kTinyNear) return 0;
        for (int d = 1; d <= most; ++d) {
            int const r = e.room(d, target);
            if (r < 0) break;
            if (r == kSurvived || (target && e.startWave && r >= now + kEdgeGain)) return d;
        }
        return 0;
    }
    WavePick pickWaveTick(look::Engine& e, bool target, int usual, int window) {
        WavePick w;
        char const* what = target ? "press" : "release";
        int const need = usual > 0 ? std::clamp(usual * 6 / 10, 8, kNextNeed) : kNextNeed;
        auto known = [](std::vector<int>& v, int d, auto&& f) {
            if (static_cast<int>(v.size()) <= d) v.resize(d + 1, -2);
            if (v[d] == -2) v[d] = sim::overBudget() ? -1 : f();
            return v[d];
        };
        auto room = [&](int d) { return known(w.rooms, d, [&] { return e.room(d, target); }); };
        // Your next click hardly comes sooner than kNextLikely. In a fast spam
        // it can, and counting on it leaves your rhythm alone. With Shift Fast Spam on it
        // must come later instead, which moves most of the clicks a little
        // and gets through far more often (tests/play.cpp).
        bool const fast = usual > 0 && usual <= kFastRhythm;
        int const soonest = !fast ? kNextLikely : setting<bool>("shift-fast-spam") && !setting<bool>("wave-spam") ? kNextSoonest : kNextSoonestFast;
        auto count = [&](int d) { return known(w.counts, d, [&] { return e.nextClick(d, target, std::max(soonest, d), need, kNextEnough); }); };
        auto done = [&](int at, WaveCase t, std::string why) { w.at = at; w.kind = t; w.why = std::move(why); return w; };

        int const room0 = room(0);
        if (room0 == kSurvived) return done(0, WaveSent, "it gets through on its own");
        int const c0 = room0 < 0 ? -1 : count(0);
        if (c0 < 0) {
            int const d = nudge(e, target, window);
            return d > 0 ? done(d, WaveUnsure, "the look-ahead ran out of time, but this tick looks clearly better")
                         : done(0, WaveUnsure, "the look-ahead ran out of time");
        }
        int const full = window;
        // The Buffer Window is the limit, but a long wait spoils good clicks
        // more often than it saves early ones (Nathan's levels, Dec 23).
        window = std::min(window, mostWait());
        // In the fastest spams a click moved by half its length makes another spam.
        if (fast && usual <= kFastest && !setting<bool>("shift-fast-spam")) window = std::min(window, std::max(1, usual / 4));
        int W = std::min(window, e.baseEnd);
        // The first tick that gets past something only just gets past it. One
        // more leaves space on both sides, if the two after it are as good.
        // Two more, or one after a long wait, cost more than they gave: your
        // next click then comes too late (tests/play.cpp, v2.5.2).
        auto centered = [&](int d) {
            if (d > kPastFirstWait || d + 2 > W) return d;
            for (int t : {d + 1, d + 2})
                if (room(t) < room(d) || count(t) < count(d)) return d;
            return d + 1;
        };
        // The first tick up to `most` where the crash jumps further away.
        auto edge = [&](int most, int gain, int least) {
            for (int d = 1; d <= most; ++d) {
                int a = room(d - 1), c = room(d);
                if (a < 0 || c < 0 || a == kSurvived) return -1;
                if (c == kSurvived || (c >= a + kEdgeJump && c >= room0 + gain && c >= least)) return d;
            }
            return -1;
        };
        // One tick further can be another edge: the first tick past a block's
        // corner may only clip the way into a gravity portal and crash behind
        // it, while the next one goes in and lives (Nathan, Ashley Wave
        // Trials). So a tick that still crashes gives way to a later one,
        // close by, that jumps ahead again.
        auto onward = [&](int d) {
            int best = d;
            for (int t = d + 1; t <= std::min(best + kEdgeOnward, W) && room(best) != kSurvived; ++t) {
                int a = room(t - 1), c = room(t);
                if (a < 0 || c < 0) break;
                if (c == kSurvived || (c >= a + kEdgeJump && c >= room(best) + kEdgeJump && count(t) >= count(best))) best = t;
            }
            // And further on, through the same way: it never gets worse in
            // between, and a later tick lasts a lot longer. The first tick
            // past one spike went right into the next (Nathan's log, v2.7.0).
            for (int t = best + 1, at = best; t <= W && room(best) != kSurvived; ++t) {
                int const c = room(t);
                if (c < 0 || (c != kSurvived && c < room(at) - 2)) break;
                if (c == kSurvived || c >= room(best) + 16) { if (count(t) >= count(best)) { best = at = t; } }
            }
            return best;
        };
        // The first click of a spam: no rhythm to go by yet, but the corridor
        // is so narrow that only a spam gets through. Then the click goes when
        // you're about as close to this wall as a steady spam comes to each.
        if (c0 < kNextEnough && room0 <= kFastRhythm && g_clicks.fresh() && setting<bool>("spam-first-click")) {
            int const at = e.baseEnd < window ? e.baseEnd - kSpamSpare : 0; // the wall is within the window
            if (at > 1 && at <= mostWait() && at + kSpamSpare + room0 <= kFastRhythm && e.beat(at, target, kBeatMin, kFastRhythm, kBeatLook) > 0)
                return done(at, WaveSpam, fmt::format("only a spam gets through here, and this is where it starts (you'd hit the other side in {} ticks)", room0));
        }

        // Where you clicked in the last try that got past here: do your next
        // clicks from back then, a few ticks sooner or later, still work if
        // this one goes now? Then it goes now, and if not, on the first tick
        // from which they do.
        float const x0 = e.basePos.empty() ? 0.f : e.basePos[0].x, dx = e.basePos.size() > 1 ? e.basePos[1].x - x0 : 0.f;
        auto height = [&](float x) { // before now: on the line you came along
            int const t = std::clamp(static_cast<int>(std::lround((x - x0) / dx)), -kWayNear, static_cast<int>(e.basePos.size()) - 1);
            return t >= 0 ? e.basePos[t].y : e.basePos[0].y + (e.basePos[1].y - e.basePos[0].y) * t;
        };
        auto const last = dx > 0 && !g_clicks.now.empty() ? g_clicks.way(target, x0, g_clicks.now.back().state, kWayNear * dx, height) : Clicks::Way{};
        if (last.n) {
            // How many of 5 timings of your next click get you on, -1 = out of time.
            auto score = [&](int d) {
                int works = 0;
                for (int off : {-4, -2, 0, 2, 4}) {
                    bool ok = false;
                    for (int then : {0, -4, 4}) { // the ones after it
                        if (ok || (then && last.n < 2)) break;
                        std::array<float, 3> ats{};
                        for (size_t k = 0; k < last.n; ++k) ats[k] = last.next[k] + (k ? then : off) * dx;
                        int const r = e.way(d, target, ats.data(), last.n, kWayLook);
                        if (r < 0) return -1;
                        ok = r > 0;
                    }
                    works += ok;
                }
                return works;
            };
            int const s0 = score(0);
            if (s0 >= kWaySure) return done(0, WaveSent, "going by where you clicked last time, this gets through");
            int best = 0, most = s0;
            int const until = std::min({full, e.baseEnd, kWayWait, static_cast<int>((last.land - x0) / dx) + kWayPast});
            for (int d = 1; d <= until && s0 >= 0 && !sim::overBudget(); ++d) {
                int const s = score(d);
                if (s > most) { most = s; best = d; }
                if (s >= kWaySure) break;
            }
            if (best > 0 && most >= s0 + kWayGain) {
                w.land = last.land;
                w.until = x0 + kWayLook * dx;
                return done(best, WaveEdge, fmt::format("going by where you clicked last time, from {} ticks later it gets through", best));
            }
            if (s0 >= kWayFair) return done(0, WaveSent, "going by where you clicked last time, this may get through");
            W = std::min(W, kUnsureWait);
        }
        // Holding on that works wins (Nathan's interview): the first tick in
        // the Buffer Window that gets all the way through on its own. Not when
        // you have a rhythm and this input lasts past your next one anyway:
        // then you aren't holding on (weaving got worse). And only after a
        // pause, and not past Longest Wave Wait where you'd still have plenty of time
        // for your next click: in real levels that cost more than it gave. A
        // portal into a dead end is worth the wait.
        int const reach = farGap();
        bool const through = setting<bool>("hold-through") && g_clicks.rested();
        if (setting<bool>("hold-through") && !last.n && room0 <= reach && (usual == 0 || room0 < usual + kRhythmSpare)) {
            bool const whole = through && (c0 < kNextEnough || sim::leaving == sim::Leaving::Never);
            for (int d = 1; d <= std::min(full, e.baseEnd) && room(d) >= 0; ++d) {
                if (room(d) != kSurvived) continue;
                // A tick further on that takes you into a portal is worth the
                // wait: missing one is no small matter.
                if (!(d <= W ? through : whole) && !e.intoPortal(d, target)) continue;
                return done(centered(d), WaveOneGo, fmt::format("one {} from then on gets through, now you'd crash in {} ticks", what, room0));
            }
        } else if (through && last.n && room0 <= reach && (usual == 0 || room0 < usual + kRhythmSpare)) {
            for (int d = 1; d <= W && room(d) >= 0; ++d)
                if (room(d) == kSurvived) return done(centered(d), WaveOneGo, fmt::format("one {} from then on gets through, now you'd crash in {} ticks", what, room0));
        }

        auto const edgeText = fmt::format("it runs into an edge in {} ticks, from then on it gets past it", room0);

        // 1. Hardly any next click would save you: wait for the first tick
        //    that leaves enough of them, or the one that leaves the most.
        if (c0 < kNextEnough) {
            // v2.2.1: an opening ahead comes first. In fast zigzags (Nathan,
            // Denouement) a tick or two of waiting already gives the next
            // click a few more ticks to land on, all of them dead ends, and
            // the way through is an edge 10 ticks later.
            int const d = edge(W, kEdgeGain, kEdgeRoom);
            if (d > 0) return done(centered(onward(d)), WaveEdge, edgeText);
            int best = 0;
            for (int d = 1; d <= W; ++d) {
                int c = count(d);
                if (c < 0) break;
                if (c > w.counts[best]) best = d;
                if (c >= kNextEnough) break;
            }
            int const cb = w.counts[best];
            // In a corridor to spam through, a spam that starts with this
            // click gets through too. Waiting would only cut that click
            // short, and then the next one comes too late (testing thread).
            int steady = 0;
            if (best > 0 && usual == 0 && room0 <= kFastRhythm)
                for (int g = e.waveGap; g <= kFastRhythm; ++g)
                    for (int uneven : {0, 2, -2, 4, -4}) // it can climb or drop
                        if (steady < kSteadyGaps && g - std::abs(uneven) / 2 >= e.waveGap) steady += e.rhythm(0, target, g + uneven / 2, g - uneven / 2, kSteadyLook) > 0;
            if (steady >= kSteadyGaps) return done(0, WaveSent, "a steady spam gets through from here");
            if (best > 0 && c0 <= kFewClicks && cb >= c0 + kNextGain)
                return done(best, WaveFew, fmt::format("from now only {} ticks work for your next click, from then on {}{} (crash in {} without one)",
                    c0, cb, cb >= kNextEnough ? "+" : "", room0));
            // Nothing saves you from now, and only a tick or two from later:
            // still better than none. Not in the middle of a spam.
            if (c0 == 0 && cb > 0 && !fast && e.beat(0, target, kBeatMin, kFastRhythm, kBeatLook) == 0 && e.savable(0, target) == Res::No)
                for (int d = 1; d <= best; ++d)
                    if (count(d) > 0 && e.savable(d, target) == Res::Yes)
                        return done(d, WaveFew, fmt::format("from now no next click saves you, from then on {} tick(s) do", count(d)));
            // Clicked very early for one long hold (Nathan's wave test 1):
            // further out, only a tick that gets through on its own counts.
            for (int d = W + 1; d <= std::min(window, e.baseEnd) && !sim::overBudget(); ++d)
                if (room(d) == kSurvived)
                    return done(centered(d), WaveOneGo, fmt::format("one {} from then on gets through, now you'd crash in {} ticks", what, room0));
        }

        // 2. A bit early for a gap: a few ticks later the input gets past an
        //    edge that it runs into now. Past an edge means the crash jumps
        //    further away from one tick to the next. Along a flat wall it only
        //    creeps, and there waiting buys nothing: that was what dragged
        //    spam clicks to the far wall. Not when you have a rhythm and this
        //    click lasts past your next one anyway.
        //    Someone whose last clicks needed holding is clicking early, so
        //    for them it reaches a bit further (v2.2.1).
        bool const early = g_clicks.oftenEarly();
        int const spare = early && usual >= kSpamGap ? kRhythmSpareEarly : kRhythmSpare;
        if (room0 <= reach && (usual == 0 || room0 < usual + spare)) {
            // The sooner the crash, the more a move is worth.
            bool const soon = room0 < std::max(usual, kSoonCrash);
            int const most = soon || through ? W : std::min(W, early ? kEdgeHoldEarly : kEdgeHoldFar);
            int const d = edge(most, soon ? kEdgeGain : through ? kEdgeGainThrough : kEdgeGainFar, soon ? kEdgeRoomSoon : kEdgeRoom);
            // A bit further is fine too if that tick gets all the way through,
            // like the way into a gravity portal 10 ticks on (v2.4.1).
            for (int t = most + 1; d < 0 && t <= std::min(kEdgeHoldThrough, W) && room(t) >= 0; ++t)
                if (room(t) == kSurvived && count(t) >= c0) return done(centered(t), WaveEdge, edgeText);
            if (d > 0 && count(d) >= c0) return done(centered(onward(d)), WaveEdge, edgeText);
        }
        // A few ticks are hardly a wait, so a smaller gain is enough: 5 ticks
        // of room for one tick, 2 more for each further one (v2.5.0).
        if (room0 <= kTinyNear)
            for (int d = 1; d <= std::min(kTinyWait, W) && room(d) >= 0; ++d)
                if (room(d) >= room(d - 1) + kTinyJump && room(d) >= room0 + 3 + 2 * d && count(d) >= c0)
                    return done(centered(d), WaveEdge, fmt::format("a tiny wait, you'd crash in {} ticks instead of {}", room(d), room0));
        // Further off than that: only a few ticks, and only if they turn the
        // crash into getting through (just missing a gravity portal, say).
        if (room0 > reach && (usual == 0 || room0 < usual + spare))
            for (int d = 1; d <= std::min(kEdgeOnward, W) && room(d) >= 0; ++d)
                if (room(d) == kSurvived && room(d - 1) < e.horizon - kEdgeJump && count(d) >= c0) return done(centered(d), WaveEdge, edgeText);
        return done(0, WaveSent, fmt::format("your next click has {}{} ticks to work with (crash in {} without one)",
            c0, c0 >= kNextEnough ? "+" : "", room0));
    }

    // Is this one of the cases the interview didn't settle?
    void waveMoment(look::Engine& e, PlayerObject* p, bool target, int usual, WavePick const& w) {
        if (!setting<bool>("find-cases") || w.rooms.empty()) return;
        auto text = [](int r) { return r == kSurvived ? std::string("the whole look-ahead") : fmt::format("{} ticks", r); };
        char const* what = target ? "press" : "release";
        int const now = w.rooms[0], c0 = w.counts.empty() ? -1 : w.counts[0];
        std::string const base = fmt::format("{} sent now lasts {}, {} ticks work for the next click, usual gap {}", what, now < 0 ? "?" : text(now), c0, usual);
        if (w.kind == WaveUnsure) return moment("out of time", p, base + fmt::format("; delayed {}", w.at));
        if (w.kind == WaveSpam) return moment("start of a spam", p, base + fmt::format("; delayed {}", w.at));
        if (w.at > kLongDelay) return moment("long delay", p, base + fmt::format("; delayed {}, then it lasts {}", w.at,
            w.at < static_cast<int>(w.rooms.size()) && w.rooms[w.at] >= 0 ? text(w.rooms[w.at]) : std::string("?")));
        if (w.at > 0 || now < 0 || now == kSurvived) return;
        if (c0 >= 0 && c0 < kFewClicks) return moment("no good tick", p, base + "; no delay helps enough, sent as pressed");
        // A later tick is clearly better and still your timing went through.
        if (now > kTinyNear) return;
        for (int d = 1; d <= std::min(e.baseEnd, kLongDelay) && !sim::overBudget(); ++d) {
            int const r = e.room(d, target);
            if (r < 0) return;
            if (r == kSurvived || r >= now + kEdgeGain)
                return moment("your timing against a better tick", p, base + fmt::format("; {} ticks later it lasts {}, sent as pressed", d, text(r)));
        }
    }

    void decideWave(int idx, PlayerObject* p, bool target) {
        auto& b = g_buf[idx];
        char const* what = target ? "press" : "release";
        int const window = windowTicks(), usual = g_clicks.usual();
        sim::startClock(kWaveSoftUs, kWaveHardUs);
        look::Engine e(this, p, b.gdHeld, window, kWaveLook);
        if (!e.ok) return send(idx, target);
        WavePick w = pickWave(e, target, usual, window);
        ++g_tally.wave[w.kind];
        g_clicks.addHeld(w.at > 0);
        if (w.at > 0 && w.land >= 0) g_clicks.trusted.push_back({w.land, w.until});
        waveMoment(e, p, target, usual, w);
        if (verboseLog()) {
            std::string rs, cs;
            for (int r : w.rooms) rs += r == -2 ? "- " : r < 0 ? "? " : r == kSurvived ? "S " : fmt::format("{} ", r);
            for (int c : w.counts) cs += c == -2 ? "- " : c < 0 ? "? " : fmt::format("{} ", c);
            plog::info("PIB V: tick {} {} at {:.1f},{:.1f} speed {:.2f} size {:.2f} usual gap {} window {} baseEnd {} took {} us; room[d]= {}| next click ticks[d]= {}",
                g_tick, what, p->getPositionX(), p->getPositionY(), p->m_playerSpeed, p->m_vehicleSize, usual, window, e.baseEnd,
                sim::elapsedUs(), rs, cs);
        }
        note(w.at > 0 ? fmt::format("wave {} held {} tick(s): {}", what, w.at, w.why) : fmt::format("wave {} sent now: {}", what, w.why));
        for (int r : w.rooms) g_decRooms.push_back(std::max(r, 0));
        if (w.at > 0) hold(idx, target, w.at, false); else send(idx, target);
    }

    // ---- ship and robot: letting go ------------------------------------------------
    void decideRelease(int idx, PlayerObject* p, bool target) {
        auto& b = g_buf[idx];
        char const* what = target ? "press" : "release";
        int window = windowTicks();
        sim::startClock(kDecideSoftUs, kDecideHardUs);
        look::Engine e(this, p, b.gdHeld, window + kTightGap + 1, horizonFor(p));
        if (!e.ok) return send(idx, target);
        int room0 = e.room(0, target);
        Res s0 = e.savable(0, target);
        if (room0 < 0 || s0 == Res::Unknown) {
            note(fmt::format("{} {} sent now (look-ahead ran out of time)", modeName(p), what));
            return send(idx, target);
        }
        if (s0 == Res::Yes && room0 == kSurvived) return send(idx, target); // gets through on its own: your timing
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

        // v2.2.0: not in ship. There you always steer again a moment later, so
        // "gets through on its own" says nothing, and moving releases for it
        // got in the way in tight tunnels (offline: 23% of runs through
        // without the mod, 15% with it; without this rule 23%).
        if (p->m_isShip) return send(idx, target);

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
        if (sim::hiddenBusy > 0) {
            // Of the triggers you can touch, only speed portals change how you move.
            if (object && object->m_isTouchTriggered && sim::isSim(player) && !sim::wasUsed(object)) {
                if (float v = sim::speedOf(object); v > 0.f) {
                    sim::pendingSpeed = v;
                    if (!object->m_isMultiTriggered) sim::used.push_back(object);
                }
            }
            return;
        }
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
            if (sim::classify(o) != sim::Kind::Keep) continue;
            if (o->m_objectType == GameObjectType::Breakable && sim::wasUsed(o)) continue; // it broke this one
            keep.push_back(o);
            if (o->m_objectType != GameObjectType::TeleportPortal) continue;
            // The game checks the rest against where a teleport portal put
            // you. A new call does that: it asks for your box again.
            GJBaseGameLayer::collisionCheckObjects(player, &keep, static_cast<int>(keep.size()), dt);
            keep.clear();
        }
        if (!keep.empty()) GJBaseGameLayer::collisionCheckObjects(player, &keep, static_cast<int>(keep.size()), dt);
    }

    // The game asks this about every portal and pad a player overlaps, then
    // applies it with all its effects. For the hidden player the answer to
    // portals is always no, and sim::usePortal does it out of sight.
    bool canBeActivatedByPlayer(PlayerObject* player, EffectGameObject* object) {
        if (!sim::isSim(player)) return GJBaseGameLayer::canBeActivatedByPlayer(player, object);
        if (!object || !sim::canActivate(object)) return false;
        if (!sim::isPortal(object)) return true;
        sim::usePortal(object);
        return false;
    }

    // A block the hidden player breaks is gone for it, not for you.
    void destroyObject(GameObject* object) {
        if (sim::hiddenBusy > 0) {
            if (object && !sim::wasUsed(object)) sim::used.push_back(object);
            return;
        }
        GJBaseGameLayer::destroyObject(object);
    }

    // Teleport orbs call this from the player's jump.
    void teleportPlayer(TeleportPortalObject* object, PlayerObject* player) {
        if (sim::isSim(player)) { if (object) sim::teleport(object); return; }
        GJBaseGameLayer::teleportPlayer(object, player);
    }

    // Landings, flips and orbs of the hidden player must not set off the
    // level's event triggers, and it draws no lightning.
    void gameEventTriggered(GJGameEvent event, int material, int playerID) {
        if (sim::hiddenBusy > 0) return;
        GJBaseGameLayer::gameEventTriggered(event, material, playerID);
    }
    void lightningFlash(CCPoint from, CCPoint to, ccColor3B color, float lineWidth, float duration, int displacement, bool flash, float opacity) {
        if (sim::hiddenBusy > 0) return;
        GJBaseGameLayer::lightningFlash(from, to, color, lineWidth, duration, displacement, flash, opacity);
    }

    // ---- once per physics tick -----------------------------------------------------
    void processCommands(float dt, bool isHalfTick, bool isLastTick) {
        syncLayer();
        ++g_tick;
        if (m_player1) g_clicks.at = m_player1->getPositionX();
        trackMovers();
        if (g_moment.tick >= 0 && g_tick - g_moment.tick >= kMomentEnd) endMoment("you lived");
        if (g_doomUntil >= 0 && g_tick >= g_doomUntil) {
            if (g_doomLayer == this) ++g_tally.doomedSurvived;
            g_doomUntil = -1;
        }
        g_inOurCmd = true;
        if (g_settingsLogged != this) {
            g_settingsLogged = this;
            fast::forget();
            std::string const level = m_level ? std::string(m_level->m_levelName) : std::string();
            if (std::exchange(g_clicksLevel, level) != level) g_clicks.now.clear(), g_clicks.trusted.clear(), g_clicks.before.clear();
            g_momentsSeen.clear();
            // v2.1.54: always stamps the version and the level, so a log says what produced it.
            plog::info("PIB version {}; level \"{}\"; debug graph {}, verbose log {}", Mod::get()->getVersion().toVString(),
                m_level ? std::string(m_level->m_levelName) : std::string("?"), debugGraph() ? "on" : "off", verboseLog() ? "on" : "off");
            logSettings(true);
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
        g_takeoverUs = std::max(0LL, g_takeoverUs - kSpamTickUs);
        for (int idx = 0; idx < 2; ++idx) {
            auto& b = g_buf[idx];
            auto* p = playerFor(idx);
            b.changedThisTick = false;

            if (!applies(p)) {
                b.pending = false;
                b.rescued = false;
                if (idx == 0) g_spam.stop();
                if (b.realHeld != b.gdHeld) setGame(b.realHeld, idx);
                continue;
            }
            if (idx == 0 && takeoverTick(p)) continue;
            if (b.pending) {
                if (b.recheck) recheck(idx, p);
                else { --b.left; if (--b.wait <= 0) send(idx, b.target); }
                continue;
            }
            if (b.rescued) {
                // Out of the wave, still held: ship and cube go on with it.
                if (!p->m_isDart && b.realHeld && (p->m_isShip || isCube(p))) { b.rescued = false; setGame(true, idx); }
                continue;
            }
            if (letGoTick(idx, p)) continue;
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
            if (pr.firstOff < 0) {
                if (rel >= static_cast<int>(pr.pos.size())) pr.firstOff = 1000;
                else if (ccpDistance(pr.pos[rel], real) > 1.f) pr.firstOff = rel;
                else any = true;
            }
            if (!pr.reported && pr.firstOff >= 0 && pr.firstOff < 1000) {
                plog::warn("PIB check: the hidden player's path left yours {} ticks after your last input "
                    "(you at {:.2f},{:.2f}, it at {:.2f},{:.2f})", pr.firstOff, real.x, real.y,
                    pr.pos[pr.firstOff].x, pr.pos[pr.firstOff].y);
                pr.reported = true;
            }
            if (pr.death != INT_MAX && rel == pr.death + 1 && (pr.firstOff < 0 || pr.firstOff == 1000)
                && !p->m_isDead) {
                ++st.falseDeaths;
                plog::warn("PIB check: the hidden player crashed {} ticks after your last input{}, but you're still alive",
                    pr.death, pr.killer);
            }
            if (rel >= kTrack || !any) {
                ++st.predictions;
                if (pr.firstOff < 0 || pr.firstOff >= kTrack) ++st.matched;
                if (pr.firstOff == 1) ++st.offAt1;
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
        sim::startClock(3000, 4000);
        {
            look::Engine e(this, p, held, 0, h);
            if (e.ok) {
                look::Trace tr = e.trace(0, held, h);
                pr.pos = std::move(tr.pos);
                if (g_in.active && g_in.hid.empty()) g_in.hid = pr.pos;
                pr.death = tr.death;
                pr.killer = deathInfo();
            }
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
        plog::info("PIB stats: {} predictions; matched {}; off on the first tick: {}; node position differs from physics position {}/{}; "
            "player updates per tick:{}; hidden player wall/block deaths: {}; hidden crashes you lived through: {}",
            st.predictions, st.matched, st.offAt1, st.interp, st.interpChecks, steps,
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
                if (p->m_isDart && !onDashOrb(p)) {
                    // exactly what decideWave would do with an input made now
                    sim::startClock(kDebugUs, kDebugUs + 1000);
                    e.horizon = kWaveLook;
                    ring = pickWave(e, target, g_clicks.usualIf(g_tick), window).at;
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
            /* Multi Activate orbs and pads are never used up */                 \
            if (!this->canMultiActivate(p->m_isPlatformer) && !sim::wasUsed(this)) \
                sim::used.push_back(this);                                       \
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
    // touches must not change that. (Not sim::running: your own press is
    // sent while the look-ahead is still open, and your orb lost its flash.)
    void powerOnObject(int state) {
        if (sim::hiddenBusy > 0) return;
        EnhancedGameObject::powerOnObject(state);
    }
    void powerOffObject() {
        if (sim::hiddenBusy > 0) return;
        EnhancedGameObject::powerOffObject();
    }
};

class $modify(PIBRing, RingObject) {
    void powerOnObject(int state) {
        if (sim::hiddenBusy > 0) return;
        RingObject::powerOnObject(state);
    }
    void spawnCircle() {
        if (sim::hiddenBusy > 0) return;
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
        // The game calls this for every orb you touch and decides inside
        // whether it fires: a hold that already jumped you off the ground
        // doesn't fire one. Only count the ones that do.
        size_t before = m_usedRings.size();
        PlayerObject::ringJump(ring, skipCheck);
        if (sim::isSim(this) && m_usedRings.size() > before) sim::ringUses.push_back(sim::curTick);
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

    // Portals change the icon. Nobody sees the hidden player's, and looking
    // up the pictures costs more than moving it does.
#define PIB_NO_ART(name) void name() { if (!sim::isSim(this)) PlayerObject::name(); }
#define PIB_NO_FRAME(name) void name(int frame) { if (!sim::isSim(this)) PlayerObject::name(frame); }
    PIB_NO_ART(updatePlayerArt)
    PIB_NO_ART(updateDashArt)
    PIB_NO_ART(updatePlayerGlow)
    PIB_NO_FRAME(updatePlayerShipFrame)
    PIB_NO_FRAME(updatePlayerJetpackFrame)
    PIB_NO_FRAME(updatePlayerBirdFrame)
    PIB_NO_FRAME(updatePlayerRollFrame)
    PIB_NO_FRAME(updatePlayerDartFrame)
    PIB_NO_FRAME(updatePlayerSwingFrame)
#undef PIB_NO_ART
#undef PIB_NO_FRAME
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
    // Loading the hidden player in a flying mode turns the level's flying
    // sparkles on, also when you're not flying.
    void toggleGlitter(bool visible) {
        if (sim::hiddenBusy > 0) return;
        PlayLayer::toggleGlitter(visible);
    }
    // The flash across the screen when gravity turns.
    void playGravityEffect(bool flip) {
        if (sim::hiddenBusy > 0) return;
        PlayLayer::playGravityEffect(flip);
    }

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
        if (!sim::running && player == m_player1 && !wasDead && player->m_isDead) endMoment(fmt::format("you died {} ticks later", g_tick - g_moment.tick));
        if ((debugGraph() || verboseLog()) && !sim::running && player == m_player1 && !wasDead && player->m_isDead && g_realDeathLogs++ < 300) {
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
        if (g_settingsLogged == this) logSettings(false);
        g_decNote.clear(); g_decRooms.clear();
        PlayLayer::resetLevel();
        g_resetTick = g_tick;
    }

    void onQuit() {
        g_movers.clear(); g_moversLayer = nullptr; g_moversCount = -1;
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

#ifndef PIB_OFFLINE // tests/ play the mod without menus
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
#endif
