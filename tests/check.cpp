// Tests for the mod, written and owned separately from the mod's code.
//
//   g++ -O2 -std=c++23 -fno-access-control -DPIB_OFFLINE -Itests/stub -Isrc tests/check.cpp -o check && ./check
//   ./check [part of a test's name] [-v]     run some of them, -v prints every failure
//   ./check "ball: teleport" -log "press 94"   what the mod says about those runs
//   ./check -part 1/4                        run a quarter of them
//   ./check -set shift-fast-spam 0           play with this setting instead of its default
//   ./check -fresh 7                         the same tests on made-up levels nobody has seen yet
//
// Every test plays a level with the mod's real code. What's right comes from
// the game and from Nathan's rules, never from the mod:
//
//   leaves no trace   a second game without the mod gets the same button
//                     changes on the same ticks. Every tick, both games must
//                     be in exactly the same state: player, layer, orbs,
//                     portals, effects.
//   inputs            the mod only delays: nothing early, lost, invented,
//                     swapped, or later than the Buffer Window. Releases in
//                     cube, ball, UFO, spider and swing go straight through.
//   clicks            an oracle tries every later click there is (world.hpp).
//                     A click you can still be saved from goes through at once.
//                     A click that dooms you waits for the first tick that
//                     doesn't. If there is none, it goes through as played.
//   never worse       in every mode: if you could have been saved from your
//                     own timing, you can be saved from the mod's.
//
// Where the oracle can't decide, or the mod's look-ahead isn't long enough to
// tell (see Oracle::kSafe), nothing is asserted. Moving hazards aren't tested.
#include "world.hpp"

namespace test {
    struct CaseResult { int checks = 0, decided = 0, held = 0, failed = 0, late = 0, orb = 0; std::vector<std::string> why; };
    inline std::map<std::string, int> g_kinds;       // failures by rule
    inline bool g_verbose = false;
    inline std::string g_log;                        // print what the mod says about runs with this in their clicks

    struct Run {
        std::vector<Click> played;                    // what the player did
        std::vector<GJBaseGameLayer::Delivered> sent; // what reached the game
        int died = -1;
        std::set<int> slow;                           // ticks on which the look-ahead used up its time
        std::vector<CCPoint> path;
    };

    // The settings as they come, from Nathan's interview answers. The two that play for you are off.
    inline std::map<std::string, long long> g_set; // -set
    inline std::map<std::string, long long> defaults(int window, bool on = true) {
        std::map<std::string, long long> s{{"enabled", on}, {"debug-graph", 0}, {"buffer-window", window}, {"verbose-log", 0}, {"wave-spam", 0}, {"ship-straight-fly", 0},
            {"wave-click-limit", 8}, {"limit-all-modes", 0}, {"hold-through", 1}, {"far-gap", 60}, {"spam-first-click", 1}, {"remember-clicks", 1}, {"wave-wait", 8}, {"wave-let-go", 0}, {"shift-fast-spam", 0},
            {"unsure-delay", 2}, {"find-cases", 1}};
        for (auto& [k, v] : g_set) s[k] = v;
        return s;
    }

    // The mod remembers over deaths how often your clicks came early. Forgotten before every test, so a
    // test gives the same result alone and in the whole set.
    inline void forget() { g_clicks = Clicks{}; g_frameUsedUs = 0; }

    struct Tester {
        Level const& l; int window; CaseResult& st;
        std::string where;
        std::map<std::string, long long> with;        // settings that aren't at their default
        bool remember = false;                       // the mod still knows the last flight, as in a second try
        Tester(Level const& l, int window, CaseResult& st) : l(l), window(window), st(st) {}

        void fail(std::string const& kind, std::string const& text) {
            ++st.failed; ++g_kinds[kind];
            if (st.why.size() < 400) st.why.push_back(kind + ": " + text + " [" + l.name + ", " + where + "]");
        }
        static std::string at(int t) { return "tick " + std::to_string(t); }

