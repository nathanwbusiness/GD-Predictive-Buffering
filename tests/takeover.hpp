// Ship Straight Fly and Wave Spam, the two settings that press and let go for you.
// Included by check.cpp inside namespace test.
//
// Nathan, Dec 23: straight fly must not throw off a ship that would normally survive, going upward or
// doing normal ship things, and "I want it to be like wave spam, where it will never take control of
// something that would survive and throw you off balance." So:
//
//   leaves you alone   a flight that gets through on the player's own clicks reaches the game exactly as
//                      played, with the setting on and off. In wave the other settings may delay a click
//                      for more space, so there Wave Spam may not change more clicks than they do, and
//                      nobody may kill a spam that gets through. Only spams where every click could also
//                      be fixed with clicks of 8 ticks or more count (question 3).
//   hands on           the same with a player who watches the screen and reacts to what the mod does. Who
//                      gets through without it, gets through with it.
//   lag                the look-ahead time while a setting is on, tick by tick, stays far below a frame.
//   helps              where such a player often crashes in a level corridor, more get through with it.
//
// This isn't asking for the impossible: a mod that only touches the button when waiting one more tick
// would leave no way out passes all three.

// Someone at the button. They see the ship a moment late, aim for the way through and are never exact.
struct Pilot {
    std::vector<float> path;   // where they want to be, per tick
    float wobble = 6;          // how far off they judge their height
    int rest = 5, spread = 6;  // a change of the button comes at least `rest` ticks after the last, up to `spread` later
    std::vector<int> beat;     // wave: when they mean to change the button instead
    float rise = 0;            // wave: up or down per tick
    double jitter = 0;         // wave: ticks a click is off
    double early = 0;          // wave: the share of clicks that come 6 to 14 ticks too soon
    std::vector<float> rises;  // wave: the same per tick, below 0 upside down, where portals change it
    std::vector<char> kinds;   // any mode, per tick: s they steer (ship, swing), w the wave, u the ufo, c they click in time
    float riseAt(int t) const { return rises.empty() ? rise : rises[std::min<size_t>(t, rises.size() - 1)]; }
};
struct Hands {
    Pilot const& p; Rng r; bool btn = false; int wait = 0; float err = 0;
    std::vector<double> y, v; std::vector<signed char> mine; size_t next = 0; double off = 0;
    Hands(Pilot const& p, unsigned seed) : p(p), r(seed) { off = bell() * p.jitter; }
    double bell() { double s = 0; for (int i = 0; i < 12; ++i) s += r() / 4294967296.0; return s - 6; } // the same on every machine
    void roll() { off = bell() * p.jitter; if (p.early > 0 && r() / 4294967296.0 < p.early) off -= ri(r, 6, 14); }
    std::vector<Click> steer(int t, PlayerObject* q) {
        bool change = false;
        if (t % 12 == 0) err = static_cast<float>(bell() * p.wobble);
        if (--wait <= 0) {
            int s = std::max(0, t - 8), ahead = 24;
            double at = y[s] + v[s] * 0.225 * (t - s) + err, want = (p.path[std::min<size_t>(t + ahead, p.path.size() - 1)] - at) / (0.225 * ahead);
            bool flip = q->m_isUpsideDown, down = (v[s] + ((btn != flip) ? 0.8 : -0.55) < want) != flip;
            if (down != btn) { btn = down; change = true; wait = p.rest + ri(r, 0, p.spread); }
        }
        mine.push_back(btn ? 1 : -1);
        return change ? std::vector<Click>{{t, btn}} : std::vector<Click>{};
    }
    std::vector<Click> tick(int t, PlayerObject* q) {
        y.push_back(q->m_pos.y); v.push_back(q->m_yVelocity);
        bool change = false;
        if (!p.kinds.empty() && p.kinds[std::min<size_t>(t, p.kinds.size() - 1)] == 's') {
            while (next < p.beat.size() && p.beat[next] <= t) ++next;
            return steer(t, q);
        }
        if (!p.kinds.empty() && p.kinds[std::min<size_t>(t, p.kinds.size() - 1)] != 'w') {
            // The clicks in their own time; out of a ship the button may have to change first.
            if (btn != (next % 2 == 1)) { btn = !btn; mine.push_back(btn ? 1 : -1); return {{t, btn}}; }
            double shift = 0;
            if (p.kinds[std::min<size_t>(t, p.kinds.size() - 1)] == 'u' && t > 40) shift = std::clamp(0.4 * (y[t - 40] - p.path[t - 40]) * (q->m_isUpsideDown ? -1 : 1), -4.0, 4.0); // too high: a bit later
            if (next < p.beat.size() && t >= p.beat[next] + shift + off) { change = true; ++next; btn = !btn; roll(); }
            mine.push_back(btn ? 1 : -1);
        } else if (!p.beat.empty()) {
            // They know where they were 40 ticks ago and what they clicked since, and click a bit sooner or later to get back.
            if (next < p.beat.size()) {
                int s = std::max(0, t - 40); double at = y[s]; for (int u = s; u < t; ++u) at += mine[u] * p.riseAt(u);
                double shift = next ? std::clamp(-0.8 * (at - p.path[t]) / (2 * p.riseAt(t) * (btn ? 1 : -1)), -4.0, 4.0) : 0;
                if (t >= p.beat[next] + shift + off) { change = true; ++next; roll(); }
            }
            if (change) btn = !btn;
            mine.push_back(btn ? 1 : -1);
        } else return steer(t, q);
        return change ? std::vector<Click>{{t, btn}} : std::vector<Click>{};
    }
};

struct Flight { bool lived = false; std::vector<Click> clicks; std::vector<GJBaseGameLayer::Delivered> sent; int died = -1; std::vector<float> y; std::vector<double> us; }; // us: look-ahead time per tick
// The player at the button, in the game with the mod or without.
inline Flight fly(Level const& l, Pilot const& p, unsigned seed, int ticks, bool modded, std::map<std::string, long long> const& with = {}, bool again = false) { // again: the mod still knows the try before
    testgame::settings = defaults(16); for (auto& [k, v] : with) testgame::settings[k] = v;
    int now = -1; testgame::log = nullptr; if (!again) forget();
    if (modded && !g_log.empty() && (l.name + ", player " + std::to_string(seed) + ".").find(g_log) != std::string::npos) {
        std::printf("---- %s, player %u, straight fly %lld, wave spam %lld\n", l.name.c_str(), seed, testgame::settings["ship-straight-fly"], testgame::settings["wave-spam"]);
        testgame::log = [&now](std::string const& s) { std::printf("  tick %d: %s\n", now, s.c_str()); };
    }
    World w(l, modded); GameManager::get()->m_playLayer = w.g; testgame::playLayer = w.g;
    if (modded) { w.g->resetLevel(); g_resetTick = g_tick - 100; }
    Hands h(p, seed); Flight f;
    for (int t = 0; t < ticks; ++t) {
        now = t; auto c = h.tick(t, w.g->m_player1); for (auto& q : c) f.clicks.push_back(q);
        auto before = testgame::fakeNs; w.tick(c);
        // A click has its own look-ahead with its own limit, whether the setting is on or not.
        f.us.push_back(!c.empty() ? 0 : static_cast<double>(testgame::fakeNs - before) / 1000);
        if (testgame::log) std::printf("  tick %d: y %.1f, speed %.2f, you %s, the game %s\n", t, w.g->m_player1->m_pos.y, w.g->m_player1->m_yVelocity, h.btn ? "hold" : "-", w.g->m_player1->m_holdingButtons[1] ? "holds" : "-"); f.y.push_back(w.g->m_player1->m_pos.y);
        if (w.dead()) { f.died = t; break; }
    }
    f.lived = f.died < 0;
    if (modded) { f.sent = w.g->m_delivered; w.g->onQuit(); }
    testgame::log = nullptr; testgame::playLayer = nullptr; GameManager::get()->m_playLayer = nullptr;
    return f;
}

inline constexpr int kFlight = 600, kBeyond = 200; // ticks judged, and how much further the player has to get for it to count as survived

// Walls along a path, `room` from the edge of the icon.
inline void corridor(Level& l, std::vector<float> const& path, float room, int from, int to) {
    float s = xStep(l.speed), icon = (l.mode == Mode::Wave ? 5.f : 15.f) * (l.mini ? 0.6f : 1.f);
    for (int t = from; t < to; t += 6) {
        float hi = -1e9f, lo = 1e9f; for (int u = std::max(0, t - 3); u <= t + 3; ++u) { hi = std::max(hi, path[u]); lo = std::min(lo, path[u]); }
        l.objs.push_back({Type::Hazard, t * s, hi + room + icon + 30, 6 * s, 60, 8});
        l.objs.push_back({Type::Hazard, t * s, lo - room - icon - 30, 6 * s, 60, 8});
    }
}

