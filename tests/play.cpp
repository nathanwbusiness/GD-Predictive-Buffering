// Plays the real mod code (src/main.cpp) offline, on made-up levels, with
// a made-up player who clicks a bit off and reacts late. Prints how often the
// player gets through with the mod off and on, and how much the mod stepped in.
//
//   g++ -O2 -std=c++23 -fno-access-control -DPIB_OFFLINE -Itests/stub -Isrc tests/play.cpp -o play && ./play
//
// It's for comparing timing rules with each other. Whether the mod does the right
// thing, in every mode and with every object, is what check.cpp tests.
#include <Geode/Geode.hpp>
#include <condition_variable>
#include <mutex>
#include <random>
#include <thread>
#include "main.cpp"

#include <cstdio>
#include <sstream>

namespace {
    std::vector<std::string> g_lines;
    bool g_dead = false;

    struct Level {
        std::vector<int> toggles;      // the intended route: ticks where the button changes (first = press)
        std::vector<float> y;          // the intended route's height per tick
        std::vector<float> lo, hi;     // room per tick (player center)
        float step = 0, rise = 0, speed = 0.9f; // per tick: right, and up or down
        bool mini = false;
        int end = 0;
    };
    struct Human {
        double sigma = 3, bias = 0, gain = 0.8;
        int lag = 40;                  // ticks before the player sees where they really are
        bool oneClick = false;         // buffers one click and just holds
    };
    struct Result { int pass = 0, runs = 0, inputs = 0, held = 0; long long heldTicks = 0; int longHolds = 0; double maxUs = 0, sumUs = 0; double reached = 0; };

    float stepOf(float speed) { PlayerObject p; p.updateTimeMod(speed, true); return p.xPerTick(); }

    // Route from gaps between toggles; walls `half` away from it.
    float g_speed = 0.9f; // game speed all levels are made for
    Level fromGaps(std::vector<int> const& gaps, float speed, bool mini = false) {
        Level l; l.speed = speed; l.mini = mini; l.step = stepOf(speed); l.rise = l.step * (mini ? 2 : 1);
        int t = 40; for (int g : gaps) { l.toggles.push_back(t); t += g; }
        l.end = t;
        float y = 2000; int k = 0; bool up = false;
        for (int i = 0; i <= l.end + 200; ++i) {
            while (k < static_cast<int>(l.toggles.size()) && l.toggles[k] == i) { up = !up; ++k; }
            l.y.push_back(y);
            y += up ? l.rise : -l.rise;
        }
        l.lo.assign(l.y.size(), -1e9f); l.hi.assign(l.y.size(), 1e9f);
        return l;
    }
    using Rng = std::mt19937;
    int ri(Rng& r, int a, int b) { return std::uniform_int_distribution<int>(a, b)(r); }
    double rf(Rng& r, double a, double b) { return std::uniform_real_distribution<double>(a, b)(r); }