        // Plays the clicks with the mod, next to a plain game that gets what the mod sent.
        Run play(std::vector<Click> const& clicks, int ticks, bool on = true, int settled = 100) {
            if (!remember) forget();
            testgame::settings = defaults(window, on);
            for (auto& [k, v] : with) testgame::settings[k] = v;
            where.clear();
            for (auto const& c : clicks) if (where.size() < 90) where += std::string(where.empty() ? "" : " ") + (c.player ? "P2 " : "") + (c.down ? "press " : "release ") + std::to_string(c.tick);
            where += ", window " + std::to_string(window);
            int now = -1;
            testgame::log = nullptr;
            if (!g_log.empty() && (l.name + ", " + where).find(g_log) != std::string::npos) {
                std::printf("---- %s, %s\n", l.name.c_str(), where.c_str());
                testgame::log = [&now](std::string const& s) { std::printf("  tick %d: %s\n", now, s.c_str()); };
            }
            Run r; r.played = clicks;
            World a(l, true), b(l, false);
            GameManager::get()->m_playLayer = a.g; testgame::playLayer = a.g;
            a.g->resetLevel(); b.g->resetLevel(); a.g->m_fx.clear();
            g_resetTick = g_tick - settled;
            size_t k = 0; bool clean = true;
            for (int t = 0; t < ticks; ++t) {
                now = t; std::vector<Click> clicked; while (k < clicks.size() && clicks[k].tick == t) clicked.push_back(clicks[k++]);
                size_t before = a.g->m_delivered.size();
                auto ns = testgame::fakeNs;
                a.tick(clicked);
                // A press may take 16 ms, a release 8.
                bool pressed = false; for (auto& c : clicked) pressed |= c.down;
                if (testgame::fakeNs - ns > (clicked.empty() || pressed ? 14'000'000 : 7'000'000)) r.slow.insert(t);
                std::vector<Click> same;
                for (size_t i = before; i < a.g->m_delivered.size(); ++i) {
                    auto d = a.g->m_delivered[i]; d.tick = t; r.sent.push_back(d);
                    if (testgame::log) std::printf("  tick %d: the game gets %s%s\n", t, d.down ? "press" : "release", d.player ? " (player 2)" : "");
                    if (!(b.g->m_gameState.m_isDualMode && !l.two && d.player == 1)) same.push_back({t, d.down, d.player});
                }
                b.tick(same);
                r.path.push_back(a.g->m_player1->m_pos);
                if (clean) {
                    ++st.checks;
                    if (auto diff = difference(a, b); !diff.empty()) { clean = false; fail("leaves a trace", at(t) + ": " + diff); }
                }
                if (a.dead()) { r.died = t; break; }
            }
            GameManager::get()->m_playLayer = a.g; testgame::playLayer = a.g;
            a.g->onQuit(); testgame::playLayer = nullptr; GameManager::get()->m_playLayer = nullptr; testgame::log = nullptr;
            return r;
        }