struct FlightKind { char const* name; float room; float wobble; std::function<float(int t, float a)> path; }; // a: 0 to 1, differs per level
inline std::vector<FlightKind> flights() {
    auto wave = [](float t) { return std::sin(t); };
    return {
        {"climbing slowly", 40, 5, [](int t, float a) { return t * (0.08f + 0.2f * a); }},
        {"climbing", 45, 5, [](int t, float a) { return t * (0.35f + 0.6f * a); }},
        {"diving slowly", 40, 5, [](int t, float a) { return -t * (0.08f + 0.2f * a); }},
        {"diving", 45, 5, [](int t, float a) { return -t * (0.35f + 0.6f * a); }},
        {"small curves", 40, 5, [=](int t, float a) { return (10 + 14 * a) * wave(t / (28 + 20 * a)); }},
        {"big curves", 45, 5, [=](int t, float a) { return (45 + 30 * a) * wave(t / (55 + 15 * a)); }},
        {"steps up and down", 60, 5, [](int t, float a) { int k = t / 90; return (k % 2 ? 1.f : 0.f) * (25 + 30 * a); }},
        {"level, then up", 45, 5, [](int t, float a) { return std::max(0, t - 200) * (0.3f + 0.5f * a); }},
        {"level, then down", 45, 5, [](int t, float a) { return -std::max(0, t - 200) * (0.3f + 0.5f * a); }},
        {"nothing near", 1000, 14, [=](int t, float a) { return 30 * wave(t / (40 + 30 * a)) + 12 * wave(t / 17.f); }},
        {"level, roomy", 40, 6, [](int, float) { return 0.f; }},
        {"level, tight", 9, 3, [](int, float) { return 0.f; }},
    };
}
inline std::string size(float speed, bool mini, bool flip) { return "speed " + std::format("{}", speed) + (mini ? ", mini" : "") + (flip ? ", upside down" : ""); }

// What the mod did to a flight that needed nothing.
inline std::map<std::string, std::pair<int, int>> g_moved; // of clicks that get through: changed, all
// Returns the share of clicks changed (up to the crash, if there is one); more than `allowed` is a failure.
inline double sameClicks(Tester& k, Run const& got, Run const& want, char const* setting, double allowed = 0) {
    ++k.st.checks;
    size_t i = 0; while (i < got.sent.size() && i < want.sent.size() && got.sent[i].tick == want.sent[i].tick && got.sent[i].down == want.sent[i].down) ++i;
    if (i == got.sent.size() && i == want.sent.size()) { g_moved[setting].second += static_cast<int>(want.sent.size()); return 0; }
    int moved = 0; std::set<std::pair<int, bool>> a, b; for (auto& d : got.sent) a.insert({d.tick, d.down}); for (auto& d : want.sent) if (got.died < 0 || d.tick <= got.died) b.insert({d.tick, d.down});
    for (auto& q : b) moved += !a.count(q);
    g_moved[setting].first += moved; g_moved[setting].second += static_cast<int>(b.size());
    float off = 0; for (size_t t = 0; t < std::min(got.path.size(), want.path.size()); ++t) off = std::max(off, std::abs(got.path[t].y - want.path[t].y));
    int at = std::min(i < got.sent.size() ? got.sent[i].tick : 1 << 30, i < want.sent.size() ? want.sent[i].tick : 1 << 30);
    std::string how = std::string(setting) + " changes " + std::to_string(moved) + " of " + std::to_string(b.size()) + " clicks from tick " + std::to_string(at) + ", up to " + std::to_string(static_cast<int>(off)) + " units off your way";
    if (got.died >= 0) k.fail("kills a flight that survives", how + ", crash on tick " + std::to_string(got.died));
    else if (allowed == 0 || moved > allowed * static_cast<double>(b.size())) k.fail("takes over what survives", how);
    return static_cast<double>(moved) / static_cast<double>(std::max<size_t>(1, b.size()));
}

// Plays flights that survive on their own, and wants them back untouched. `make` gives the level for player i.
inline void leaveAlone(CaseResult& st, std::function<Level(Pilot&, unsigned)> const& make, unsigned seed, char const* key, char const* what) {
    int flown = 0;
    for (unsigned i = 0; i < 60 && flown < 5; ++i) {
        Pilot p; Level l = make(p, i);
        auto f = fly(l, p, seed + i, kFlight + kBeyond, false); if (!f.lived) continue;
        std::vector<Click> c; for (auto& q : f.clicks) if (q.tick < kFlight) c.push_back(q);
        Run plain; for (auto& q : c) plain.sent.push_back({q.tick, q.down, 0});
        bool fine = true;
        { World w(l, false); size_t j = 0; for (int t = 0; t < kFlight; ++t) { std::vector<Click> now; while (j < c.size() && c[j].tick == t) now.push_back(c[j++]); w.tick(now); plain.path.push_back(w.g->m_player1->m_pos); } }
        if (l.mode == Mode::Wave) {
            Oracle o(l); std::vector<State> at(c.size()); size_t j = 0;
            o.w.begin(); o.w.g->m_player1->m_holdingButtons[1] = false;
            for (int t = 0; t < kFlight && j < c.size(); ++t) { std::vector<Click> now; if (c[j].tick == t) { grab(o.w, at[j]); now.push_back(c[j++]); } o.w.tick(now); }
            for (j = 0; j < c.size() && fine; ++j) fine = o.fixable(at[j], c[j].tick, 0, c[j].down) == Can::Yes;
        }
        if (!fine) continue;
        ++flown;
        Tester k(l, 16, st); double allowed = 0; CaseResult aside;
        if (l.mode == Mode::Wave) { forget(); Tester q(l, 16, aside); allowed = key ? sameClicks(q, q.play(c, kFlight), plain, "(same spams, Wave Spam off)", 1) : 1; }
        if (key) k.with = {{key, 1}};
        forget(); auto r = k.play(c, kFlight); k.where = "player " + std::to_string(seed + i); sameClicks(k, r, plain, what, allowed);
    }
    ++st.checks; if (flown < 3) { ++st.failed; st.why.push_back("only " + std::to_string(flown) + " survive: this tests nothing"); }
}

struct Shares { int runs = 0, none = 0, without = 0, with = 0, lost = 0; };
inline void judgeHands(Tester& k, Level const& l, Pilot const& p, unsigned seed, char const* key, Shares& n, bool roomy = false) {
    bool none = fly(l, p, seed, kFlight, false).lived; n.none += none;
    auto off = fly(l, p, seed, kFlight, true);
    // Wave, with the settings as they come: a spam that gets through by itself still gets through.
    if (l.mode == Mode::Wave && none && !off.lived && roomy) { k.where = "player " + std::to_string(seed); k.fail("throws you off your spam", "gets through without the mod, crashes on tick " + std::to_string(off.died) + " with it"); }
    auto on = fly(l, p, seed, kFlight, true, {{key, 1}});
    ++n.runs; n.without += off.lived; n.with += on.lived; ++k.st.checks;
    if (off.lived && !on.lived) { ++n.lost; k.where = "player " + std::to_string(seed); k.fail("throws you off", "gets through without it, crashes on tick " + std::to_string(on.died) + " with it"); }
}
// Nathan, Dec 23: "it was extremely laggy when it activated." The game runs 240 ticks a second. At 60 fps
// a frame is 4 ticks and 16.7 ms, at 240 fps one tick and 4.2 ms, and the game needs most of that itself.
//   one tick: 1 ms at most.   four in a row: 2 ms.   a second of play: 50 ms, 5% of the time.
struct Cost { double tick = 0, frame = 0, second = 0; };
inline std::map<std::string, Cost> g_costs;
inline void judgeCost(Tester& k, Flight const& f, unsigned seed, char const* setting) {
    auto worst = [&](int n) { double most = 0, sum = 0; for (int i = 0; i < static_cast<int>(f.us.size()); ++i) { sum += f.us[i]; if (i >= n) sum -= f.us[i - n]; most = std::max(most, sum); } return most / 1000; };
    double tick = worst(1), frame = worst(4), second = worst(240);
    auto& c = g_costs[setting]; c.tick = std::max(c.tick, tick); c.frame = std::max(c.frame, frame); c.second = std::max(c.second, second);
    ++k.st.checks; k.where = "player " + std::to_string(seed);
    if (tick > 1 || frame > 2 || second > 50)
        k.fail("lag", std::format("{} takes up to {:.1f} ms in one tick (1 is the limit), {:.1f} ms in four (2), {:.0f} ms in a second of play (50)", setting, tick, frame, second));
}
inline std::map<std::string, Shares> g_shares; // printed at the end

