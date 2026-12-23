// Let Go for You (off by default). Nathan, Dec 23: "a setting that lets go in the wave even if the player hasn't, if
// the next tick of pressing would kill them". So, for a button that is still down:
//  - Holding on gets through: the button is never touched.
//  - Holding on crashes, and letting go gets you away: it lets go, and on the last tick that still does. "Gets you away"
//    is 24 ticks more to live, enough to see where you are. Only the last 14 ticks before the crash count (0.06 s).
//  - Letting go gets nobody away: anything goes, but never a sooner crash.
//  - It never presses. The next press is yours and works like any other.
#pragma once
namespace letgo {
constexpr int kAway = 24, kLate = 14;
inline std::map<std::string, long long> const kOn{{"wave-let-go", 1}};
struct Count { int holds = 0, crash = 0, away = 0, saved = 0; };

// `r` was played with the button down since the last press (of player 1) and never let go.
inline void judge(Tester& k, Oracle& o, Run const& r, int ticks, Count& n) {
    bool const spam = k.with.contains("wave-spam"); // it may click for you after a spam, that's not this setting
    std::vector<Click> base; int from = -1, let = -1;
    int const made = static_cast<int>(std::count_if(r.played.begin(), r.played.end(), [](auto& c) { return !c.player; }));
    std::vector<Click> sent; for (auto& d : r.sent) if (!d.player) sent.push_back({d.tick, d.down});
    if (static_cast<int>(sent.size()) < made) return; // crashed before the press went through
    base.assign(sent.begin(), sent.begin() + made); from = base.back().tick;
    if (!base.back().down) return k.fail("lets go too early", "the button changed before the last press");
    if (static_cast<int>(sent.size()) > made) let = sent[made].tick;
    if (spam && static_cast<int>(sent.size()) > made + 1) return;
    if (static_cast<int>(sent.size()) > made + 1) { o.replay({sent.begin(), sent.begin() + made + 1}, sent[made + 1].tick); if (!o.w.g->m_player1->m_isDart) return; } // out of the wave your hold counts again
    ++k.st.checks; if (static_cast<int>(sent.size()) > made + 1) return k.fail("presses for you", "tick " + std::to_string(sent[made + 1].tick) + ", after letting go on tick " + std::to_string(let));
    o.replay(base, from + 1); if (o.w.dead()) return; State s; grab(o.w, s);
    int const t0 = from + 1, crash = o.alone(s, t0, -1, true, ticks - t0); ++n.holds; ++k.st.checks;
    if (t0 + crash >= ticks) { if (let >= 0) k.fail("lets go though holding on gets through", "tick " + std::to_string(let)); return; }
    ++n.crash;
    auto lasts = [&](int d) { return o.alone(s, t0, d, false, d + kAway) - d; };
    int last = -1; for (int d = crash; d >= std::max(0, crash - kLate) && last < 0; --d) if (lasts(d) >= kAway) last = d;
    std::string const what = "holding on crashes on tick " + std::to_string(t0 + crash) + ", ";
    if (last >= 0) {
        o.replay(base, t0 + last); if (!o.w.g->m_player1->m_isDart || t0 + last + kAway >= ticks) return; // not the wave any more
        ++n.away;
        if (let < 0) return k.fail("doesn't let go", what + "letting go on tick " + std::to_string(t0 + last) + " gets you away");
        if (let < t0 + last) return k.fail("lets go too soon", what + "it lets go on tick " + std::to_string(let) + ", tick " + std::to_string(t0 + last) + " would have done");
        // Later is fine too if your next click, 8 ticks or more after that, can still save you: that's even closer to
        // "the next tick would kill them".
        if (let > t0 + last && o.fixable(s, t0, let - t0, false) != Can::Yes) return k.fail("lets go too late", what + "it lets go on tick " + std::to_string(let) + ", tick " + std::to_string(t0 + last) + " was the last that gets you away");
        ++n.saved;
    } else if (let >= 0 && r.died >= 0 && r.died < t0 + crash) k.fail("crashes sooner", what + "with the mod on tick " + std::to_string(r.died));
}
inline void share(std::string const& name, Count const& n) { if (!n.away) return; auto& g = g_shares["Let Go for You, " + name]; g.runs += n.away; g.with += n.saved; }
inline void needs(CaseResult& st, Count const& n) { ++st.checks; if (!n.away) { ++st.failed; st.why.push_back("letting go saves nobody: this tests nothing"); } }

// Something overhead that your hold runs into, `at` ticks after x 0; the first press is at tick 20.
inline Level under(char const* what, float speed, bool mini, bool flip, int at) {
    Level l = begin(what, Mode::Wave, speed, mini, flip); l.free = true; l.y = 2000; l.floorY = -100000; l.ticks = at + 160;
    float const s = xStep(speed), way = flip ? -1.f : 1.f, steep = mini ? 2.f : 1.f, x = at * s, y = l.y + way * steep * (x - 20 * s) - way * steep * 20 * s; std::string const w = what;
    if (w == "a ceiling") for (int i = -4; i < 30; ++i) l.objs.push_back(block(x + 30.f * i, y + way * 15, 30, 30));
    if (w == "spikes") for (int i = -4; i < 30; ++i) l.objs.push_back({Type::Hazard, x + 30.f * i, y + way * 10, 6, 12, 8});
    if (w == "a saw") l.objs.push_back({Type::Hazard, x + 10, y + way * 20, 40, 40, 88, false, 0, false, false, 20});
    if (w == "a wall") { for (int i = 0; i < 8; ++i) l.objs.push_back(block(x + 15, y + way * (30.f * i), 30, 30)); }
    if (w == "a tunnel that turns down") for (int i = -30; i < 60; ++i) for (float side : {-1.f, 1.f}) if (x + 10.f * i > 48 * s) {
        float const px = x + 10.f * i, top = y - way * steep * std::abs(px - x); // a peak at x
        l.objs.push_back({Type::Hazard, px, top + side * (25 * steep + 5 + 30), 10, 60, 8});
    }
    return l;
}

inline void addAll() {
    for (char const* what : {"a ceiling", "spikes", "a saw", "a wall", "a tunnel that turns down"}) for (float speed : kSpeeds) for (int mini = 0; mini < 2; ++mini) for (int flip = 0; flip < 2; ++flip) {
        std::string const how = std::string(what) + ", speed " + std::format("{}", speed) + (mini ? ", mini" : "") + (flip ? ", upside down" : "");
        add("let go for you: " + how, [=](CaseResult& st) {
            Count n;
            for (int at : {70, 71, 90}) for (int press = 14; press <= 40; press += 2) for (int window : {16, 32}) {
                Level l = under(what, speed, mini, flip, at); Oracle o(l); Tester k(l, window, st); k.with = kOn;
                judge(k, o, k.play({{press, true}}, l.ticks), l.ticks, n);
            }
            needs(st, n); share(what, n);
        });
        // After it let go: you let go too, some time later, and press again. That press is yours: not lost, not doubled,
        // and no second release for the one that already happened.
        // (The saw at speed 1.6, mini: every hold that hits it dies whatever you do soon after, so there is no next click.)
        if (!(std::string(what) == "a saw" && mini && speed > 1.5f)) add("let go for you, your next click: " + how, [=](CaseResult& st) {
            int let = 0;
            for (int at : {70, 72, 74}) for (int press = 14; press <= 40; press += 4) for (int late : {0, 1, 3, 10, 25}) for (int again : {1, 4, 12}) {
                Level l = under(what, speed, mini, flip, at); Tester k(l, 16, st); k.with = kOn;
                auto hold = k.play({{press, true}}, l.ticks); if (hold.sent.size() != 2) continue;
                int const gone = hold.sent[1].tick, up = gone + late + 1, down = up + again; ++let; ++st.checks;
                auto r = k.play({{press, true}, {up, false}, {down, true}, {down + 12, false}}, l.ticks);
                int const end = r.died < 0 ? l.ticks : r.died; if (end <= down + 17) continue;
                std::string got; for (auto& d : r.sent) got += (d.down ? " press " : " release ") + std::to_string(d.tick);
                bool order = r.sent.size() >= 3; for (size_t i = 0; i < r.sent.size(); ++i) order &= r.sent[i].down == (i % 2 == 0);
                if (!order) { k.fail("your next click", "the game got" + got); continue; }
                if (r.sent[1].tick != gone) k.fail("your next click", "it lets go on tick " + std::to_string(r.sent[1].tick) + " instead of " + std::to_string(gone));
                if (r.sent[2].tick < down || r.sent[2].tick > down + 16) k.fail("your next click", "pressed on tick " + std::to_string(down) + ", the game got" + got);
            }
            ++st.checks; if (!let) { ++st.failed; st.why.push_back("it never lets go: this tests nothing"); }
        });
    }

    // Real levels: fly the way through, and forget to let go of one of the presses.
    auto level = [](real::Part const& part) {
        Level l = begin(part.name, Mode::Wave, part.speed, part.mini, part.flip); l.ground = false; l.x = part.x; l.y = part.y; l.portalY = part.portalY; l.ticks = part.ticks;
        for (auto const& b : part.boxes) l.objs.push_back({static_cast<Type>(b.type), b.x, b.y, b.w, b.h, b.id, false, b.rot, false, false, b.radius, b.uphill, b.ceiling, b.deadly});
        return l;
    };
    auto clicks = [](real::Part const& part) { std::vector<Click> c; for (int b : part.beats) c.push_back({b, c.size() % 2 == 0}); return c; };
    for (auto const& part : real::parts) for (bool spam : {false, true}) {
        std::string const how = std::string(part.name) + (spam ? ", Wave Spam on" : "");
        add("let go for you, real levels: " + how, [=](CaseResult& st) {
            Level l = level(part); auto const all = clicks(part); Oracle o(l); Tester k(l, 16, st); k.with = kOn; if (spam) k.with["wave-spam"] = 1; Count n;
            // Wave Spam clicks on its own, so only what happens to a slow hold is judged with it on.
            for (size_t i = 0; i < all.size(); i += 2) {
                if (spam && i && all[i].tick - all[i - 1].tick < 30) continue;
                judge(k, o, k.play({all.begin(), all.begin() + static_cast<long>(i) + 1}, l.ticks), l.ticks, n);
            }
            share(spam ? "real levels, Wave Spam on" : "real levels", n);
        });
        if (!spam && std::string(part.name) != "Slaughterhouse, x 17674") add("let go for you, hands off: " + how, [=](CaseResult& st) {
            // (In Slaughterhouse, x 17674 nobody does, so it is left out.) People who get through on their own, clicks a bit off: the same clicks reach the game with the setting on.
            Level l = level(part); auto const all = clicks(part); Tester k(l, 16, st); int alive = 0;
            for (unsigned i = 0; i < 60; ++i) {
                Rng r(i + 7000u * static_cast<unsigned>(g_fresh + 1)); auto c = all;
                for (size_t j = 0; j < c.size() && i; ++j) c[j].tick = std::max(j ? c[j - 1].tick + 1 : 1, c[j].tick + ri(r, -1 - static_cast<int>(i % 3), 1 + static_cast<int>(i % 3)));
                k.with = {}; auto a = k.play(c, l.ticks); if (a.died >= 0) continue;
                { auto twice = k.play(c, l.ticks); if (twice.sent.size() != a.sent.size() || !std::equal(a.sent.begin(), a.sent.end(), twice.sent.begin(), [](auto& x, auto& y) { return x.tick == y.tick; })) continue; } // not the same twice even with it off
                k.with = kOn; auto b = k.play(c, l.ticks); ++alive; ++st.checks;
                if (a.sent.size() != b.sent.size() || !std::equal(a.sent.begin(), a.sent.end(), b.sent.begin(), [](auto& x, auto& y) { return x.tick == y.tick && x.down == y.down; })) k.fail("touches what survives", b.died < 0 ? "other clicks reach the game" : "crash on tick " + std::to_string(b.died));
            }
            ++st.checks; if (!alive) { ++st.failed; st.why.push_back("nobody gets through: this tests nothing"); }
        });
        if (!spam) add("lag, let go for you: " + how, [=](CaseResult& st) {
            Level l = level(part); Tester k(l, 16, st); Pilot p; p.beat = part.beats; World w(l, false); size_t c = 0; bool btn = false;
            for (int t = 0; t < l.ticks && !w.dead(); ++t) {
                float const y = w.g->m_player1->m_pos.y; p.path.push_back(y); std::vector<Click> now;
                if (c < p.beat.size() && p.beat[c] == t) { btn = !btn; ++c; now.push_back({t, btn}); }
                w.tick(now); float const v = (w.g->m_player1->m_pos.y - y) * (btn ? 1 : -1); p.rises.push_back(std::abs(v) < 0.5f && !p.rises.empty() ? p.rises.back() : v);
            }
            p.jitter = 1.5; for (unsigned i = 0; i < 4; ++i) {
                // Only what this setting costs: a tick that takes this long with it off as well is not its fault.
                auto off = fly(l, p, i, l.ticks, true), on = fly(l, p, i, l.ticks, true, kOn);
                for (size_t t = 0; t < std::min(on.us.size(), off.us.size()); ++t) if (off.us[t] > 900) on.us[t] = std::max(0., on.us[t] - off.us[t]);
                judgeCost(k, on, i, "Let Go for You");
            }
        });
    }

    // Holding on that gets through is left alone, however close it is.
    for (float speed : kSpeeds) for (int mini = 0; mini < 2; ++mini) add("let go for you, a hold that gets through: speed " + std::format("{}", speed) + (mini ? ", mini" : ""), [=](CaseResult& st) {
        Level l = begin("straight up", Mode::Wave, speed, mini); l.free = true; l.y = 2000; l.floorY = -100000; l.ticks = 260; float const s = xStep(speed), steep = mini ? 2.f : 1.f;
        for (float x = 40 * s; x < 300 * s; x += 10) for (float side : {-1.f, 1.f}) l.objs.push_back({Type::Hazard, x, l.y + steep * (x - 60 * s) + side * ((mini ? 3.f : 5.f) * (1 + steep) + 5 * steep + 34 + 3 * s), 10, 60, 8});
        Oracle o(l); Tester k(l, 16, st); k.with = kOn; Count n; int fine = 0;
        for (int t = 20 - 4; t <= 24; ++t) { Level q = l; q.y = l.y + 0.f; auto r = k.play({{t, true}}, l.ticks); judge(k, o, r, l.ticks, n); fine += r.died < 0; }
        // held all the way from the level's start, so the way up starts on the line
        for (int off = -3; off <= 3; ++off) { Level q = l; q.y = l.y - steep * 59 * s + off; Oracle oo(q); Tester kk(q, 16, st); kk.with = kOn; auto r = kk.play({{1, true}}, l.ticks); judge(kk, oo, r, l.ticks, n); fine += r.died < 0; }
        ++st.checks; if (!fine) { ++st.failed; st.why.push_back("no hold gets through: this tests nothing"); }
    });

    // Held out of the wave through a portal: past it, your hold counts again (in a ship you fly up with it).
    for (auto [name, type, id] : {std::tuple{"ship", Type::ShipPortal, 13}, {"cube", Type::CubePortal, 12}, {"ball", Type::BallPortal, 47}, {"ufo", Type::UfoPortal, 111}, {"spider", Type::SpiderPortal, 1331}, {"swing", Type::SwingPortal, 1933}, {"robot", Type::RobotPortal, 745}})
        for (int before : {20, 30, 45}) add(std::string("let go for you, held into a portal: ") + name + ", ceiling " + std::to_string(before) + " ticks before it", [=](CaseResult& st) {
            Level l = under("a ceiling", 0.9f, false, false, 70); float const s = xStep(0.9f); l.ticks = 70 + before + 60; l.floorY = 90;
            Obj p = portal(type, (70 + before) * s, l.y); p.id = id; p.h = 2000; l.objs.push_back(p);
            Tester k(l, 1, st); k.with = kOn; auto r = k.play({{20, true}}, l.ticks); ++st.checks; // window 1: the press goes as made
            if (r.sent.size() < 2 || r.sent[1].down) return k.fail("doesn't let go", "in the wave, before the portal");
            if (r.died >= 0 && r.died < 70 + before) return k.fail("doesn't help", "crash on tick " + std::to_string(r.died) + ", before the portal");
            bool const held = r.sent.back().down, wants = type == Type::ShipPortal;
            ++st.checks; if (wants && !held) k.fail("lost input", "you hold the button in the ship, the game doesn't get it");
            for (size_t i = 2; i < r.sent.size(); ++i) if (r.sent[i].tick < 60) k.fail("presses for you", "still in the wave, tick " + std::to_string(r.sent[i].tick));
        });
    add("let go for you, only in the wave", [](CaseResult& st) {
        for (auto m : kModes) if (m != Mode::Wave) {
            Level l = begin("not a wave", m); l.ticks = 200; for (float x : {260.f, 290.f}) l.objs.push_back(spike(x, 90));
            Tester k(l, 16, st); for (int t = 20; t < 120; t += 3) { k.with = {}; auto a = k.play({{t, true}}, l.ticks); k.with = kOn; auto b = k.play({{t, true}}, l.ticks); ++st.checks; if (a.sent.size() != b.sent.size()) k.fail("not a wave", "other clicks reach the game"); }
        }
    });

    // Dying and starting again while you hold: the new attempt knows nothing of the old one.
    for (bool early : {false, true}) add(std::string("let go for you, respawn while you hold: ") + (early ? "it had let go" : "it had not let go yet"), [=](CaseResult& st) {
        Level l = under("a ceiling", 0.9f, false, false, 70); testgame::settings = defaults(16); testgame::settings["wave-let-go"] = 1; int seen = 0;
        for (int stop = early ? 75 : 30; stop < (early ? 90 : 45); ++stop) for (int gap : {0, 5, 30}) {
            World w(l, true); w.g->resetLevel(); g_resetTick = g_tick - 100;
            for (int t = 0; t < stop && !w.dead(); ++t) w.tick(t == 20 ? std::vector<Click>{{t, true}} : std::vector<Click>{});
            bool const let = !w.g->m_delivered.empty() && !w.g->m_delivered.back().down; seen += let == early;
            w.g->resetLevel(); w.g->m_delivered.clear(); g_resetTick = g_tick - 100;
            for (int t = 0; t < gap; ++t) w.tick();
            w.tick({{gap, false}}); w.g->m_delivered.clear();
            for (int t = gap + 1; t < 60; ++t) w.tick(t == gap + 10 ? std::vector<Click>{{t, true}} : std::vector<Click>{});
            ++st.checks; bool pressed = false; for (auto& d : w.g->m_delivered) pressed |= d.down;
            if (!pressed) { ++st.failed; ++g_kinds["lost input"]; st.why.push_back("lost input: the first press of the new attempt never reached the game (reset on tick " + std::to_string(stop) + ")"); }
            w.g->onQuit();
        }
        ++st.checks; if (!seen) { ++st.failed; st.why.push_back("never happens: this tests nothing"); }
    });

    // Two players: each has their own button. One runs into the ceiling, the other one doesn't.
    for (int who = 0; who < 2; ++who) add("let go for you, two players: player " + std::to_string(who + 1) + " holds", [=](CaseResult& st) {
        Level l = begin("two players", Mode::Wave); l.dual = l.two = true; l.portalY = 210; l.ticks = 200;
        for (float x = 100; x < 420; x += 30) for (float y : {110.f, 330.f}) l.objs.push_back({Type::Hazard, x, y, 6, 12, 8});
        Tester k(l, 16, st); int off = 0;
        for (int t = 10; t < 60; t += 3) {
            k.with = {}; auto a = k.play({{t, true, who}}, l.ticks); k.with = kOn; auto b = k.play({{t, true, who}}, l.ticks); off += a.died >= 0;
            for (auto& d : b.sent) { ++st.checks; if (d.player != who) k.fail("wrong player", "player " + std::to_string(d.player + 1) + " never touched the button"); }
            ++st.checks; if (a.died >= 0 && b.died >= 0 && b.died < a.died) k.fail("crashes sooner", "tick " + std::to_string(b.died) + ", without it " + std::to_string(a.died));
        }
        // With two players the mod stays out of everything (see "stay out"), so it doesn't have to save anyone here.
        ++st.checks; if (!off) { ++st.failed; st.why.push_back("nobody crashes: this tests nothing"); }
    });

    // Off, or the whole mod off: a held button stays held.
    for (int mod = 0; mod < 2; ++mod) add(std::string("let go for you, off: ") + (mod ? "the setting" : "the whole mod"), [=](CaseResult& st) {
        for (char const* what : {"a ceiling", "a saw", "a tunnel that turns down"}) for (int t = 16; t < 30; ++t) {
            Level l = under(what, 0.9f, false, false, 70); Tester k(l, 16, st); k.with = {{"enabled", mod}, {"wave-let-go", !mod}}; auto r = k.play({{t, true}}, l.ticks); ++st.checks;
            for (auto& d : r.sent) if (!d.down) k.fail("lets go", "though it's off, tick " + std::to_string(d.tick));
        }
    });
}
}