        // Rules about the button that need no look-ahead. One player's changes.
        void inputs(Run const& r, int player, int ticks) {
            ++st.checks;
            int end = r.died >= 0 ? r.died : ticks;
            struct In { int tick; int sent = -1; };
            std::vector<In> in[2]; // releases, presses
            bool game = false;
            for (auto& c : r.played) if (c.player == player) in[c.down].push_back({c.tick});
            for (auto& d : r.sent) {
                if (d.player != player) continue;
                if (d.down == game) return fail("invented input", at(d.tick) + (d.down ? " a second press" : " a second release") + " in a row");
                game = d.down;
                // It's the one made on this very tick, or else the oldest that can still be waiting. A tap
                // let go while the press waits: the release follows on its own tick, up to a window later.
                int limit = window + (d.down ? 0 : window + 1);
                In *found = nullptr, *old = nullptr, *next = nullptr;
                for (auto& i : in[d.down]) {
                    if (i.sent >= 0) { found = old = nullptr; continue; }
                    // Pressed again while this release was still waiting: the game keeps seeing it held.
                    if (!d.down && std::any_of(in[1].begin(), in[1].end(), [&](In const& q) { return q.sent < 0 && q.tick >= i.tick && q.tick < d.tick && q.tick - i.tick <= window; })) continue;
                    if (i.tick == d.tick) { found = &i; break; }
                    if (i.tick > d.tick) { if (!next) next = &i; break; }
                    if (i.tick < d.tick - limit) old = &i; else if (!found) found = &i;
                }
                char const* what = d.down ? " press" : " release";
                if (!found && old) return fail("held too long", at(old->tick) + what + " sent " + std::to_string(d.tick - old->tick) + " ticks later");
                if (!found && next && next->tick - d.tick <= window) return fail("early input", at(d.tick) + " for the" + what + " made on " + at(next->tick));
                if (!found) return fail("invented input", at(d.tick) + what + " the player didn't make");
                found->sent = d.tick;
            }
            for (auto& i : in[1]) {
                if (i.sent >= 0 || i.tick + window + 1 >= end) continue;
                bool fine = false;
                // Clicks made while one is already waiting come out as one click. Whether that
                // wait was right is for the oracle.
                for (auto& q : in[1]) fine |= q.sent >= i.tick && (q.tick < i.tick || q.sent <= i.tick + window);
                // Pressed while the last release was still waiting (above).
                for (auto& q : in[0]) fine |= q.sent < 0 && q.tick <= i.tick && i.tick - q.tick <= window;
                if (!fine) return fail("lost input", at(i.tick) + " press never reached the game");
            }
            // Leave the button alone and the game must end up with what you're doing.
            for (size_t k = 0; k < r.played.size(); ++k) {
                if (r.played[k].player != player) continue;
                int until = end;
                for (size_t n = k + 1; n < r.played.size(); ++n) if (r.played[n].player == player) { until = std::min(until, r.played[n].tick); break; }
                int t = r.played[k].tick + 2 * window + 2;
                if (t >= until) continue;
                bool now = false; for (auto& d : r.sent) if (d.player == player && d.tick <= t) now = d.down;
                if (now != r.played[k].down) return fail("lost input", at(t) + ": the button is " + (now ? "still down in the game, you let go on " : "up in the game, you hold it since ") + at(r.played[k].tick));
            }
        }