// Nathan's picture, Dec 23: a corridor one block high that ends in a wall. The only way out is a gap two
// blocks wide in the floor (or the ceiling), seven blocks before the wall. "If the program is spamming when
// it shouldn't be, and the player lets go early and it continues spamming, that's going to feel like it's
// not the player's fault." And: "if you need to, you can drop them off early."
//   on time   you stop, and that gets you out: nothing is touched.
//   early     you stop up to two clicks too soon: the mod may carry you to the gap, then you go out there.
//   late      you stop too late, or never: dropping you out early is allowed. How often that works is only counted.
//   Whenever you have stopped before the gap, ending up in the dead end alive or dead is a failure.
struct Exit { Level l; std::vector<Click> clicks; int stop = 0; float gap = 0, mid = 0; int end = 0; };
inline constexpr float kGapWide = 60, kDeadEnd = 210;
// `early`: how many ticks before the right moment you stop. `never`: you keep spamming instead.
inline Exit exitLevel(float speed, bool mini, bool ceiling, int beat, int early, bool never) {
    Exit e; auto& l = e.l; l = begin("dead end", Mode::Wave, speed, mini); l.free = true; l.floorY = -100000; l.y = 5000; e.mid = l.y;
    float const s = xStep(speed), steep = mini ? 2.f : 1.f, icon = mini ? 3.f : 5.f;
    int const strokes = (200 / beat) / 2 * 2 + (ceiling ? 0 : 1); // before the last one, the first few in the open
    int t = beat / 2; for (int i = 0; i <= strokes; ++i, t += beat) { e.clicks.push_back({t, i % 2 == 0}); e.stop = t; }
    // From there it's a straight line to the edge of the corridor. On time = that's as soon as you fit into the gap.
    float const reach = (beat / 2 * s * steep + 15 - icon) / steep;
    e.gap = (e.stop + early) * s + reach - icon - 0.5f;
    e.end = static_cast<int>((e.gap + kGapWide + kDeadEnd + 60) / s); l.ticks = e.end;
    if (never) for (; t < e.end; t += beat) e.clicks.push_back({t, !e.clicks.back().down});
    float const side = ceiling ? 1.f : -1.f, wall = e.gap + kGapWide + kDeadEnd - 15;
    auto from = [&](float a, float b, float y) { l.objs.push_back(block((a + b) / 2, y, b - a, 30)); };
    from(50 * s, e.gap + kGapWide + kDeadEnd, l.y - side * 30); // the side without a gap
    from(50 * s, e.gap, l.y + side * 30);
    l.objs.push_back(block(e.gap + kGapWide + kDeadEnd / 2, l.y + side * 30, kDeadEnd, 30));
    l.objs.push_back(block(wall, l.y, 30, 30));
    return e;
}
// A session is many levels. What happened in one may not make the look-ahead slower in the next: Dec 23,
// v2.7.2, one level could make every wave look about six times as slow until the game was closed, and
// Wave Spam got 11% through a tight climb instead of 94%. (If one of these fails, those after it in the same
// run may pass: it's slow already.)
inline double spamCost() {
    double us = 0; Pilot p; p.rise = xStep(0.9f); p.jitter = 1; Level l = begin("spam", Mode::Wave); l.free = true; l.floorY = -100000; l.y = 5000; l.ticks = kFlight;
    float y = l.y; bool up = false; int next = 5; for (int t = 0; t < kFlight + 60; ++t) { if (t == next) { p.beat.push_back(t); up = !up; next += 9; } p.path.push_back(y); y += up ? p.rise : -p.rise; }
    corridor(l, std::vector<float>(kFlight + 60, l.y), 12 * p.rise, 60, kFlight);
    for (unsigned i = 0; i < 4; ++i) for (double u : fly(l, p, i, kFlight, true, {{"wave-spam", 1}}).us) us += u;
    return us;
}