    // A tunnel that follows the route, `half` units each way, wobbling a little.
    Level tunnel(Rng& r, int gapLo, int gapHi, float half, int n) {
        std::vector<int> g; for (int i = 0; i < n; ++i) g.push_back(ri(r, gapLo, gapHi));
        Level l = fromGaps(g, g_speed);
        for (int i = 20; i < l.end; ++i) { l.lo[i] = l.y[i] - half; l.hi[i] = l.y[i] + half; }
        return l;
    }
    // Open space with narrow gates every so often.
    Level gates(Rng& r, int gapLo, int gapHi, float half, int n) {
        std::vector<int> g; for (int i = 0; i < n; ++i) g.push_back(ri(r, gapLo, gapHi));
        Level l = fromGaps(g, g_speed);
        for (int i = 20; i < l.end; ++i) { l.lo[i] = l.y[i] - 70; l.hi[i] = l.y[i] + 70; }
        for (int t = 60; t < l.end; t += ri(r, 45, 90))
            for (int i = t; i < std::min(l.end, t + 12); ++i) { l.lo[i] = l.y[i] - half; l.hi[i] = l.y[i] + half; }
        return l;
    }
    // A flat corridor to spam through.
    Level spam(Rng& r, int gap, float extra, int n) {
        std::vector<int> g; for (int i = 0; i < n; ++i) g.push_back(gap);
        g[0] = gap / 2;
        Level l = fromGaps(g, g_speed);
        float mn = 1e9, mx = -1e9;
        for (int i = l.toggles[0]; i < l.end; ++i) { mn = std::min(mn, l.y[i]); mx = std::max(mx, l.y[i]); }
        for (int i = l.toggles[0]; i < l.end + 200; ++i) { l.lo[i] = mn - extra; l.hi[i] = mx + extra; }
        (void)r; return l;
    }
    // Weaving freely through open space with things to dodge, none closer than
    // `clear` to the route: the mod should have next to nothing to do.
    Level weave(Rng& r, int gapLo, int gapHi, float clear, int n) {
        std::vector<int> g; for (int i = 0; i < n; ++i) g.push_back(ri(r, gapLo, gapHi));
        Level l = fromGaps(g, g_speed);
        for (int t = 50; t < l.end; t += ri(r, 20, 60)) {
            bool above = ri(r, 0, 1); int len = ri(r, 6, 24);
            float off = clear + static_cast<float>(rf(r, 0, 30));
            float edge = above ? -1e9f : 1e9f;
            for (int i = t; i < std::min(l.end, t + len); ++i) edge = above ? std::max(edge, l.y[i]) : std::min(edge, l.y[i]);
            for (int i = t; i < std::min(l.end, t + len); ++i) { if (above) l.hi[i] = edge + off; else l.lo[i] = edge - off; }
        }
        return l;
    }
    // Nathan's "wave test 1": one press, held up a long diagonal tunnel.
    Level diagonal(Rng& r, float half) {
        (void)r; Level l = fromGaps({160}, g_speed);
        for (int i = 41; i < l.end; ++i) { l.lo[i] = l.y[i] - half; l.hi[i] = l.y[i] + half; }
        return l;
    }

    // The start of a hard zigzag at 4x speed with the mini wave, from Nathan's
    // Denouement log: gaps of 20 to 45 ticks, and only `slack` ticks either
    // way that get through each opening.
    Level zigzag(Rng& r, float slack, int n) {
        std::vector<int> g; for (int i = 0; i < n; ++i) g.push_back(ri(r, 20, 45));
        Level l = fromGaps(g, 1.6f, true);
        float half = 2 * l.rise * (slack + 0.5f);
        for (int i = 41; i < l.end; ++i) { l.lo[i] = l.y[i] - 90; l.hi[i] = l.y[i] + 90; }
        // each opening sits a bit after its corner
        for (size_t k = 0; k < l.toggles.size(); ++k)
            for (int i = l.toggles[k] + 9; i < std::min(l.end, l.toggles[k] + 15); ++i) { l.lo[i] = l.y[i] - half; l.hi[i] = l.y[i] + half; }
        return l;
    }