        // The rules that need the oracle, for every input made while nothing else was waiting.
        void decisions(Run const& r, Oracle& o) {
            if (l.random()) return;
            for (size_t i = 0; i < r.played.size(); ++i) {
                auto const& c = r.played[i];
                if (c.player || (r.died >= 0 && c.tick >= r.died)) continue;
                // what the game had seen by then
                std::vector<Click> before; size_t sentBefore = 0;
                for (auto& d : r.sent) if (d.player == 0 && d.tick < c.tick) { before.push_back({d.tick, d.down}); ++sentBefore; }
                size_t madeBefore = 0; bool sameTick = false;
                for (auto& q : r.played) if (&q != &c && !q.player) { madeBefore += q.tick < c.tick; sameTick |= q.tick == c.tick; }
                if (madeBefore != sentBefore || sameTick) continue;
                int sent = -1; bool tapped = false;
                { size_t k = 0; for (auto& d : r.sent) if (d.player == 0 && k++ == sentBefore) sent = d.tick; }
                if (sent < 0 && r.died >= 0 && c.tick + window >= r.died) sent = r.died + 1000; // died waiting
                if (sent < 0) continue; // reported as lost
                for (auto& q : r.played) if (!q.player && q.tick > c.tick && q.tick < sent) tapped = true;
                o.replay(before, c.tick);
                if (o.w.dead() || o.w.g->m_gameState.m_isDualMode) continue;
                State s; grab(o.w, s);
                // Does it get through with what you really click from here on?
                // Or are you in a steady beat, and does the next click of that beat save you? Nathan, Dec 23: in spam
                // it should feel like they're spamming how they're spamming. Then no wait is asked for (nor forbidden).
                auto onBeat = [&] {
                    std::vector<int> last; for (auto& q : r.played) if (!q.player && q.tick <= c.tick) last.push_back(q.tick);
                    if (last.size() < 3) return false;
                    int const a = last.back() - last[last.size() - 2], b = last[last.size() - 2] - last[last.size() - 3], beat = (a + b) / 2;
                    if (std::max(a, b) > 30 || std::min(a, b) < 4 || std::abs(a - b) > std::max(a, b) / 3) return false;
                    int good = 0;
                    for (int next = std::max(1, beat - 2); next <= beat + 2; ++next) {
                        put(o.w, s); for (int t = 0; t < next && !o.w.dead(); ++t) o.w.tick(t ? std::vector<Click>{} : std::vector<Click>{{c.tick, c.down}});
                        if (o.w.dead()) continue;
                        State then; grab(o.w, then); good += o.savable(then, c.tick + next, 0, !c.down) == Can::Yes;
                    }
                    return good >= 3;
                };
                auto survives = [&] {
                    if (onBeat()) return true;
                    put(o.w, s); size_t k = 0;
                    for (int t = c.tick; t < c.tick + Oracle::kSafe && !o.w.dead(); ++t) {
                        std::vector<Click> now; for (; k < r.played.size() && r.played[k].tick <= t; ++k) if (r.played[k].tick == t && !r.played[k].player) now.push_back(r.played[k]);
                        o.w.tick(now);
                    }
                    return !o.w.dead();
                };
                judge(o, s, c.tick, c.down, sent - c.tick, tapped, r.slow.count(c.tick), survives);
            }
        }
        void judge(Oracle& o, State const& s, int t, bool down, int wait, bool tapped, bool slow, std::function<bool()> const& survives) {
            bool ship = s.d.m_isShip, robot = s.d.m_isRobot, wave = s.d.m_isDart, dash = s.d.m_isDashing;
            bool lost = wait > 900;
            std::string mode = wave ? "wave" : ship ? "ship" : robot ? "robot" : s.d.m_isBird ? "ufo" : s.d.m_isBall ? "ball" : s.d.m_isSpider ? "spider" : s.d.m_isSwing ? "swing" : "cube";
            std::string what = at(t) + " " + mode + (down ? " press" : " release") + " waited " + (lost ? "until the crash" : std::to_string(wait)) + (slow ? " (look-ahead out of time)" : "");
            if (!down && !wave && !ship && !robot && !dash) {
                ++st.checks;
                if (wait > 0) fail("release held", what);
                return;
            }
            ++st.decided; st.held += wait > 0;
            auto now = o.savable(s, t, 0, down);
            std::string way = o.way();
            constexpr int kSame = 60;
            if (wave || !down) {
                // Timing rules differ; common to all: don't touch what works, never make it worse.
                ++st.checks;
                if (wait > 0) {
                    if (o.alone(s, t, 0, down, Oracle::kSafe) == Oracle::kSafe) {
                        std::vector<CCPoint> a, b; o.alone(s, t, 0, down, kSame, &a); if (!lost) o.alone(s, t, wait, down, kSame, &b);
                        if (a != b) return fail("held for nothing", what + ", but it gets through on its own");
                    }
                    auto then = lost ? Can::No : o.savable(s, t, wait, down);
                    if (now == Can::Yes && then == Can::No) return fail("made worse", what + ": it could be saved, now it can't");
                    if (now == Can::No && then == Can::No && !lost) {
                        // doomed anyway: at least not sooner
                        if (o.alone(s, t, wait, down, 200) < o.alone(s, t, 0, down, 200)) return fail("made worse", what + ": crashes sooner");
                    }
                } else if (now == Can::No && dash) {
                    for (int d = 1; d <= window; ++d) if (o.savable(s, t, d, down) == Can::Yes) { if (slow) { ++st.late; return; } return fail("not saved", what + ": letting go " + std::to_string(d) + " later lives"); }
                }
                if (wave && !dash && !lost) waveRules(o, s, t, down, wait, what, slow, survives);
                if (dash && wait > 0 && now == Can::Yes) return fail("held for nothing", what + " (dash)");
                return;
            }
            // A press in every other mode.
            ++st.checks;
            if (now == Can::Yes) { now = o.press(s, t, 0); if (now != Can::Yes) ++st.orb; }
            std::vector<CCPoint> asPlayed; int lives = o.alone(s, t, 0, true, kSame, &asPlayed);
            auto samePath = [&](int d) { std::vector<CCPoint> b; int n = o.alone(s, t, d, true, kSame, &b); return n == lives && b == asPlayed; };
            if (now == Can::Yes) {
                // Waiting is only fine if it changes nothing, or if the press does nothing
                // yet (in the air, waiting for the orb you're about to reach).
                if (wait == 0 || (!lost && samePath(wait))) return;
                if (!lost && nothing(o, s, t, 0) && o.savable(s, t, wait, true) != Can::No) return;
                return fail("held for nothing", what + ", but you can be saved from it (" + way + ")");
            }
            if (now == Can::Unsure || now == Can::Tight) return;
            // This press dooms you. The first tick that doesn't: one that does something, else one that does nothing.
            int first = -1, idle = -1; bool sure = true, tight = false;
            for (int d = 1; d <= window && sure; ++d) {
                auto c = o.press(s, t, d);
                if (c == Can::Unsure) { sure = false; break; }
                if (c == Can::No) continue;
                if (c == Can::Tight) { tight = true; continue; }
                if (nothing(o, s, t, d)) { if (idle < 0) idle = d; continue; }
                first = d; break;
            }
            if (!sure && first < 0) return;
            if (first < 0 && tight) return;
            if (first < 0) first = idle;
            if (first < 0) { 
                // Out of time, the mod can't know this and may keep looking tick by tick.
                // Nathan (Dec 2): with nothing left to save, a press may wait for a tick where it does nothing.
                if (wait > 0 && !lost && !slow && !nothing(o, s, t, wait)) fail("held for nothing", what + ", but no tick in the window saves you");
                return; }
            // Out of time, your own timing is the rule. How often that costs you a save is counted.
            if (wait == 0 && slow) { ++st.late; return; }
            if (wait == 0) return fail("not saved", what + ": it dooms you, " + std::to_string(first) + " ticks later it doesn't");
            if (lost) return fail("not saved", what + ": " + std::to_string(first) + " ticks would have done");
            if (tapped) { // judged as a tap from the moment you let go: any tick that can be saved will do
                if (o.savable(s, t, wait, true) == Can::No) fail("not saved", what + " (tap): lands where it dooms you, " + std::to_string(first) + " was fine");
                return;
            }
            if (wait < first && o.savable(s, t, wait, true) != Can::No) return;
            if (wait < first) return fail("not saved", what + ": still dooms you, " + std::to_string(first) + " doesn't");
            if (wait > first && !(samePathFrom(o, s, t, first, wait))) fail("held too late", what + ": " + std::to_string(first) + " was enough");
        }
        // Nathan's interview, Dec 23 (the questions are in brackets). "Straight through" is getting past
        // everything without another click.
        //  - What gets straight through goes as played (2; checked above).
        //  - Else, if a wait within the Buffer Window gets straight through a gap at most 60 ticks away,
        //    the input waits for that, also if letting go in time could save it (1, 4, 4b, 7).
        //  - A gap further away is worth 4 ticks at most, if the input can still be fixed (4).
        //    Not demanded if your next clicks do get it through: "never take control of something that would
        //    survive" (Dec 23, 06:50). The mod can't know them, so there either answer is fine.
        //  - A fix only counts if every click and let-go in it lasts 8 ticks or more. An input without one
        //    waits for a tick that has one (3).
        static constexpr int kGapNear = 60, kGapEdge = 4, kFarWait = 4;
        void waveRules(Oracle& o, State const& s, int t, bool down, int wait, std::string const& what, bool slow, std::function<bool()> const& survives) {
            // Nathan, Dec 23: how long a wave input may wait is a setting, Longest Wave Wait. Only a wait that long is asked for.
            int const most = std::min<int>(window, static_cast<int>(testgame::settings["wave-wait"]));
            int crash = o.alone(s, t, 0, down, Oracle::kSafe);
            if (crash >= Oracle::kSafe) return;
            auto through = [&](int d) { return o.alone(s, t, d, down, d + Oracle::kSafe) >= d + Oracle::kSafe; };
            int first = -1; for (int d = 1; d <= window && first < 0; ++d) if (through(d)) first = d;
            ++st.checks;
            if (crash <= kGapNear - kGapEdge) {
                if (first > 0 && first <= most) {
                    if (through(wait)) return;
                    if (slow) { ++st.late; return; }
                    if (survives()) return;
                    return fail("not straight through", what + ": crashes in " + std::to_string(crash) + ", " + std::to_string(first) + " ticks later gets straight through");
                }
                if (o.fixable(s, t, wait, down) != Can::No && (wait == 0 ? o.savable(s, t, 0, down) != Can::Yes || o.fixable(s, t, 0, down) == Can::Yes : true)) return;
                for (int d = 1; d <= most; ++d) if (o.fixable(s, t, d, down) == Can::Yes) {
                    if (slow) { ++st.late; return; }
                    if (survives()) return;
                    return fail("counts on a micro click", what + ": only clicks shorter than 8 ticks save you, " + std::to_string(d) + " ticks later you don't need them");
                }
            } else if (crash > kGapNear + kGapEdge && wait > kFarWait && first > 0 && o.fixable(s, t, 0, down) == Can::Yes)
                fail("waits for a far gap", what + ": the gap is " + std::to_string(crash) + " ticks away and you can still fix it");
        }
        // Does a press d ticks from now change anything in the next 30 ticks?
        bool nothing(Oracle& o, State const& s, int t, int d) {
            std::vector<CCPoint> a, b;
            int n = o.alone(s, t, d, true, d + 30, &a), m = o.alone(s, t, -1, true, d + 30, &b);
            return n == m && a == b;
        }
        bool samePathFrom(Oracle& o, State const& s, int t, int d, int e) {
            std::vector<CCPoint> a, b; o.alone(s, t, d, true, e + 60, &a); o.alone(s, t, e, true, e + 60, &b); return a == b;
        }