inline void addTakeovers() {
    for (auto& kind : ::test::kinds()) add(std::string("lag, later in a session: after a wave level with ") + kind.name, [=](CaseResult& st) {
        double const before = spamCost();
        int ran = 0; for (auto& t : g_tests) if (t.name.starts_with(std::string("wave: ") + kind.name)) { CaseResult aside; t.run(aside); ++ran; }
        ++st.checks; if (!ran) { ++st.failed; st.why.push_back("no such level: this tests nothing"); }
        double const after = spamCost(); ++st.checks;
        if (after > before * 1.5) { ++st.failed; ++g_kinds["slower later on"]; st.why.push_back("slower later on: the same spam takes " + std::format("{:.1f}", after / before) + " times as much look-ahead time after this level"); }
    });
    for (float speed : kSpeeds) for (int mini = 0; mini < 2; ++mini) for (int ceiling = 0; ceiling < 2; ++ceiling) for (int beat : {4, 6, 8, 10}) {
        float const swing = beat * xStep(speed) * (mini ? 2.f : 1.f), space = mini ? 24.f : 20.f;
        if (swing > space - 4) continue; // doesn't fit through the corridor
        std::string what = std::string(ceiling ? "gap in the ceiling" : "gap in the floor") + ", every " + std::to_string(beat) + " ticks, " + size(speed, mini, false);
        add("wave spam, stops when you stop: " + what, [=](CaseResult& st) {
            int onTime = 0, tooEarly = 0;
            for (int early = -30; early <= 2 * beat; ++early) {
                auto e = exitLevel(speed, mini, ceiling, beat, early, false);
                { World w(e.l, false); size_t j = 0; bool in = true; for (int t = 0; t <= e.stop && in; ++t) { std::vector<Click> now; while (j < e.clicks.size() && e.clicks[j].tick == t) now.push_back(e.clicks[j++]); w.tick(now); in = !w.dead(); } if (!in) { ++st.failed; st.why.push_back("crashes before the last click: this tests nothing"); return; } }
                Oracle o(e.l); o.replay(std::vector<Click>(e.clicks.begin(), e.clicks.end() - 1), e.stop); State at; grab(o.w, at);
                bool const down = e.clicks.back().down, alone = o.alone(at, e.stop, 0, down, e.end - e.stop) == e.end - e.stop;
                char const* kind = alone ? "you stop on time" : early > 0 ? "you stop early" : "you stop late";
                if (!alone && early > 0) { if (o.savable(at, e.stop, 0, down) != Can::Yes) continue; }
                Shares n; n.runs = 1; n.none = alone;
                for (int on = 0; on < 2; ++on) {
                    forget(); Tester k(e.l, 16, st); if (on) k.with = {{"wave-spam", 1}};
                    auto r = k.play(e.clicks, e.end); k.where = "you stop " + std::to_string(std::abs(early)) + " ticks " + (early > 0 ? "before" : "after") + " the first one that gets you out (tick " + std::to_string(e.stop) + ")";
                    bool lives = r.died < 0; (on ? n.with : n.without) += lives;
                    if (!on) { if (alone && !lives) k.fail("kills a flight that survives", "without Wave Spam, crash on tick " + std::to_string(r.died)); continue; }
                    ++st.checks;
                    bool past = !r.path.empty() && r.path.back().x > e.gap + kGapWide && std::abs(r.path.back().y - e.mid) < 15;
                    int extra = 0; for (auto& d : r.sent) extra += d.tick > e.stop;
                    std::string how = std::to_string(extra) + " clicks after you stopped, crash on tick " + std::to_string(r.died);
                    if (alone) { ++onTime; Run plain; for (auto& q : e.clicks) plain.sent.push_back({q.tick, q.down, 0}); sameClicks(k, r, plain, "Wave Spam, you stop on time"); }
                    else if (past && early > 0) k.fail("carries you past the gap", how);
                    else if (early > 0 && !lives) k.fail("doesn't get you out", how);
                    tooEarly += !alone && early > 0;
                }
                auto& g = g_shares[std::string("Dead end, ") + kind]; g.runs += n.runs; g.none += n.none; g.without += n.without; g.with += n.with;
            }
            ++st.checks; if (!onTime) { ++st.failed; st.why.push_back("on time " + std::to_string(onTime) + ", early " + std::to_string(tooEarly) + ": this tests nothing"); }
        });
        add("wave spam, a dead end and you never stop: " + what, [=](CaseResult& st) {
            for (int early = 0; early < 2 * beat; ++early) {
                auto e = exitLevel(speed, mini, ceiling, beat, early, true);
                for (int on = 0; on < 2; ++on) {
                    forget(); Tester k(e.l, 16, st); if (on) k.with = {{"wave-spam", 1}};
                    auto r = k.play(e.clicks, e.end); auto& g = g_shares["Dead end, you never stop"]; g.runs += !on; (on ? g.with : g.without) += r.died < 0;
                }
            }
        });
        // The corridor goes on behind the gap, and you spam on with uneven clicks: nobody wants out there.
        // The same, but your spam is so uneven that it needs Wave Spam to get to the gap. You stop at the gap,
        // within half a click of the right moment: then the mod may not go on into the dead end for you.
        add("wave spam, stops when you stop, uneven: " + what, [=](CaseResult& st) {
            Rng r(static_cast<unsigned>(beat * 31 + mini * 7 + ceiling * 3 + g_fresh * 1009) + static_cast<unsigned>(speed * 100));
            auto& g = g_shares["Dead end, uneven spam, you stop at the gap"];
            for (int i = 0; i < 40; ++i) {
                auto e = exitLevel(speed, mini, ceiling, beat, ri(r, -beat / 2, beat / 2), false);
                for (size_t c = 0; c + 1 < e.clicks.size(); ++c) e.clicks[c].tick += ri(r, -beat / 4 - 1, beat / 4 + (beat > 4));
                std::array<bool, 3> lives;
                for (int on = 0; on < 3; ++on) { // no mod, without Wave Spam, with it
                    forget(); Tester k(e.l, 16, st); k.with = {{"enabled", on > 0}, {"wave-spam", on > 1}};
                    auto got = k.play(e.clicks, e.end); k.where = "spam " + std::to_string(i) + ", you stop on tick " + std::to_string(e.stop); lives[on] = got.died < 0;
                    if (on < 2) continue;
                    int extra = 0; for (auto& d : got.sent) extra += d.tick > e.stop;
                    ++st.checks;
                    if (got.path.back().x > e.gap + kGapWide && std::abs(got.path.back().y - e.mid) < 15) k.fail("carries you past the gap", std::to_string(extra) + " clicks after you stopped, crash on tick " + std::to_string(got.died));
                    else if (lives[0] && !lives[2]) k.fail("throws you off", "gets out without the mod, crashes on tick " + std::to_string(got.died) + " with it");
                }
                ++g.runs; g.none += lives[0]; g.without += lives[1]; g.with += lives[2]; g.lost += lives[0] && !lives[2];
            }
        });
        if (swing <= space - 9.5f) // else nobody gets through with uneven clicks
        add("wave spam, isn't dropped by mistake: " + what, [=](CaseResult& st) {
            float const s = xStep(speed), side = ceiling ? 1.f : -1.f, length = (kFlight + kBeyond) * s, rise = s * (mini ? 2.f : 1.f);
            Level l = begin("corridor with gaps", Mode::Wave, speed, mini); l.free = true; l.floorY = -100000; l.y = 5000; l.ticks = kFlight;
            l.objs.push_back(block((length + 50 * s) / 2, l.y - side * 30, length - 50 * s, 30));
            for (float x = 50 * s; x < length; x += 240) l.objs.push_back(block(x + 90, l.y + side * 30, 180, 30));
            Pilot p; p.rise = rise; p.jitter = beat / 6.0; { bool up = false; int next = beat / 2; float y = l.y; for (int t = 0; t < kFlight + kBeyond + 60; ++t) { if (t == next) { p.beat.push_back(t); up = !up; next += beat; } p.path.push_back(y); y += up ? rise : -rise; } }
            int flown = 0;
            for (unsigned i = 0; i < 400 && flown < 12; ++i) {
                auto f = fly(l, p, i + 1000u * static_cast<unsigned>(g_fresh), kFlight + kBeyond, false);
                bool in = f.lived; for (float y : f.y) in &= std::abs(y - l.y) < 15;
                if (!in) continue;
                ++flown; Run plain; std::vector<Click> mine; for (auto& q : f.clicks) if (q.tick < kFlight) { mine.push_back(q); plain.sent.push_back({q.tick, q.down, 0}); }
                for (int t = 0; t < kFlight; ++t) plain.path.push_back({(t + 1) * s, f.y[t]});
                forget(); Tester k(l, 16, st); k.with = {{"wave-spam", 1}}; auto got = k.play(mine, kFlight); k.where = "spam " + std::to_string(i);
                sameClicks(k, got, plain, "Wave Spam, uneven clicks past gaps");
            }
            ++st.checks; if (!flown) { ++st.failed; st.why.push_back("nobody survives: this tests nothing"); }
        });
    }
    // Spike spam: a spike under every low point and over every high point of your way, and nothing else. Nathan,
    // Dec 23, Ashley Wave Trials at 0.8%: a click every 20 ticks or so, "easy to pass without the mod on", but
    // with it the wave "goes like crazy all over the place". Between two clicks you always fly at a spike, so
    // "this crashes unless you click again" says nothing about a click: you do click again.
    for (float speed : kSpeeds) for (int mini = 0; mini < 2; ++mini) for (int beat : {8, 12, 16, 20, 24, 28}) for (int window : {16, 32}) for (int on = 0; on < 2; ++on)
        add(std::string("spike spam, ") + (on ? "Wave Spam on: " : "your own: ") + "every " + std::to_string(beat) + " ticks, window " + std::to_string(window) + ", " + size(speed, mini, false), [=](CaseResult& st) {
            float const s = xStep(speed), rise = s * (mini ? 2.f : 1.f), icon = mini ? 3.f : 5.f;
            int flown = 0; auto& g = g_shares[std::string("Spike spam, ") + (on ? "Wave Spam on" : "Wave Spam off") + ", window " + std::to_string(window)];
            for (unsigned i = 0; i < 60 && flown < 12; ++i) {
                Rng r(static_cast<unsigned>(beat * 131 + mini * 7 + static_cast<int>(speed * 100) * 1009 + g_fresh * 50021) + i);
                Level l = begin("spikes", Mode::Wave, speed, mini); l.free = true; l.floorY = -100000; l.y = 5000; l.ticks = kFlight;
                Pilot p; p.rise = rise; p.jitter = 1 + beat / 16.0;
                float const room = 5 * rise + static_cast<float>(ri(r, 0, 8)); // about 5 ticks off is still fine
                bool up = false; int next = beat / 2; float y = l.y; std::vector<std::pair<int, bool>> turns;
                for (int t = 0; t < kFlight + kBeyond + 60; ++t) {
                    if (t == next) { p.beat.push_back(t); if (t > 3 * beat) l.objs.push_back({Type::Hazard, t * s, y + (up ? 1 : -1) * (room + icon + 12), 8, 24, 8}); up = !up; next += beat; }
                    p.path.push_back(y); y += up ? rise : -rise;
                }
                auto alone = fly(l, p, i, kFlight + kBeyond, false); if (!alone.lived) continue;
                ++flown; ++g.runs; ++g.none;
                std::map<std::string, long long> with{{"buffer-window", window}, {"wave-spam", on}};
                // Your own hands, which react to where the wave goes.
                auto f = fly(l, p, i, kFlight, true, with); ++st.checks; (on ? g.with : g.without) += f.lived;
                Tester k(l, window, st); k.where = "player " + std::to_string(i);
                if (!f.lived) k.fail("throws you off your spam", "gets through without the mod, crashes on tick " + std::to_string(f.died) + " with it");
                // The same clicks: each comes when you press. The first three show the rhythm.
                std::vector<Click> mine; for (auto& q : alone.clicks) if (q.tick < kFlight) mine.push_back(q);
                forget(); k.with = {{"wave-spam", on}}; auto got = k.play(mine, kFlight); ++st.checks;
                std::set<std::pair<int, bool>> sent; for (auto& d : got.sent) sent.insert({d.tick, d.down});
                int moved = 0, all = 0; for (size_t j = 3; j < mine.size(); ++j) if (got.died < 0 || mine[j].tick <= got.died) { ++all; bool same = false; for (int d = 0; d <= 2; ++d) same |= sent.count({mine[j].tick + d, mine[j].down}) > 0; moved += !same; }
                auto& m = g_moved[std::string("Spike spam, ") + (on ? "Wave Spam on" : "Wave Spam off")]; m.first += moved; m.second += all;
                k.where = "player " + std::to_string(i);
                if (got.died >= 0) k.fail("kills a flight that survives", "crash on tick " + std::to_string(got.died) + ", " + std::to_string(moved) + " of " + std::to_string(all) + " clicks moved more than 2 ticks");
                else if (moved) k.fail("breaks your rhythm", std::to_string(moved) + " of " + std::to_string(all) + " clicks moved more than 2 ticks");
            }
            ++st.checks; if (flown < 3) { ++st.failed; st.why.push_back("only " + std::to_string(flown) + " survive: this tests nothing"); }
        });
    // The bar for everything, Nathan and the coordinator, Dec 23: never worse than with the mod off. People with
    // all kinds of rhythms fly their way through all kinds of dangers and react to where the wave goes. Out of
    // the same people, at least as many have to get through with the mod as without.
    // The same people fly twice, so only the ones whose end differs count. Luck alone moves that by about the root
    // of their number: more than one and a half times that below the mod being off is a failure.
    auto neverWorse = [](CaseResult& st, std::string const& group, int runs, int off, int on, int lost, std::string const& who) {
        auto& g = g_shares[group]; g.runs += runs; g.none += off; g.with += on; g.without += on; g.lost += lost;
        ++st.checks; if (std::max(off, on) < runs / 10) { ++st.failed; st.why.push_back("only " + std::to_string(off) + " survive: this tests nothing"); return; }
        int const saved = on - off + lost;
        ++st.checks; if (lost - saved > 1.5 * std::sqrt(static_cast<double>(lost + saved))) {
            ++st.failed; ++g_kinds["worse than without the mod"];
            st.why.push_back("worse than without the mod: " + std::to_string(on) + " of " + std::to_string(runs) + " get through, without it " + std::to_string(off) + " (" + std::to_string(saved) + " saved, " + std::to_string(lost) + " lost); first one lost: " + who);
        }
    };
    using Setup = std::pair<char const*, std::map<std::string, long long>>;
    static std::vector<Setup> const setups{{"settings as they come", {}}, {"Nathan's settings", {{"buffer-window", 32}, {"wave-spam", 1}, {"far-gap", 150}}}, {"window 32", {{"buffer-window", 32}}}, {"window 32, Holding On Wins off", {{"buffer-window", 32}, {"hold-through", 0}}}};
    struct Rhythm { char const* name; std::function<int(Rng&, int, int)> gap; }; // the next gap: the last one, how many so far
    static std::vector<Rhythm> const rhythms{
        {"a slow steady beat", [](Rng& r, int last, int n) { return n ? last : ri(r, 14, 30); }},
        {"a beat that changes", [](Rng& r, int last, int n) { return n % 7 ? last : ri(r, 7, 28); }},
        {"clicks and long holds", [](Rng& r, int, int) { return ri(r, 0, 2) ? ri(r, 8, 16) : ri(r, 30, 60); }},
        {"no rhythm", [](Rng& r, int, int) { return ri(r, 8, 45); }}};
    for (size_t kind = 0; kind < rhythms.size(); ++kind) for (std::string danger : {"spikes at the turns", "pillars", "saws", "spikes that move in"})
        for (float speed : {0.7f, 0.9f, 1.6f}) for (int mini = 0; mini < 2; ++mini)
        for (auto const& [how, set] : setups)
            add(std::string("never worse: ") + rhythms[kind].name + ", " + danger + ", " + size(speed, mini, false) + ", " + how, [=](CaseResult& st) {
                float const s = xStep(speed), rise = s * (mini ? 2.f : 1.f), icon = mini ? 3.f : 5.f;
                int off = 0, on = 0, lost = 0; std::string who;
                for (unsigned i = 0; i < 30; ++i) {
                    Rng r(static_cast<unsigned>(kind * 7717 + danger.size() * 131 + mini * 7 + static_cast<int>(speed * 100) * 1009 + g_fresh * 50021) + i * 104729);
                    Level l = begin("way", Mode::Wave, speed, mini); l.free = true; l.floorY = -100000; l.y = 5000; l.ticks = kFlight;
                    Pilot p; p.rise = rise; p.jitter = ri(r, 10, 25) / 10.0;
                    float const room = static_cast<float>(ri(r, 4, 7)) * rise;
                    bool up = false; int gap = rhythms[kind].gap(r, 0, 0), next = 10 + gap, n = 0; float y = l.y;
                    std::vector<std::pair<int, bool>> turns;
                    for (int t = 0; t < kFlight + kBeyond + 60; ++t) {
                        if (t == next) { p.beat.push_back(t); turns.push_back({t, up}); up = !up; gap = rhythms[kind].gap(r, gap, ++n); next += gap; }
                        p.path.push_back(y); y += up ? rise : -rise;
                    }
                    auto spike = [&](int t, float side, float far, float in) {
                        float const x = t * s; if (in) l.moves.push_back({l.objs.size(), x - 30, -side * in, 27.4f});
                        l.objs.push_back({Type::Hazard, x, p.path[t] + side * (far + in + icon + 12), 8, 24, 8});
                    };
                    if (danger == "pillars") for (int t = 60; t < kFlight + kBeyond; t += ri(r, 18, 50)) for (float side : {-1.f, 1.f}) l.objs.push_back({Type::Hazard, t * s, p.path[t] + side * (room + icon + 60 + (3 + icon) * rise / s), 6, 120, 8}); // the way goes on up or down while you pass
                    else if (danger == "saws") for (int t = 60; t < kFlight + kBeyond; t += ri(r, 14, 40)) {
                        float const q = static_cast<float>(ri(r, 10, 25)), side = ri(r, 0, 1) ? 1.f : -1.f, x = t * s; float high = -1e9f;
                        for (int u = std::max(0, t - 90); u <= t + 90; ++u) if (std::abs(u * s - x) < q + icon + room) high = std::max(high, side * p.path[u] + std::sqrt((q + icon + room) * (q + icon + room) - (u * s - x) * (u * s - x)));
                        l.objs.push_back({Type::Hazard, x, side * high, 2 * q, 2 * q, 88, false, 0, false, false, q});
                    } else for (auto [t, top] : turns) if (t > 50) spike(t, top ? 1.f : -1.f, room, danger == "spikes at the turns" ? 0.f : 9.f);
                    unsigned const seed = i + static_cast<unsigned>(kind) * 100;
                    bool const a = fly(l, p, seed, kFlight, false).lived; auto f = fly(l, p, seed, kFlight, true, set);
                    off += a; on += f.lived; if (a && !f.lived) { ++lost; if (who.empty()) who = "way " + std::to_string(i) + ", crash on tick " + std::to_string(f.died); }
                }
                neverWorse(st, std::string("Never worse, ") + rhythms[kind].name + ", " + how, 30, off, on, lost, who);
            });
    // The level around a part of a real one, and how a careful player flies it.
    auto realWay = [](CaseResult& st, Level& l, real::Part const& part) -> Pilot {
        l.ground = false;
        l.x = part.x; l.y = part.y; l.portalY = part.portalY; l.ticks = part.ticks;
        for (auto const& b : part.boxes) l.objs.push_back({static_cast<Type>(b.type), b.x, b.y, b.w, b.h, b.id, false, b.rot, false, false, b.radius, b.uphill, b.ceiling, b.deadly});
        Pilot p; p.beat = part.beats;
        testgame::settings = defaults(16); World w(l, false); size_t c = 0; bool btn = false;
        for (int t = 0; t < l.ticks && !w.dead(); ++t) {
            float const y = w.g->m_player1->m_pos.y; p.path.push_back(y); std::vector<Click> now;
            if (c < p.beat.size() && p.beat[c] == t) { btn = !btn; ++c; now.push_back({t, btn}); }
            w.tick(now); p.rises.push_back((w.g->m_player1->m_pos.y - y) * (btn ? 1 : -1));
        }
        ++st.checks; if (w.dead()) { ++st.failed; st.why.push_back("the way itself crashes on tick " + std::to_string(p.path.size()) + ": this tests nothing"); return {}; }
        for (size_t t = 1; t < p.rises.size(); ++t) if (std::abs(p.rises[t]) < 0.5f) p.rises[t] = p.rises[t - 1]; // slides along something
        return p;
    };
    // The same in every other mode: parts of real levels, with their portals, orbs and pads, and people who click
    // in time to the level (ships are steered). Some click a bit off, some now and then 6 to 14 ticks too soon.
    for (bool early : {false, true}) for (auto const& part : realmodes::parts) for (size_t k = 0; k < setups.size() + (std::string(part.name).find(", ship") != std::string::npos); ++k) {
        Setup const setup = k < setups.size() ? setups[k] : Setup{"Straight Fly on", {{"ship-straight-fly", 1}}}; auto const how = setup.first; auto const set = setup.second;
        add(std::string(early ? "early clicks: " : "never worse: ") + part.name + ", " + how, [=](CaseResult& st) {
            Level l = begin(part.name, part.mode, part.speed, part.mini, part.flip); l.ground = part.ground; l.yVel = part.yVel;
            l.x = part.x; l.y = part.y; l.portalY = part.portalY; l.ticks = part.ticks;
            for (auto const& b : part.boxes) l.objs.push_back({static_cast<Type>(b.type), b.x, b.y, b.w, b.h, b.id, b.multi != 0, b.rot, b.flipX != 0, b.flipY != 0, b.radius, b.uphill != 0, b.ceiling != 0, b.deadly != 0});
            Pilot p; p.beat = part.beats; p.wobble = 3;
            testgame::settings = defaults(16); World w(l, false); size_t c = 0; bool btn = false;
            for (int t = 0; t < l.ticks && !w.dead(); ++t) {
                auto* q = w.g->m_player1; float const y = q->m_pos.y; p.path.push_back(y); std::vector<Click> now;
                p.kinds.push_back(q->m_isShip || q->m_isSwing ? 's' : q->m_isDart ? 'w' : q->m_isBird ? 'u' : 'c');
                if (c < p.beat.size() && p.beat[c] == t) { btn = !btn; ++c; now.push_back({t, btn}); }
                w.tick(now); p.rises.push_back((q->m_pos.y - y) * (btn ? 1 : -1));
            }
            ++st.checks; if (w.dead()) { ++st.failed; st.why.push_back("the way itself crashes on tick " + std::to_string(p.path.size()) + ": this tests nothing"); return; }
            for (size_t t = 1; t < p.rises.size(); ++t) if (std::abs(p.rises[t]) < 0.5f) p.rises[t] = p.rises[t - 1];
            if (std::abs(p.rises[0]) < 0.5f) p.rises[0] = 1;
            int off = 0, on = 0, lost = 0; std::string who; p.early = early ? 0.2 : 0;
            for (unsigned i = 0; i < 40; ++i) {
                unsigned const seed = i + 1000 * static_cast<unsigned>(g_fresh + 1); p.jitter = early ? 0.5 + 0.03 * i : 0.7 + 0.06 * i;
                bool const a = fly(l, p, seed, l.ticks, false).lived; auto f = fly(l, p, seed, l.ticks, true, set);
                off += a; on += f.lived; if (a && !f.lived) { ++lost; if (who.empty()) who = "player " + std::to_string(seed) + ", crash on tick " + std::to_string(f.died); }
            }
            std::string kind = part.name; kind = kind.substr(kind.find(", ") + 2); kind = kind.substr(0, kind.find(","));
            neverWorse(st, std::string(early ? "Early clicks, " : "Real ") + kind + ", " + how, 40, off, on, lost, who);
        });
    }
    // What the mod is for: a click that comes 6 to 14 ticks too soon now and then. It has to save people, not just
    // stay out of the way.
    for (auto const& part : real::parts) for (auto const& [how, set] : setups)
        add(std::string("early clicks: ") + part.name + ", " + how, [=](CaseResult& st) {
            Level l = begin(part.name, Mode::Wave, part.speed, part.mini, part.flip); Pilot p = realWay(st, l, part); if (p.path.empty()) return;
            int off = 0, on = 0, lost = 0; std::string who; p.early = 0.2;
            for (unsigned i = 0; i < 40; ++i) {
                unsigned const seed = i + 1000 * static_cast<unsigned>(g_fresh + 1); p.jitter = 0.5 + 0.03 * i;
                bool const a = fly(l, p, seed, l.ticks, false).lived; auto f = fly(l, p, seed, l.ticks, true, set);
                off += a; on += f.lived; if (a && !f.lived) { ++lost; if (who.empty()) who = "player " + std::to_string(seed) + ", crash on tick " + std::to_string(f.died); }
            }
            auto& g = g_shares[std::string("Early clicks, ") + how]; g.runs += 40; g.none += off; g.with += on; g.without += on; g.lost += lost;
            ++st.checks; if (on < off) { ++st.failed; ++g_kinds["worse than without the mod"]; st.why.push_back("worse than without the mod: " + std::to_string(on) + " of 40 get through, without it " + std::to_string(off) + "; first one lost: " + who); }
        });
    // The second try at the same spot. The mod may remember how you flew the first one (since v2.7.7 it does), and
    // that must not make the second one worse, whether you click the same way again or a different way.
    for (int same = 1; same >= 0; --same) for (auto const& part : real::parts) for (auto const& [how, set] : {setups[0], setups[1]})
        add(std::string("second try, ") + (same ? "the same way: " : "another way: ") + part.name + ", " + how, [=](CaseResult& st) {
            Level l = begin(part.name, Mode::Wave, part.speed, part.mini, part.flip); Pilot p = realWay(st, l, part); if (p.path.empty()) return;
            Level first = l; Pilot q = p;
            if (!same) { q.beat.clear(); q.path.assign(q.path.size(), 1e6f); for (int t = 10; t < l.ticks; t += 20) q.beat.push_back(t); q.rise = 0; q.rises.clear(); first.objs.clear(); } // a spam every 20 ticks all the way
            int off = 0, on = 0, lost = 0; std::string who;
            for (unsigned i = 0; i < 40; ++i) {
                unsigned const seed = i + 1000 * static_cast<unsigned>(g_fresh + 1); p.jitter = 0.7 + 0.06 * i; q.jitter = p.jitter;
                bool const a = fly(l, p, seed, l.ticks, true, set).lived;
                fly(first, q, seed + 500, l.ticks, true, set); auto f = fly(l, p, seed, l.ticks, true, set, true);
                off += a; on += f.lived; if (a && !f.lived) { ++lost; if (who.empty()) who = "player " + std::to_string(seed) + ", crash on tick " + std::to_string(f.died); }
            }
            auto& g = g_shares[std::string("Second try (no mod = first try), ") + (same ? "same way, " : "another way, ") + how]; g.runs += 40; g.none += off; g.with += on; g.without += on; g.lost += lost;
            int const saved = on - off + lost; ++st.checks;
            if (lost - saved > 1.5 * std::sqrt(static_cast<double>(lost + saved))) { ++st.failed; ++g_kinds["second try worse than the first"]; st.why.push_back("second try worse than the first: " + std::to_string(on) + " of 40 get through, " + std::to_string(off) + " on a first try (" + std::to_string(lost) + " lost); first one lost: " + who); }
        });
    // Many tries in a row, the way you practise a spot. Whatever the mod learns from them, the later tries must not
    // be worse than with the mod off: with the same hands all the time, and after a few tries in which every click
    // came 8 ticks sooner or later (you found a better way, or you were tired).
    // (Too few of these players get through that one part to say anything about it.)
    for (int before : {0, 8, -8}) for (auto const& part : real::parts) for (auto const& [how, set] : {setups[0], setups[1]})
        if (std::string(part.name) != "Ashley Wave Trials, x 29757") add(std::string("many tries, ") + (before ? before > 0 ? "clicked later at first: " : "clicked sooner at first: " : "the same hands: ") + part.name + ", " + how, [=](CaseResult& st) {
            Level l = begin(part.name, Mode::Wave, part.speed, part.mini, part.flip); Pilot p = realWay(st, l, part); if (p.path.empty()) return;
            Pilot q = p; for (int& b : q.beat) b = std::max(1, b + before);
            for (size_t t = 0; before && t < q.path.size(); ++t) { size_t const u = static_cast<size_t>(std::clamp<int>(static_cast<int>(t) - before, 0, static_cast<int>(p.path.size()) - 1)); q.path[t] = p.path[u]; q.rises[t] = p.rises[u]; }
            int off = 0, on = 0, lost = 0, runs = 0; std::string who;
            for (unsigned i = 0; i < 10; ++i) {
                p.jitter = q.jitter = 0.5 + 0.2 * i;
                for (unsigned n = 0; n < 9; ++n) {
                    unsigned const seed = i * 20 + n + 1000 * static_cast<unsigned>(g_fresh + 1); bool const judged = n >= 5;
                    bool const a = judged && fly(l, p, seed, l.ticks, false, {}, true).lived; // must not make the mod forget
                    auto f = fly(l, judged ? p : q, seed, l.ticks, true, set, n > 0);
                    if (!judged) continue;
                    ++runs; off += a; on += f.lived; if (a && !f.lived) { ++lost; if (who.empty()) who = "player " + std::to_string(i) + ", try " + std::to_string(n + 1) + ", crash on tick " + std::to_string(f.died); }
                }
            }
            neverWorse(st, std::string("Many tries, ") + (before ? before > 0 ? "later at first, " : "sooner at first, " : "same hands, ") + how, runs, off, on, lost, who);
        });
    // Dénouement, the real level: people who mean to fly the way Nathan did, with clicks that are a bit off.
    for (auto const& part : denouement::parts) for (auto [hand, jitter] : {std::pair{"clean clicks", 0.7}, {"your usual clicks", 1.5}, {"rough clicks", 3.0}}) for (auto const& [how, set] : setups)
        add(std::string("never worse: Denouement, ") + part.name + ", " + hand + ", " + how, [=](CaseResult& st) {
            float const s = xStep(0.7f), rise = part.mini ? 2 * s : s, from = part.corners[0].first - 40 * s;
            Pilot p; p.rise = rise; p.jitter = jitter;
            Level l = begin("Denouement", Mode::Wave, 0.7f, part.mini); l.free = true; l.floorY = -100000; l.y = part.corners[0].second + 40 * rise;
            for (auto const& b : part.boxes) l.objs.push_back({b.kind == 'h' ? Type::Hazard : Type::Solid, b.x - from, b.y, b.w, b.h, b.id, false, b.rot, false, false, b.radius});
            l.ticks = static_cast<int>((part.corners.back().first - from) / s);
            float y = l.y; size_t c = 0;
            for (int t = 0; t < l.ticks + 60; ++t) {
                // Every corner is where the button changes, and the first one is 40 ticks in.
                if (c < part.corners.size() && from + t * s >= part.corners[c].first - 0.01f) { p.beat.push_back(t); y = part.corners[c].second; ++c; }
                p.path.push_back(y); y += c % 2 ? rise : -rise;
            }
            int off = 0, on = 0, lost = 0; std::string who;
            for (unsigned i = 0; i < 60; ++i) {
                unsigned const seed = i + 1000 * static_cast<unsigned>(g_fresh + 1);
                bool const a = fly(l, p, seed, l.ticks, false).lived; auto f = fly(l, p, seed, l.ticks, true, set);
                off += a; on += f.lived; if (a && !f.lived) { ++lost; if (who.empty()) who = "player " + std::to_string(seed) + ", crash at x " + std::to_string(static_cast<int>(from + f.died * s)); }
            }
            neverWorse(st, std::string("Denouement, ") + hand + ", " + how, 60, off, on, lost, who);
        });
    // Wave parts of real levels, with their portals, flown the way a careful player would.
    for (auto const& part : real::parts) for (auto const& [how, set] : setups)
        add(std::string("never worse: ") + part.name + ", " + how, [=](CaseResult& st) {
            Level l = begin(part.name, Mode::Wave, part.speed, part.mini, part.flip); Pilot p = realWay(st, l, part); if (p.path.empty()) return;
            int off = 0, on = 0, lost = 0; std::string who;
            for (unsigned i = 0; i < 40; ++i) {
                unsigned const seed = i + 1000 * static_cast<unsigned>(g_fresh + 1); p.jitter = 0.7 + 0.06 * i;
                bool const a = fly(l, p, seed, l.ticks, false).lived; auto f = fly(l, p, seed, l.ticks, true, set);
                off += a; on += f.lived; if (a && !f.lived) { ++lost; if (who.empty()) who = "player " + std::to_string(seed) + ", crash on tick " + std::to_string(f.died); }
            }
            neverWorse(st, std::string(part.name).substr(0, std::string(part.name).find(",")) + ", " + how, 40, off, on, lost, who);
        });
    // The real spot, from the level (x 435 to 525 is 0.8 to 0.97%), with Nathan's own clicks from the logs of
    // Dec 23: where they let go first, and every change of the button after that, in ticks. The spikes move a
    // little when you get close. Each try is also played a bit further left, right, up and down.
    struct Try { float x, y; std::vector<int> clicks; };
    static std::vector<Try> const tries{
        {384.1f, 244.4f, {23, 49, 68, 91, 113, 147}},
        {366.3f, 226.6f, {22, 45, 65, 89, 111, 131, 151, 172}},
        {388.3f, 233.7f, {23, 48, 68, 86, 108, 137}},
        {384.1f, 248.6f, {28, 52, 74, 93, 115, 144}},
        {386.2f, 237.1f, {27, 52, 73, 93, 115, 142}},
        {375.7f, 238.1f, {25, 48, 65, 88, 111, 137}},
        {387.2f, 248.6f, {23, 50, 74, 95, 115, 141}},
        {377.8f, 242.3f, {22, 46, 64, 85, 107, 136}},
        {377.8f, 242.3f, {23, 47, 64, 87, 107, 131}},
        {378.8f, 243.4f, {23, 41, 60, 83, 103, 121, 144}},
        {385.1f, 246.5f, {29, 51, 76, 96, 119, 144}},
        {367.3f, 230.8f, {24, 52, 66, 90, 112, 142}},
        {389.3f, 250.7f, {24, 45, 67, 87, 111, 141}},
        {390.3f, 242.3f, {27, 52, 73, 92, 114, 141}},
        {382.0f, 242.1f, {24, 56, 75, 102, 125, 156}},
        {379.9f, 242.3f, {23, 45, 62, 84, 106, 138}},
        {377.8f, 242.3f, {24, 48, 63, 84, 104, 136}},
        {384.1f, 245.5f, {24, 50, 74, 96, 117, 150}},
        {366.3f, 230.8f, {24, 49, 68, 89, 111, 141}},
        {375.7f, 239.2f, {30, 57, 71, 94, 116, 146}},
        {371.5f, 231.9f, {25, 47, 69, 88, 108, 126, 146}},
        {369.4f, 230.8f, {24, 47, 66, 88, 107, 125, 144, 166}},
        {373.6f, 238.1f, {25, 46, 64, 86, 109, 141}},
        {380.9f, 243.4f, {25, 57, 72, 93, 115, 147}},
        {379.9f, 244.4f, {28, 50, 72, 92, 116, 146}},
        {383.0f, 243.4f, {24, 49, 71, 93, 115, 149}},
        {374.6f, 236.9f, {24, 49, 65, 86, 105, 127, 148}},
        {375.7f, 238.1f, {24, 51, 69, 90, 112, 134}},
        {387.2f, 243.4f, {25, 48, 70, 90, 111, 139}}};
    for (auto [how, window, spam, far] : {std::tuple{"settings as they come", 16, 0, 60}, {"window 32", 32, 0, 60}, {"window 32, Wave Spam on, Far Gap 150", 32, 1, 150}})
        add(std::string("spike spam, Ashley Wave Trials at 0.8%: ") + how, [=](CaseResult& st) {
            auto& g = g_shares[std::string("Ashley at 0.8%, ") + how]; int flown = 0;
            for (size_t n = 0; n < tries.size(); ++n) for (int dx : {-4, 0, 4}) for (int dy : {-4, 0, 4}) {
                auto const& t = tries[n]; float const s = xStep(0.7f), from = t.x - 60 * s + static_cast<float>(dx);
                Level l = begin("Ashley 0.8%", Mode::Wave, 0.7f); l.y = t.y + static_cast<float>(dy) - 60 * s; l.ticks = static_cast<int>((545 - from) / s);
                auto put = [&](float x, bool top, float at, float by) {
                    if (by) l.moves.push_back({l.objs.size(), at - from, by, 27.4f});
                    l.objs.push_back({Type::Hazard, x - from, top ? 255.f : 195.f, 6, 12, 216, false, 0, false, top});
                };
                put(435, true, 0, 0); put(435, false, 405, 3); put(465, true, 435, -3); put(465, false, 0, 0);
                put(495, true, 0, 0); put(495, false, 465, 3); put(525, true, 495, 9); put(525, false, 495, 9);
                std::vector<Click> c{{0, true}, {60, false}}; for (int k : t.clicks) if (60 + k < l.ticks) c.push_back({60 + k, !c.back().down});
                std::string const who = "try " + std::to_string(n + 1) + " of Nathan, " + std::to_string(dx) + "," + std::to_string(dy);
                ++g.runs;
                Tester k(l, window, st); k.with = {{"enabled", 0}}; forget(); if (k.play(c, l.ticks).died >= 0) continue;
                ++g.none; ++flown;
                std::array<bool, 2> lives{};
                for (int on = 0; on <= spam; ++on) {
                    k.with = {{"wave-spam", on}, {"far-gap", far}}; forget(); auto r = k.play(c, l.ticks); k.where = who; lives[on] = r.died < 0;
                    if (on < spam) continue;
                    ++st.checks; std::set<std::pair<int, bool>> sent; for (auto& d : r.sent) sent.insert({d.tick, d.down});
                    int moved = 0, all = 0; for (size_t j = 4; j < c.size(); ++j) if (r.died < 0 || c[j].tick <= r.died) { ++all; bool same = false; for (int d = 0; d <= 2; ++d) same |= sent.count({c[j].tick + d, c[j].down}) > 0; moved += !same; }
                    if (r.died >= 0) k.fail("kills a flight that survives", "crash on tick " + std::to_string(r.died) + ", " + std::to_string(moved) + " of " + std::to_string(all) + " clicks moved more than 2 ticks");
                    else if (moved) k.fail("breaks your rhythm", std::to_string(moved) + " of " + std::to_string(all) + " clicks moved more than 2 ticks");
                }
                g.without += lives[0]; g.with += lives[1];
            }
            ++st.checks; if (flown < 20) { ++st.failed; st.why.push_back("only " + std::to_string(flown) + " survive: this tests nothing"); }
        });
    auto kinds = flights();
    // ---- ship -----------------------------------------------------------------------------
    for (size_t n = 0; n < kinds.size(); ++n) for (float speed : kSpeeds) for (int mini = 0; mini < 2; ++mini) for (int flip = 0; flip < 2; ++flip) {
        auto kind = kinds[n];
        unsigned salt = static_cast<unsigned>(n * 101 + mini * 7 + flip * 13 + static_cast<int>(speed * 100) * 1009 + g_fresh * 50021);
        auto level = [=](Pilot& p, unsigned i) {
            Rng r(salt + i * 7919); float a = static_cast<float>(ri(r, 0, 100)) / 100;
            Level l = begin(kind.name, Mode::Ship, speed, mini, flip); l.free = true; l.floorY = -100000; l.y = 5000; l.ticks = kFlight;
            for (int t = 0; t < kFlight + kBeyond + 60; ++t) p.path.push_back(l.y + kind.path(std::max(0, t - 40), a));
            p.wobble = kind.wobble; p.rest = 4 + static_cast<int>(i % 5); p.spread = 2 + static_cast<int>(i % 9);
            corridor(l, p.path, kind.room, 60, kFlight + kBeyond);
            return l;
        };
        for (bool on : {false, true})
            add(std::string(on ? "ship straight fly, leaves you alone: " : "ship, your own flying: ") + kind.name + ", " + size(speed, mini, flip), [=](CaseResult& st) {
                leaveAlone(st, level, salt, on ? "ship-straight-fly" : nullptr, on ? "Straight Fly" : "The mod in ship");
            });
        add(std::string("lag, ship straight fly: ") + kind.name + ", " + size(speed, mini, flip), [=](CaseResult& st) {
            for (unsigned i = 0; i < 6; ++i) { Pilot p; Level l = level(p, i + 200); Tester k(l, 16, st); judgeCost(k, fly(l, p, salt + i, kFlight, true, {{"ship-straight-fly", 1}}), salt + i, "Straight Fly"); }
        });
        add(std::string("ship straight fly, hands on: ") + kind.name + ", " + size(speed, mini, flip), [=](CaseResult& st) {
            Shares n;
            for (unsigned i = 0; i < 10; ++i) { Pilot p; Level l = level(p, i + 100); Tester k(l, 16, st); judgeHands(k, l, p, salt + i, "ship-straight-fly", n); }
            auto& g = g_shares[std::string("Straight Fly, ") + kind.name]; g.runs += n.runs; g.none += n.none; g.without += n.without; g.with += n.with; g.lost += n.lost;
        });
    }
    // Real straight fly: a level corridor that a player often doesn't get through.
    for (float room : {4.f, 7.f, 11.f}) for (float speed : kSpeeds) for (int mini = 0; mini < 2; ++mini) for (int flip = 0; flip < 2; ++flip)
        add("ship straight fly, helps: " + std::format("{}", room) + " units to spare, " + size(speed, mini, flip), [=](CaseResult& st) {
            Shares n; Pilot p; p.wobble = room; p.rest = 4; p.spread = 5;
            Level l = begin("straight fly", Mode::Ship, speed, mini, flip); l.free = true; l.floorY = -100000; l.y = 5000; l.ticks = kFlight;
            p.path.assign(kFlight + kBeyond + 60, l.y); corridor(l, p.path, room, 100, kFlight + kBeyond);
            Tester k(l, 16, st);
            for (unsigned i = 0; i < 24; ++i) judgeHands(k, l, p, i + 1000u * static_cast<unsigned>(g_fresh), "ship-straight-fly", n);
            ++st.checks; k.where = std::to_string(n.runs) + " players";
            if (n.with <= n.without && n.without < n.runs) k.fail("doesn't help", std::to_string(n.without) + " get through without it, " + std::to_string(n.with) + " with it");
            auto& g = g_shares["Straight Fly, corridor with " + std::format("{}", room) + " units to spare"]; g.runs += n.runs; g.none += n.none; g.without += n.without; g.with += n.with; g.lost += n.lost;
        });
    // ---- wave -----------------------------------------------------------------------------
    // Spam along a line that goes level, up or down (clicks longer than let-gos), in a corridor with `room` ticks to spare.
    for (int lean : {0, 2, -2}) for (int beat : {6, 9, 13}) for (float speed : kSpeeds) for (int mini = 0; mini < 2; ++mini) {
        std::string what = std::string(lean ? lean > 0 ? "going up" : "going down" : "level") + ", every " + std::to_string(beat) + " ticks, " + size(speed, mini, false);
        auto level = [=](Pilot& p, float room, double jitter) {
            Level l = begin("spam", Mode::Wave, speed, mini); l.free = true; l.floorY = -100000; l.y = 5000; l.ticks = kFlight;
            p.rise = xStep(speed) * (mini ? 2.f : 1.f); p.jitter = jitter;
            float y = l.y, mid = 0; int t = 0, start = 40; bool up = false;
            for (int b = start; b < kFlight + kBeyond + 60;) { p.beat.push_back(b); up = !up; b += p.beat.size() == 1 ? beat / 2 + 1 : beat + (up ? lean : -lean) / 2; }
            size_t j = 0; up = false;
            for (; t < kFlight + kBeyond + 60; ++t) { if (j < p.beat.size() && p.beat[j] == t) { up = !up; ++j; } p.path.push_back(y); y += up ? p.rise : -p.rise; }
            // the walls follow the line, not every click
            std::vector<float> line = p.path; for (int u = 0; u < static_cast<int>(line.size()); ++u) { mid = 0; int c = 0; for (int q = u - beat; q <= u + beat; ++q) if (q >= 0 && q < static_cast<int>(p.path.size())) { mid += p.path[q]; ++c; } line[u] = mid / c; }
            corridor(l, line, (beat / 2.f + 1 + room) * p.rise, 60, kFlight + kBeyond);
            return l;
        };
        for (bool on : {false, true})
            add((on ? "wave spam, leaves you alone: " : "wave, your own spam: ") + what, [=](CaseResult& st) {
                leaveAlone(st, [&](Pilot& p, unsigned i) { return level(p, 4.f + i % 6, 0.8); }, 1000u * static_cast<unsigned>(g_fresh), on ? "wave-spam" : nullptr, on ? "Wave Spam" : "The mod in wave spam");
            });
        add("lag, wave spam: " + what, [=](CaseResult& st) {
            for (float room : {1.5f, 3.f, 6.f, 20.f}) for (unsigned i = 0; i < 3; ++i) { Pilot p; Level l = level(p, room, 1.2); Tester k(l, 16, st); judgeCost(k, fly(l, p, i + 1000u * static_cast<unsigned>(g_fresh), kFlight, true, {{"wave-spam", 1}}), i, "Wave Spam"); }
        });
        add("wave spam, hands on: " + what, [=](CaseResult& st) {
            Shares n;
            for (unsigned i = 0; i < 20; ++i) { Pilot p; Level l = level(p, 4.f + i % 6, 0.8); Tester k(l, 16, st); judgeHands(k, l, p, 500 + i + 1000u * static_cast<unsigned>(g_fresh), "wave-spam", n, true); }
            auto& g = g_shares[std::string("Wave Spam, roomy, ") + (lean ? lean > 0 ? "going up" : "going down" : "level")]; g.runs += n.runs; g.none += n.none; g.without += n.without; g.with += n.with; g.lost += n.lost;
        });
        add("wave spam, helps: " + what, [=](CaseResult& st) {
            Shares n;
            for (float room : {1.5f, 3.f}) for (unsigned i = 0; i < 20; ++i) { Pilot p; Level l = level(p, room, 1.5); Tester k(l, 16, st); judgeHands(k, l, p, i + 1000u * static_cast<unsigned>(g_fresh), "wave-spam", n); }
            Level l; l.name = "spam"; Tester k(l, 16, st); k.where = std::to_string(n.runs) + " players"; ++st.checks;
            if (n.with <= n.without && n.without < n.runs) k.fail("doesn't help", std::to_string(n.without) + " get through without it, " + std::to_string(n.with) + " with it");
            auto& g = g_shares[std::string("Wave Spam, ") + (lean ? lean > 0 ? "going up" : "going down" : "level")]; g.runs += n.runs; g.none += n.none; g.without += n.without; g.with += n.with; g.lost += n.lost;
        });
    }
}