    // One attempt. Returns true if the player got to the end.
    bool attempt(Level const& l, Human const& h, Rng& r, Result& res, bool trace = false) {
        auto* game = new PIBGameLayer();
        game->m_player1 = new PIBPlayer();
        game->m_player1->m_gameLayer = game;
        auto* p = game->m_player1;
        p->toggleDartMode(true, true); p->updateTimeMod(l.speed, true); if (l.mini) p->m_vehicleSize = 0.6f; p->m_pos = {0, l.y[0]};
        game->m_gameState.m_isFreeMode = true; // no floor or ceiling but the level's own
        game->m_floor = -1e6f;
        game->m_tunnel = [&l](float x, float& lo, float& hi) {
            float t = x / l.step; int i = std::clamp(static_cast<int>(std::lround(t)), 0, static_cast<int>(l.lo.size()) - 1);
            lo = l.lo[i]; hi = l.hi[i];
        };
        testgame::kill = [](PlayerObject* q, GameObject* o) {
            if (sim::running && q == sim::player) { if (!sim::died) { sim::killer = o; sim::deathPos = q->m_pos; sim::deathHow = "wall"; } sim::died = true; return; }
            g_dead = true;
        };
        g_dead = false;
        PIBPlayLayer pl; pl.resetLevel();
        int tick0 = g_tick + 1;
        g_resetTick = g_tick - 100;
        std::normal_distribution<double> noise(h.bias, h.sigma);
        bool btn = false; size_t k = 0; double n = noise(r);
        std::vector<float> seen; std::vector<signed char> mine;
        long long steps0 = testgame::physSteps; (void)steps0;
        int t = 0, holdStart = -1;
        for (; t < l.end && !g_dead; ++t) {
            // where the player thinks they are: what they saw a moment ago,
            // moved on with their own clicks since
            seen.push_back(p->m_pos.y);
            int from = std::max(0, t - h.lag);
            float yhat = seen[from];
            for (int u = from; u < t; ++u) yhat += mine[u] * l.rise;
            if (k < l.toggles.size()) {
                double e = yhat - l.y[t];
                double s = btn ? 1 : -1;
                double shift = (k == 0 || h.oneClick) ? 0 : std::clamp(-h.gain * e / (2 * l.rise * s), -25.0, 25.0);
                if (t >= l.toggles[k] + shift + n) {
                    btn = !btn; ++k; n = noise(r); ++res.inputs;
                    auto t0 = testgame::fakeNs;
                    game->handleButton(btn, 1, true);
                    res.sumUs += (testgame::fakeNs - t0) / 1000.0;
                    res.maxUs = std::max(res.maxUs, (testgame::fakeNs - t0) / 1000.0);
                    if (g_buf[0].pending) { ++res.held; holdStart = t; }
                }
            }
            mine.push_back(btn ? 1 : -1);
            bool was = g_buf[0].pending;
            // GD's order inside a tick (from the logs): move, collide, then commands.
            p->update(0.25f);
            game->checkCollisions(p, 0.25f, false);
            game->processCommands(0.25f, false, true);
            if (holdStart >= 0 && was && !g_buf[0].pending) { int w = t + 1 - holdStart; res.heldTicks += w; if (w > 6) ++res.longHolds; holdStart = -1; }
            if (trace) std::printf("%d x%.0f y%.1f ref%.1f btn%d game%d\n", t, p->m_pos.x, p->m_pos.y, l.y[t], btn, g_buf[0].gdHeld);
        }
        ++res.runs; res.pass += !g_dead; res.reached += double(t) / l.end;
        resetAll(); (void)tick0;
        delete p; delete game;
        return !g_dead;
    }
    // ---- cube and ship ----------------------------------------------------------
    struct Course {
        float speed = 0.9f, floor = 90;
        bool ship = false;
        std::vector<GameObject> boxes;   // sorted by x
        std::vector<float> path, half;   // ship: route height and room per tick
        std::vector<std::pair<int, int>> taps; // cube: press tick and length that work, mid-window
        std::vector<int> orbTaps;        // which of them click an orb
        int end = 0;
    };
    void place(Course& c, GameObjectType type, float x, float y, float w, float h) {
        GameObject o; o.m_objectType = type; o.m_pos = {x, y}; o.m_box = {w, h}; c.boxes.push_back(o);
    }
    struct TestRing : RingObject { PIB_ACTIVATION_HOOKS(RingObject) }; // what the mod hooks onto orbs in GD
    void layOut(Course& c, GJBaseGameLayer& g, std::vector<RingObject*>& rings) {
        std::sort(c.boxes.begin(), c.boxes.end(), [](auto& a, auto& b) { return a.m_pos.x < b.m_pos.x; });
        for (auto& o : c.boxes) {
            if (o.m_objectType == GameObjectType::YellowJumpRing) {
                auto* r = new TestRing(); r->m_objectType = o.m_objectType; r->m_pos = o.m_pos; r->m_box = o.m_box;
                rings.push_back(r); g.m_boxes.push_back(r);
            } else g.m_boxes.push_back(&o);
        }
    }
    // Does this list of taps get a cube, on the floor at tick `from`, to tick `until`?
    bool works(Course& c, std::vector<std::pair<int, int>> const& taps, int from, int until) {
        GJBaseGameLayer g; PlayerObject p; p.m_gameLayer = &g; g.m_player1 = &p; g.m_floor = c.floor;
        p.updateTimeMod(c.speed, true); p.m_pos = {from * p.xPerTick(), c.floor + 15}; p.m_isOnGround = true;
        std::vector<RingObject*> rings; layOut(c, g, rings);
        bool dead = false;
        testgame::kill = [&](PlayerObject*, GameObject*) { dead = true; };
        for (int t = from; t < until && !dead; ++t) {
            for (auto& q : taps) { if (q.first == t) p.pushButton(PlayerButton::Jump); if (q.first + q.second == t) p.releaseButton(PlayerButton::Jump); }
            p.resetTouchedRings(false); p.update(0.25f); g.checkCollisions(&p, 0.25f, false);
        }
        for (auto* r : rings) delete r;
        return !dead;
    }
    // Jumps over spikes; `orbs` puts an orb over some of the longer spike pits.
    // The made-up player aims for the middle of the ticks that work.
    Course cube(Rng& r, int spikes, int spaceLo, int spaceHi, bool orbs, int n) {
        Course c; c.speed = g_speed; float step = stepOf(c.speed); float x = 260;
        for (int i = 0; i < n; ++i) {
            bool orb = orbs && ri(r, 0, 1);
            int len = orb ? 6 : ri(r, std::max(1, spikes - 1), spikes);
            auto had = c.boxes; auto taps = c.taps; c.boxes.clear(); // each jump starts and ends on the floor
            for (int k = 0; k < len; ++k) place(c, GameObjectType::Hazard, x + 30.f * k, c.floor + 13, 6, 12);
            if (orb) place(c, GameObjectType::YellowJumpRing, x + 75, c.floor + 75, 40, 40);
            int from = static_cast<int>((x - 170) / step), to = static_cast<int>((x + 30.f * len) / step), done = static_cast<int>((x + 30.f * len + 40) / step);
            if (!taps.empty()) from = std::max(from, taps.back().first + taps.back().second + 1);
            bool ok = false;
            if (!orb) {
                int a = -1, b = -1;
                for (int t = from; t < to; ++t) { if (works(c, {{t, 10}}, from, done)) { if (a < 0) a = t; b = t; } else if (a >= 0) break; }
                if (a >= 0) { taps.push_back({(a + b) / 2, 10}); ok = true; }
            } else {
                std::vector<std::pair<int, int>> all;
                for (int t = from; t < to; t += 3) for (int u = t + 20; u < t + 110; u += 3) { if (works(c, {{t, 10}, {u, 10}}, from, done + 30)) all.push_back({t, u}); }
                if (!all.empty()) { 
                    double mt = 0, mu = 0; for (auto& q : all) { mt += q.first; mu += q.second; }
                    mt /= double(all.size()); mu /= double(all.size());
                    auto m = *std::min_element(all.begin(), all.end(), [&](auto& a, auto& b) {
                        return std::hypot(a.first - mt, a.second - mu) < std::hypot(b.first - mt, b.second - mu); });
                    taps.push_back({m.first, 10}); c.orbTaps.push_back(static_cast<int>(taps.size())); taps.push_back({m.second, 10}); ok = true; }
            }
            if (!ok) { c.boxes = had; x += 60; continue; }
            c.boxes.insert(c.boxes.begin(), had.begin(), had.end());
            c.taps = taps; x += 30.f * len + static_cast<float>(ri(r, spaceLo, spaceHi));
        }
        c.end = static_cast<int>((x + 60) / step);
        return c;
    }
    Course ship(Rng& r, float half, double swing, int ticks) {
        Course c; c.ship = true; c.speed = g_speed; c.end = ticks; c.floor = -1e6f;
        double a = rf(r, 0, 6.28), b = rf(r, 0, 6.28);
        for (int t = 0; t < ticks + 300; ++t) {
            c.path.push_back(static_cast<float>(2000 + swing * (std::sin(t / 80.0 + a) - std::sin(a)) + swing * 0.6 * (std::sin(t / 50.0 + b) - std::sin(b))));
            c.half.push_back(t < 60 ? 1e6f : half);
        }
        return c;
    }
    bool drive(Course& c, Human const& h, Rng& r, Result& res, bool trace) {
        auto* game = new PIBGameLayer(); auto* p = new PIBPlayer();
        game->m_player1 = p; p->m_gameLayer = game; game->m_floor = c.floor;
        p->updateTimeMod(c.speed, true); if (c.ship) p->toggleFlyMode(true, true);
        game->m_gameState.m_isFreeMode = true;
        p->m_pos = {0, c.ship ? c.path[0] : c.floor + 15}; p->m_isOnGround = !c.ship;
        std::vector<RingObject*> rings; layOut(c, *game, rings);
        float step = stepOf(c.speed);
        if (c.ship) game->m_tunnel = [&](float x, float& lo, float& hi) {
            int i = std::clamp(static_cast<int>(std::lround(x / step)), 0, static_cast<int>(c.path.size()) - 1);
            lo = c.path[i] - c.half[i]; hi = c.path[i] + c.half[i];
        };
        testgame::kill = [](PlayerObject* q, GameObject* o) {
            if (sim::running && q == sim::player) { if (!sim::died) { sim::killer = o; sim::deathPos = q->m_pos; sim::deathHow = "crash"; } sim::died = true; return; }
            g_dead = true;
        };
        g_dead = false; PIBPlayLayer pl; pl.resetLevel(); g_resetTick = g_tick - 100;
        std::normal_distribution<double> noise(h.bias, h.sigma), wobble(0, 1);
        size_t next = 0; double off = noise(r); int up = -1, jumped = 0; // cube: the next tap, how far off it is, when to let go
        bool btn = false; int t = 0, holdStart = -1, wait = 0; std::vector<double> ys, vs; double err = 0; bool wasHeld = false;
        auto change = [&](bool down) {
            if (down == btn) return;
            btn = down; ++res.inputs; auto t0 = testgame::fakeNs;
            game->handleButton(btn, 1, true);
            double us = (testgame::fakeNs - t0) / 1000.0; res.sumUs += us; res.maxUs = std::max(res.maxUs, us);
            if (g_buf[0].pending && holdStart < 0) { ++res.held; holdStart = t; }
        };
        for (; t < c.end && !g_dead; ++t) {
            if (!c.ship) {
                if (t == up) change(false);
                // An orb is clicked by where the jump before it really went.
                bool orb = std::count(c.orbTaps.begin(), c.orbTaps.end(), static_cast<int>(next)) > 0;
                if (next < c.taps.size() && !btn && t >= c.taps[next].first + (orb ? jumped - c.taps[next - 1].first : 0) + off) {
                    change(true); up = t + c.taps[next].second; ++next; off = noise(r);
                }
            }
            else {
                ys.push_back(p->m_pos.y); vs.push_back(p->m_yVelocity);
                if (t % 12 == 0) err = wobble(r) * h.sigma;
                if (--wait <= 0) {
                    // sees a moment ago, moves that on, and steers for a point ahead
                    int s = std::max(0, t - 8); double y = ys[s] + vs[s] * 0.25 * (t - s) + err;
                    int ahead = 24; double want = (c.path[t + ahead] - y) / (0.25 * ahead);
                    bool down = vs[s] + (btn ? 0.8 : -0.55) < want;
                    if (down != btn) { change(down); wait = 5 + ri(r, 0, 4); }
                }
            }
            bool was = g_buf[0].pending;
            if (!c.ship && g_buf[0].gdHeld && !wasHeld) jumped = t;
            wasHeld = g_buf[0].gdHeld;
            p->resetTouchedRings(false); // GD does this every tick
            p->update(0.25f); game->checkCollisions(p, 0.25f, false); game->processCommands(0.25f, false, true);
            if (holdStart >= 0 && was && !g_buf[0].pending) { int w = t + 1 - holdStart; res.heldTicks += w; if (w > 6) ++res.longHolds; holdStart = -1; }
            if (trace) std::printf("%d x%.0f y%.1f v%.2f btn%d game%d\n", t, p->m_pos.x, p->m_pos.y, p->m_yVelocity, btn, g_buf[0].gdHeld);
        }
        ++res.runs; res.pass += !g_dead; res.reached += double(t) / c.end;
        resetAll(); for (auto* q : rings) delete q; delete p; delete game;
        return !g_dead;
    }
}