        Run full(std::vector<Click> const& clicks, Oracle& o, int ticks = 0) {
            if (!ticks) ticks = l.ticks;
            auto r = play(clicks, ticks);
            inputs(r, 0, ticks);
            decisions(r, o);
            return r;
        }
        // No interference at all: what's sent is what's played.
        void untouched(std::vector<Click> const& clicks, int ticks, bool on, int settled = 100) {
            auto r = play(clicks, ticks, on, settled);
            ++st.checks;
            std::vector<std::tuple<int, bool, int>> a, b;
            for (auto& c : clicks) if (r.died < 0 || c.tick <= r.died) { a.push_back({c.tick, c.down, c.player}); if (l.dual && !l.two) a.push_back({c.tick, c.down, 1}); }
            for (auto& d : r.sent) b.push_back({d.tick, d.down, d.player});
            for (size_t i = 0; i < std::max(a.size(), b.size()); ++i) {
                if (i < a.size() && i < b.size() && a[i] == b[i]) continue;
                auto say = [](auto const& v, size_t i) { return i >= v.size() ? std::string("nothing") : std::string(std::get<1>(v[i]) ? "press " : "release ") + std::to_string(std::get<0>(v[i])); };
                return fail("should not touch this", "you: " + say(a, i) + ", sent: " + say(b, i));
            }
        }
    };

    struct Test { std::string name; std::function<void(CaseResult&)> run; };
    inline std::vector<Test> g_tests;
    inline void add(std::string name, std::function<void(CaseResult&)> f) { g_tests.push_back({std::move(name), std::move(f)}); }

    using Rng = std::mt19937;
    inline int ri(Rng& r, int a, int b) { return a + static_cast<int>(r() % static_cast<unsigned>(b - a + 1)); } // the same on every machine
    inline std::vector<Click> press(int t, int len) { return {{t, true}, {t + len, false}}; }

    // Clicks once, on every tick from `from` to `to`.
    inline void sweep(Level const& l, CaseResult& st, int from, int to, int len, int window = 16, int step = 1) {
        Oracle o(l); Tester k(l, window, st);
        for (int t = from; t <= to; t += step) k.full(press(t, len), o);
    }
    inline float xStep(float speed) { PlayerObject p; p.updateTimeMod(speed, true); return p.xPerTick(); }

    // Where the player starts in each mode. Upside-down cube and robot need a roof to run on.
    inline Level begin(std::string name, Mode m, float speed = 0.9f, bool mini = false, bool flip = false) {
        Level l; l.name = std::move(name); l.mode = m; l.speed = speed; l.mini = mini; l.flip = flip;
        float size = mini ? 0.6f : 1.f, half = (m == Mode::Spider ? 13.5f : m == Mode::Wave ? 10.f : 15.f) * size;
        bool air = m == Mode::Ship || m == Mode::Ufo || m == Mode::Wave || m == Mode::Swing;
        if (air) { l.y = 240; l.ground = false; }
        else if (flip && (m == Mode::Cube || m == Mode::Robot)) { l.objs.push_back(block(3000, 315, 8000, 30)); l.y = 300 - half; }
        else if (flip) { l.portalY = 210; l.y = (m == Mode::Ball ? 330 : 360) - half; if (m == Mode::Spider) l.y = 90 + 270 - half; }
        else l.y = 90 + half;
        if (m == Mode::Ball || m == Mode::Spider) l.portalY = 210;
        return l;
    }
    // The surface the player runs on.
    inline float ground(Level const& l) {
        if (!l.flip) return 90;
        return l.mode == Mode::Cube || l.mode == Mode::Robot ? 300 : l.mode == Mode::Ball ? 330 : 360;
    }
    inline Obj onGround(Level const& l, float x) { return spike(x, ground(l), l.flip); }

#include "cases.hpp"
#include "denouement.hpp"
#include "real.hpp"
#include "realmodes.hpp"
#include "takeover.hpp"
#include "letgo.hpp"
}