int main(int argc, char** argv) {
    // play <runs> <window> [case substring] [run number to print]
    int runs = argc > 1 ? std::atoi(argv[1]) : 200;
    int window = argc > 2 ? std::atoi(argv[2]) : 18;
    PlayerObject::factory = [] { return new PIBPlayer(); };
    testgame::settings = {{"enabled", 1}, {"debug-graph", 0}, {"buffer-window", window}, {"verbose-log", 0},
        {"wave-spam", 0}, {"ship-straight-fly", 0}, {"wave-click-limit", 8}, {"limit-all-modes", 0}, {"hold-through", 1}, {"far-gap", 60}, {"remember-clicks", 1}, {"wave-wait", 8}, {"wave-let-go", 0},
        {"spam-first-click", 1}, {"shift-fast-spam", 0}, {"unsure-delay", 2}, {"find-cases", 1}};
    if (getenv("SET")) { std::stringstream s(getenv("SET")); std::string k; long long v; while (s >> k >> v) testgame::settings[k] = v; } // e.g. SET="wave-spam 1"
    struct Case { char const* name; std::function<Level(Rng&)> make; Human h; std::function<Course(Rng&)> course; };
    if (char const* v = getenv("SPEED")) g_speed = static_cast<float>(std::atof(v)); // 0.7, 0.9, 1.1, 1.3, 1.6
    int seed = getenv("SEED") ? std::atoi(getenv("SEED")) : 1000;
    std::vector<Case> cases;
    bool worse = false; // the mod costs you clearly more runs than it saves on some level
    auto add = [&](char const* n, std::function<Level(Rng&)> f, Human h) { cases.push_back({n, f, h, {}}); };
    auto add2 = [&](char const* n, std::function<Course(Rng&)> f, Human h) { cases.push_back({n, {}, h, f}); };
    auto play = [](Case& c, Rng& rng, Result& r, bool trace = false) {
        if (c.course) { Course k = c.course(rng); return drive(k, c.h, rng, r, trace); }
        Level l = c.make(rng); return attempt(l, c.h, rng, r, trace);
    };
    Human good{2.5, 0}, ok{4, 0}, early{3, -5}, late{3, 3};
    add("tunnel slow, tight",   [](Rng& r) { return tunnel(r, 40, 70, 13, 14); }, good);
    add("tunnel slow, tight, early clicks", [](Rng& r) { return tunnel(r, 40, 70, 13, 14); }, early);
    add("tunnel slow, wide",    [](Rng& r) { return tunnel(r, 40, 70, 24, 14); }, ok);
    add("tunnel fast, tight",   [](Rng& r) { return tunnel(r, 16, 34, 11, 20); }, good);
    add("tunnel fast, tight, early clicks", [](Rng& r) { return tunnel(r, 16, 34, 11, 20); }, early);
    add("tunnel fast, wide",    [](Rng& r) { return tunnel(r, 16, 34, 20, 20); }, ok);
    add("gates",                [](Rng& r) { return gates(r, 30, 60, 10, 16); }, good);
    add("gates, early clicks",  [](Rng& r) { return gates(r, 30, 60, 10, 16); }, early);
    add("gates, late clicks",   [](Rng& r) { return gates(r, 30, 60, 10, 16); }, late);
    add("spam, tight",          [](Rng& r) { return spam(r, 14, 9, 40); }, good);
    add("spam, roomy",          [](Rng& r) { return spam(r, 20, 18, 30); }, ok);
    add("weave, open",          [](Rng& r) { return weave(r, 25, 60, 26, 16); }, ok);
    add("weave, fast",          [](Rng& r) { return weave(r, 14, 40, 22, 24); }, ok);
    add("weave, open, early clicks", [](Rng& r) { return weave(r, 25, 60, 26, 16); }, early);
    add("one click, diagonal, early", [](Rng& r) { return diagonal(r, 5); }, Human{3, -8, 0, 40, true});
    add("zigzag, 4x mini, early clicks", [](Rng& r) { return zigzag(r, 1.5f, 6); }, Human{2, -7});
    add("zigzag, 4x mini",      [](Rng& r) { return zigzag(r, 1.5f, 6); }, Human{2, 0});
    add("zigzag, 4x mini, roomy", [](Rng& r) { return zigzag(r, 5, 12); }, Human{3, 0});
    add("zigzag, 4x mini, roomy, early", [](Rng& r) { return zigzag(r, 5, 12); }, Human{3, -7});
    add2("cube, triple spikes",             [](Rng& r) { return cube(r, 3, 150, 300, false, 12); }, Human{2, 0});
    add2("cube, triple spikes, early",      [](Rng& r) { return cube(r, 3, 150, 300, false, 12); }, Human{3, -12});
    add2("cube, close jumps, early",        [](Rng& r) { return cube(r, 2, 100, 160, false, 16); }, Human{4, -10});
    add2("cube, orbs",                      [](Rng& r) { return cube(r, 3, 160, 300, true, 10); }, Human{2, 0});
    add2("cube, orbs, early",               [](Rng& r) { return cube(r, 3, 160, 300, true, 10); }, Human{2, -10});
    add2("ship, tight",                     [](Rng& r) { return ship(r, 17, 20, 1600); }, Human{12, 0});
    add2("ship, roomy",                     [](Rng& r) { return ship(r, 40, 24, 1600); }, Human{26, 0});
    if (argc > 4) { // one attempt, tick by tick, with the mod's own notes
        for (auto& c : cases) if (std::string(c.name).find(argv[3]) != std::string::npos) {
            Rng rng(seed + std::atoi(argv[4])); Result r;
            testgame::log = [](std::string const& s) { std::printf("  %s\n", s.c_str()); };
            testgame::settings["debug-graph"] = argc > 5;
            testgame::settings["verbose-log"] = 1;
            std::printf("%s: %s\n", c.name, play(c, rng, r, true) ? "made it" : "died");
            return 0;
        }
    }
    if (window >= 40) add("one click, diagonal, very early", [](Rng& r) { return diagonal(r, 5); }, Human{3, -26, 0, 40, true});
    std::printf("%-36s %8s %8s | %6s %6s %6s %6s %9s %6s %6s\n", "", "mod off", "mod on", "held%", "avg", ">6 %", "extra%", "reach", "avg us", "max us");
    double sumOff = 0, sumOn = 0; long long inputs = 0, held = 0, ticks = 0;
    for (auto& c : cases) {
        if (argc > 3 && std::string(c.name).find(argv[3]) == std::string::npos) continue;
        Result r[2];
        std::vector<bool> fine(runs);
        int needless = 0, fineInputs = 0; // inputs moved in runs that get through without the mod
        for (int on = 0; on < 2; ++on) {
            testgame::settings["enabled"] = on;
            for (int i = 0; i < runs; ++i) {
                Rng rng(seed + i);
                int h0 = r[on].held, i0 = r[on].inputs;
                bool ok = play(c, rng, r[on]);
                if (!on) fine[i] = ok; else if (fine[i]) { needless += r[on].held - h0; fineInputs += r[on].inputs - i0; }
            }
        }
        auto& q = r[1];
        if (runs >= 40 && r[0].pass - q.pass > runs / 10) { worse = true; std::printf("WORSE WITH THE MOD: "); }
        std::printf("%-36s %7.1f%% %7.1f%% | %5.1f%% %6.1f %5.1f%% %5.1f%% %.2f>%.2f %6.0f %6.0f\n", c.name, 100.0 * r[0].pass / runs, 100.0 * q.pass / runs,
            100.0 * q.held / std::max(1, q.inputs), double(q.heldTicks) / std::max(1, q.held), 100.0 * q.longHolds / std::max(1, q.inputs), 100.0 * needless / std::max(1, fineInputs), r[0].reached / runs, q.reached / runs, q.sumUs / std::max(1, q.inputs), q.maxUs);
        sumOff += 100.0 * r[0].pass / runs; sumOn += 100.0 * q.pass / runs; inputs += q.inputs; held += q.held; ticks += q.heldTicks;
    }
    std::printf("%-36s %7.1f%% %7.1f%% | %5.1f%% %6.1f\n", "average", sumOff / cases.size(), sumOn / cases.size(), 100.0 * held / inputs, double(ticks) / std::max(1LL, held));
    return worse;
}