int main(int argc, char** argv) {
    using namespace test;
    PlayerObject::factory = [] { return new PIBPlayer(); };
    std::string only; int part = 0, parts = 1;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "-v") g_verbose = true;
        else if (a == "-fresh" && i + 1 < argc) g_fresh = std::atoi(argv[++i]);
        else if (a == "-log" && i + 1 < argc) g_log = argv[++i];
        else if (a == "-set" && i + 2 < argc) { g_set[argv[i + 1]] = std::atoll(argv[i + 2]); i += 2; }
        else if (a == "-part" && i + 1 < argc) std::sscanf(argv[++i], "%d/%d", &part, &parts), --part;
        else only = a;
    }
    addTests();
    addTakeovers();
    letgo::addAll();
    int pass = 0, failed = 0, n = 0; long long checks = 0, decided = 0, held = 0, late = 0, orb = 0;
    std::map<std::string, std::pair<int, int>> groups;
    for (auto& t : g_tests) {
        if (t.name.find(only) == std::string::npos) continue;
        if (n++ % parts != part) continue;
        CaseResult s; forget(); t.run(s);
        auto& g = groups[t.name.substr(0, t.name.find(':'))];
        ++(s.failed ? g.second : g.first); ++(s.failed ? failed : pass);
        checks += s.checks; decided += s.decided; held += s.held; late += s.late; orb += s.orb;
        if (s.failed) {
            std::printf("FAIL %s (%d)\n", t.name.c_str(), s.failed);
            for (size_t i = 0; i < s.why.size() && (g_verbose || i < 2); ++i) std::printf("     %s\n", s.why[i].c_str());
        }
        std::fflush(stdout);
    }
    std::printf("\n");
    for (auto& [k, v] : groups) std::printf("%-28s %4d passed %4d failed\n", k.c_str(), v.first, v.second);
    if (!g_kinds.empty()) std::printf("\n");
    for (auto& [k, v] : g_kinds) std::printf("%-28s %6d times\n", k.c_str(), v);
    if (!g_moved.empty()) std::printf("\nclicks changed in flights that get through as played\n");
    for (auto& [k, v] : g_moved) std::printf("%-52s %6d of %d\n", k.c_str(), v.first, v.second);
    if (!g_costs.empty()) std::printf("\n%-52s %8s %10s %9s\n", "most look-ahead time, in ms", "a tick", "four", "a second");
    for (auto& [k, v] : g_costs) std::printf("%-52s %8.2f %10.2f %9.1f\n", k.c_str(), v.tick, v.frame, v.second);
    if (!g_shares.empty()) std::printf("\n%-52s %6s %8s %12s %10s %6s\n", "players who get through", "runs", "no mod", "without it", "with it", "lost");
    for (auto& [k, v] : g_shares) std::printf("%-52s %6d %7.1f%% %11.1f%% %9.1f%% %6d\n", k.c_str(), v.runs, 100.0 * v.none / v.runs, 100.0 * v.without / v.runs, 100.0 * v.with / v.runs, v.lost);
    std::printf("\nTOTAL: %d passed, %d failed (%lld inputs judged by the oracle, %lld of them held back; %lld saves missed because the look-ahead ran out of time; %lld presses only saved by letting go before an orb, not judged; %lld checks)\n", pass, failed, decided, held, late, orb, checks);
    return failed ? 1 : 0;
}
