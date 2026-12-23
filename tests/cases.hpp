// The test cases. Included by check.cpp inside namespace test.

// ---- the game itself: does the test game move like the real one? -------------------
// moves.inc: moves per tick of the real game, from Nathan's logs.
inline void realMoves(CaseResult& st) {
    static char const* rows[] = {
#include "moves.inc"
    };
    GJBaseGameLayer gl; gl.m_floor = -1e6f; gl.m_gameState.m_isFreeMode = true;
    for (auto* row : rows) {
        std::stringstream s(row); std::string mode; int mini, flip, held, rising, boosted; float speed; double v; s >> mode >> speed >> mini >> flip >> held >> rising >> boosted >> v;
        std::vector<double> dy; for (double d; s >> d;) dy.push_back(d);
        PlayerObject p; p.m_gameLayer = &gl;
        Level l; for (auto m : kModes) if (mode == name(m)) l.mode = m;
        l.speed = speed; l.mini = mini; l.flip = flip; l.yVel = v; l.ground = false; l.y = 0;
        World::start(&p, l); p.m_jumpBuffered = held; p.m_isRising = rising; p.m_accelerationOrSpeed = 1.5; p.m_isAccelerating = boosted;
        ++st.checks;
        for (double want : dy) {
            float y = p.m_pos.y; p.update(0.25f);
            if (std::abs(p.m_pos.y - y - want) > 0.0065) { ++st.failed; st.why.push_back(std::string("the test game moves differently: ") + row); break; }
        }
    }
}

// ---- objects to try in every mode -----------------------------------------------------
struct Kind { char const* name; std::function<void(Level&, float x, Rng&)> put; };
inline std::vector<Kind> kinds() {
    std::vector<Kind> k;
    auto up = [](Level const& l, float h) { return ground(l) + (l.flip ? -h : h); }; // h above the ground, whichever way that is
    k.push_back({"spikes", [](Level& l, float x, Rng& r) { for (int i = 0, n = ri(r, 1, 3); i < n; ++i) l.objs.push_back(onGround(l, x + 30.f * i)); }});
    k.push_back({"saw", [up](Level& l, float x, Rng& r) { float s = static_cast<float>(ri(r, 12, 30)); l.objs.push_back({Type::Hazard, x, up(l, float(ri(r, 0, 60))), 2 * s, 2 * s, 88, false, 0, false, false, s}); }});
    k.push_back({"block", [up](Level& l, float x, Rng& r) { l.objs.push_back(block(x + 60, up(l, 15), 30.f * ri(r, 1, 5))); }});
    k.push_back({"steps", [up](Level& l, float x, Rng& r) { float g = float(ri(r, 90, 130)); for (int i = 0; i < 3; ++i) l.objs.push_back(block(x + g * i, up(l, 15.f + 15 * i), 30, 30.f + 30 * i)); }});
    k.push_back({"breakable block", [up](Level& l, float x, Rng& r) { auto o = block(x, up(l, float(ri(r, 0, 3)) * 30 + 15)); o.type = Type::Breakable; l.objs.push_back(o); }});
    for (int uphill = 0; uphill < 2; ++uphill) for (int steep = 0; steep < 2; ++steep)
        k.push_back({uphill ? steep ? "slope up 45" : "slope up 22" : steep ? "slope down 45" : "slope down 22", [=](Level& l, float x, Rng& r) {
            float h = 30.f * ri(r, 1, 2), w = steep ? h : 2 * h;
            Obj o{Type::Slope, x + w / 2, up(l, h / 2), w, h, 289}; o.uphill = bool(uphill) != l.flip; o.ceiling = l.flip; l.objs.push_back(o);
            if (uphill) l.objs.push_back(block(x + w + 45, up(l, h / 2), 90, h)); else l.objs.push_back(block(x - 45, up(l, h / 2), 90, h));
        }});
    auto orb = [&](char const* n, Type t, int id, float rot = 0, bool down = false) {
        k.push_back({n, [=](Level& l, float x, Rng& r) { Obj o{t, x, up(l, float(ri(r, 1, 9)) * 10), 36, 36, id}; o.rot = rot; o.flipY = down != l.flip; o.multi = ri(r, 0, 3) == 0; l.objs.push_back(o); }});
    };
    orb("yellow orb", Type::YellowJumpRing, 36); orb("pink orb", Type::PinkJumpRing, 141); orb("red orb", Type::RedJumpRing, 1333);
    orb("blue orb", Type::GravityRing, 84); orb("green orb", Type::GreenRing, 1022); orb("black orb", Type::DropRing, 1330);
    orb("dash orb", Type::DashRing, 1704); orb("dash orb up", Type::DashRing, 1704, -30); orb("dash orb down", Type::DashRing, 1704, 30);
    orb("gravity dash orb", Type::GravityDashRing, 1751); orb("spider orb", Type::SpiderOrb, 3004); orb("custom orb", Type::CustomRing, 1594);
    auto pad = [&](char const* n, Type t, int id) {
        k.push_back({n, [=](Level& l, float x, Rng&) { Obj o{t, x, up(l, 3), 25, 6, id}; o.flipY = l.flip; l.objs.push_back(o); }});
    };
    pad("yellow pad", Type::YellowJumpPad, 35); pad("pink pad", Type::PinkJumpPad, 140); pad("red pad", Type::RedJumpPad, 1332);
    pad("blue pad", Type::GravityPad, 67); pad("spider pad", Type::SpiderPad, 3005);
    auto gate = [&](char const* n, Type t, int id, float w = 34, float h = 86) {
        k.push_back({n, [=](Level& l, float x, Rng& r) {
            Obj o{t, x, up(l, float(ri(r, 1, 5)) * 15 + 15), w, h, id}; if (ri(r, 0, 1)) { o.y = up(l, 100); o.h = 300; } // some can be missed
            o.multi = ri(r, 0, 4) == 0; o.free = ri(r, 0, 4) == 0; o.noSnap = ri(r, 0, 4) == 0; l.objs.push_back(o);
        }});
    };
    gate("cube portal", Type::CubePortal, 12); gate("ship portal", Type::ShipPortal, 13); gate("ball portal", Type::BallPortal, 47);
    gate("ufo portal", Type::UfoPortal, 111); gate("wave portal", Type::WavePortal, 660); gate("robot portal", Type::RobotPortal, 745);
    gate("spider portal", Type::SpiderPortal, 1331); gate("swing portal", Type::SwingPortal, 1933);
    gate("upside down portal", Type::InverseGravityPortal, 11, 25, 75); gate("gravity back portal", Type::NormalGravityPortal, 10, 25, 75);
    gate("gravity switch portal", Type::GravityTogglePortal, 2926, 25, 75);
    gate("mini portal", Type::MiniSizePortal, 101, 31, 90); gate("full size portal", Type::RegularSizePortal, 99, 31, 90);
    gate("mirror portal", Type::InverseMirrorPortal, 45); gate("mirror back portal", Type::NormalMirrorPortal, 46);
    gate("dual portal", Type::DualPortal, 286); gate("solo portal", Type::SoloPortal, 287);
    gate("speed 0.5x", Type::Modifier, 200, 35, 44); gate("speed 1x", Type::Modifier, 201, 33, 56); gate("speed 2x", Type::Modifier, 202, 51, 56);
    gate("speed 3x", Type::Modifier, 203, 65, 56); gate("speed 4x", Type::Modifier, 1334, 69, 56);
    auto tele = [&](char const* n, int how) {
        k.push_back({n, [=](Level& l, float x, Rng& r) {
            int me = static_cast<int>(l.objs.size());
            Obj in{Type::TeleportPortal, x, up(l, 45), 34, 86, 2902}, out{Type::Decoration, x + float(ri(r, 0, 5)) * 30, up(l, float(ri(r, 2, 6)) * 15), 34, 86, 2064};
            out.type = Type::TeleportPortal; out.w = out.h = -1000; // the exit is only a place, nothing to touch
            switch (how) {
                case 0: in.id = 747; out.id = 749; out.x = x; break;                         // the old blue and orange pair: only up and down
                case 1: break;
                case 2: in.saveOffset = true; break;
                case 3: in.ignoreX = true; in.gravityMode = 3; break;
                case 4: in.ignoreY = true; in.gravityMode = 2; break;
                case 5: in.force = true; in.forceV = float(ri(r, -3, 3)) * 4; out.rot = 90; break;
                case 6: in.redirect = 1; in.redirectMin = 6; in.redirectMax = 12; out.rot = -90; break;
                case 7: in.type = Type::TeleportOrb; in.id = 3027; in.w = in.h = 36; break;
                case 8: in.target = 5; out.group = 5; break;
                case 9: in.target = 5; out.group = 5; break;                                 // random: two exits
            }
            if (how < 8) in.exit = me + 1;
            l.objs.push_back(in); l.objs.push_back(out);
            if (how == 9) { out.y = up(l, 120); l.objs.push_back(out); }
        }});
    };
    tele("teleport, old pair", 0); tele("teleport", 1); tele("teleport, keeps offset", 2); tele("teleport, only y, flips", 3); tele("teleport, only x, upside down", 4);
    tele("teleport, sets speed", 5); tele("teleport, turns speed", 6); tele("teleport orb", 7); tele("teleport to a group", 8); tele("teleport, random exit", 9);
    k.push_back({"coin", [up](Level& l, float x, Rng& r) { l.objs.push_back({Type::UserCoin, x, up(l, float(ri(r, 1, 6)) * 15), 40, 40, 1329}); }});
    k.push_back({"other trigger", [up](Level& l, float x, Rng&) { l.objs.push_back({Type::Modifier, x, up(l, 45), 30, 200, 901}); }});
    return k;
}

// The same at an angle. The game tests those with their turned box against the player's own
// turned box, so how the icon is turned decides the tick you touch them.
inline std::vector<Kind> turnedKinds() {
    std::vector<Kind> k;
    auto up = [](Level const& l, float h) { return ground(l) + (l.flip ? -h : h); };
    auto angle = [](Rng& r) { return static_cast<float>(ri(r, 1, 5) * 15 * (ri(r, 0, 1) ? 1 : -1)); }; // 15 to 75 degrees either way
    auto add = [&](char const* n, Type t, int id, float w, float h, int low, int high) {
        k.push_back({n, [=](Level& l, float x, Rng& r) { Obj o{t, x, up(l, static_cast<float>(ri(r, low, high)) * 15), w, h, id}; o.rot = angle(r); o.multi = ri(r, 0, 4) == 0; l.objs.push_back(o); }});
    };
    add("turned upside down portal", Type::InverseGravityPortal, 11, 25, 75, 2, 8); add("turned gravity back portal", Type::NormalGravityPortal, 10, 25, 75, 2, 8);
    add("turned gravity switch portal", Type::GravityTogglePortal, 2926, 25, 75, 2, 8);
    add("turned ship portal", Type::ShipPortal, 13, 34, 86, 2, 6); add("turned ball portal", Type::BallPortal, 47, 34, 86, 2, 6);
    add("turned wave portal", Type::WavePortal, 660, 34, 86, 2, 6); add("turned cube portal", Type::CubePortal, 12, 34, 86, 2, 6);
    add("turned mini portal", Type::MiniSizePortal, 101, 31, 90, 2, 6); add("turned speed 3x", Type::Modifier, 203, 65, 56, 1, 6);
    add("turned yellow orb", Type::YellowJumpRing, 36, 36, 36, 1, 6); add("turned blue orb", Type::GravityRing, 84, 36, 36, 1, 6);
    add("turned dash orb", Type::DashRing, 1704, 36, 36, 1, 6); add("turned yellow pad", Type::YellowJumpPad, 35, 25, 6, 1, 4);
    add("turned spike", Type::Hazard, 8, 6, 12, 1, 6);
    k.push_back({"turned long spikes", [=](Level& l, float x, Rng& r) { for (int i = 0; i < 3; ++i) { Obj o{Type::Hazard, x + 45.f * i, up(l, static_cast<float>(ri(r, 0, 7)) * 15), 10, 40, 8}; o.rot = angle(r); l.objs.push_back(o); } }});
    return k;
}

// Dangers after the object: this is what clicks get judged by.
inline void dangers(Level& l, float x, Rng& r, int n) {
    float g = ground(l);
    for (int i = 0; i < n; ++i) {
        x += static_cast<float>(ri(r, 40, 220));
        float step = l.flip ? -30.f : 30.f;
        switch (ri(r, 0, 6)) {
            case 0: case 1: l.objs.push_back(onGround(l, x)); break;
            case 2: l.objs.push_back(onGround(l, x)); l.objs.push_back(onGround(l, x + 30)); break;
            case 3: l.objs.push_back(spike(x, g + step * ri(r, 2, 5), ri(r, 0, 1))); break;
            case 4: l.objs.push_back(block(x, g + step * (ri(r, 0, 4) + 0.5f))); break;
            case 5: { float s = static_cast<float>(ri(r, 10, 24)); l.objs.push_back({Type::Hazard, x, g + step * ri(r, 1, 6), 2 * s, 2 * s, 88, false, 0, false, false, s}); break; }
            default: l.objs.push_back(spike(x, 90)); l.objs.push_back(spike(x, 390, true)); break;
        }
    }
}

// The letter blocks. They sit on blocks and say what those do to you.
inline std::vector<Kind> letters() {
    std::vector<Kind> k;
    auto up = [](Level const& l, float h) { bool cube = l.mode == Mode::Cube || l.mode == Mode::Robot; float top = cube ? 300.f : l.mode == Mode::Ball ? 330.f : l.mode == Mode::Spider ? 360.f : 390.f; return l.flip ? top - h : 90 + h; };
    // A row of blocks with a letter on each of the first `with`.
    auto row = [up](Level& l, float x, float h, float tall, int many, int with, int id) {
        l.objs.push_back(block(x + 15.f * many, up(l, h), 30.f * many, tall));
        for (int i = 0; i < with; ++i) l.objs.push_back({Type::Special, x + 15 + 30.f * i, up(l, h), 30, tall + 10, id});
    };
    k.push_back({"D blocks, slide", [=](Level& l, float x, Rng& r) { float h = 15.f * ri(r, 1, 3); int n = ri(r, 4, 9); row(l, x, h / 2, h, n, n, 1755); }});
    k.push_back({"D blocks, slide tunnel", [=](Level& l, float x, Rng& r) { float h = 15.f * ri(r, 1, 3), gap = 30.f * ri(r, 1, 3); int n = ri(r, 4, 9); row(l, x, h / 2, h, n, n, 1755); row(l, x, h + gap + 30, 60, n, n, 1755); }});
    k.push_back({"D blocks that end before the block does", [=](Level& l, float x, Rng& r) { float h = 15.f * ri(r, 1, 3); int n = ri(r, 6, 10); row(l, x, h / 2, h, n, ri(r, 2, 4), 1755); }});
    k.push_back({"H blocks", [=](Level& l, float x, Rng& r) { int n = ri(r, 3, 8); row(l, x, 30.f + 15 * ri(r, 2, 5), 30, n, n, 1859); }});
    k.push_back({"J blocks", [=](Level& l, float x, Rng& r) { int n = ri(r, 3, 8); row(l, x, 15, 30, n, n, 1813); }});
    k.push_back({"S blocks after a dash orb", [=](Level& l, float x, Rng& r) { l.objs.push_back({Type::DashRing, x, up(l, 10.f * ri(r, 2, 7)), 36, 36, 1704}); l.objs.push_back({Type::Special, x + 30.f * ri(r, 3, 7), up(l, 60), 30, 200, 1829}); }});
    return k;
}

// A level where the timing of one click decides: some ticks doom you, some don't,
// and the object can be reached before that. Tries `tries` made-up ones.
inline bool interesting(Oracle& o, int from, int to) {
    bool no = false, yes = false;
    for (int t = from; t <= to && !(no && yes); t += 7) {
        o.replay({}, t); if (o.w.dead()) break;
        State s; grab(o.w, s);
        auto c = o.savable(s, t, 0, true); no |= c == Can::No; yes |= c == Can::Yes;
    }
    return no && yes;
}
inline int g_fresh = 0; // -fresh N: other made-up levels than the usual ones (0)
inline Level madeUp(std::string const& what, Mode m, Kind const& k, int seed) {
    Level best;
    float const speeds[] = {0.9f, 0.9f, 0.9f, 0.7f, 1.1f, 1.3f, 1.6f};
    for (int i = 0; i < 40; ++i) {
        Rng r(static_cast<unsigned>(seed * 1000 + i));
        Level l = begin(what + ", seed " + std::to_string(seed * 1000 + i), m, speeds[r() % 7], r() % 4 == 0, r() % 4 == 0);
        float x = 60 * xStep(l.speed) + static_cast<float>(ri(r, 40, 120));
        k.put(l, x, r);
        dangers(l, x, r, ri(r, 1, 3));
        l.ticks = 420;
        if (!i) best = l;
        Oracle o(l, 4000);
        if (interesting(o, 20, 110)) return l;
    }
    return best;
}

inline void addTests() {
    add("test game: moves like the real one", realMoves);

    // ---- cube, spikes: every tick, every speed, both sizes, both ways up
    for (float v : kSpeeds) for (int look = 0; look < 4; ++look) for (int n = 1; n <= 3; ++n)
        add("cube spikes: " + std::to_string(n) + " at speed " + std::format("{}", v) + (look & 1 ? ", mini" : "") + (look & 2 ? ", upside down" : ""), [=](CaseResult& st) {
            Level l = begin("spikes", Mode::Cube, v, look & 1, look & 2);
            float x = 90 * xStep(v);
            for (int i = 0; i < n; ++i) l.objs.push_back(onGround(l, x + 30.f * i));
            sweep(l, st, 30, 95, 8); sweep(l, st, 60, 95, 60, 16, 5);
        });
    // ---- the Buffer Window setting is a hard limit
    for (int w : {1, 4, 16, 40, 120}) add("buffer window: " + std::to_string(w) + " ticks", [=](CaseResult& st) {
        Level l = begin("spikes", Mode::Cube); float x = 130 * xStep(0.9f);
        for (int i = 0; i < 3; ++i) l.objs.push_back(onGround(l, x + 30.f * i));
        sweep(l, st, 20, 135, 8, w, 3);
    });

    // ---- every object in every mode
    auto all = kinds();
    for (size_t k = 0; k < all.size(); ++k) for (auto m : kModes) for (int seed = 1; seed <= 2; ++seed)
        add(std::string(name(m)) + ": " + all[k].name + " " + std::to_string(seed), [=, kind = all[k]](CaseResult& st) {
            Level l = madeUp(std::string(name(m)) + " " + kind.name, m, kind, static_cast<int>(k) * 40 + static_cast<int>(m) * 5 + seed + g_fresh * 10007);
            sweep(l, st, 14, 120, seed == 1 ? 10 : 45, 16, 4);
        });

    // ---- letter blocks: D in the wave the most, that's where levels use it
    auto letter = letters();
    for (size_t k = 0; k < letter.size(); ++k) for (auto m : kModes) for (int seed = 1; seed <= (m == Mode::Wave && k < 3 ? 10 : 2); ++seed)
        add("letter blocks, " + std::string(name(m)) + ": " + letter[k].name + " " + std::to_string(seed), [=, kind = letter[k]](CaseResult& st) {
            Level l = madeUp(std::string(name(m)) + " " + kind.name, m, kind, 12000 + static_cast<int>(k) * 80 + static_cast<int>(m) * 10 + seed + g_fresh * 10007);
            sweep(l, st, 14, 120, seed == 1 ? 10 : 45, 16, 4);
        });

    // ---- the same at an angle
    auto turned = turnedKinds();
    for (size_t k = 0; k < turned.size(); ++k) for (auto m : kModes) for (int seed = 1; seed <= 2; ++seed)
        add("turned " + std::string(name(m)) + ": " + turned[k].name + " " + std::to_string(seed), [=, kind = turned[k]](CaseResult& st) {
            Level l = madeUp(std::string(name(m)) + " " + kind.name, m, kind, 5000 + static_cast<int>(k) * 40 + static_cast<int>(m) * 5 + seed + g_fresh * 10007);
            sweep(l, st, 14, 120, seed == 1 ? 10 : 45, 16, 4);
        });
    // ---- levels from before 2.2 keep two old bugs: saws only look at your corners, and upside down "falling" is off
    for (auto m : kModes) for (char const* what : {"saw", "gravity switch portal"}) for (int seed = 1; seed <= 2; ++seed)
        add("old level " + std::string(name(m)) + ": " + what + " " + std::to_string(seed), [=](CaseResult& st) {
            for (auto& kind : kinds()) if (std::string(kind.name) == what) {
                Level l = madeUp(std::string(name(m)) + " " + what, m, {what, [&](Level& l, float x, Rng& r) { l.old = true; kind.put(l, x, r); }}, 9000 + (what[0] == 's' ? 0 : 50) + static_cast<int>(m) * 5 + seed + g_fresh * 10007);
                sweep(l, st, 14, 120, seed == 1 ? 10 : 45, 16, 4);
            }
        });

    // ---- several clicks in a row through made-up levels with a bit of everything
    for (auto m : kModes) for (int seed = 1; seed <= 25; ++seed) add(std::string("mixed ") + name(m) + ": " + std::to_string(seed), [=, seed = seed + g_fresh * 1000](CaseResult& st) {
        static auto const all = kinds();
        Rng r(static_cast<unsigned>(seed * 77 + static_cast<int>(m) * 10007));
        Level l = begin(std::string("mixed ") + name(m) + " " + std::to_string(seed), m, kSpeeds[r() % 5], r() % 3 == 0, r() % 3 == 0);
        float x = 150;
        for (int i = 0; i < 4; ++i) { all[r() % all.size()].put(l, x, r); dangers(l, x, r, 1); x += static_cast<float>(ri(r, 200, 380)); }
        l.ticks = 450;
        Oracle o(l, 15000); Tester k(l, ri(r, 0, 1) ? 16 : 24, st);
        for (int run = 0; run < 6; ++run) {
            std::vector<Click> c; int t = ri(r, 12, 60); bool down = true;
            while (t < 420) { c.push_back({t, down}); down = !down; t += down ? ri(r, 6, 70) : ri(r, 2, 40); }
            k.full(c, o);
        }
    });

    for (auto m : kModes) for (int seed = 1; seed <= 10; ++seed) add(std::string("mixed turned ") + name(m) + ": " + std::to_string(seed), [=, seed = seed + g_fresh * 1000](CaseResult& st) {
        static auto const all = turnedKinds();
        Rng r(static_cast<unsigned>(seed * 83 + static_cast<int>(m) * 10007));
        Level l = begin(std::string("mixed turned ") + name(m) + " " + std::to_string(seed), m, kSpeeds[r() % 5], r() % 3 == 0, r() % 3 == 0);
        float x = 150;
        for (int i = 0; i < 4; ++i) { all[r() % all.size()].put(l, x, r); dangers(l, x, r, 1); x += static_cast<float>(ri(r, 200, 380)); }
        l.ticks = 450;
        Oracle o(l, 15000); Tester k(l, ri(r, 0, 1) ? 16 : 24, st);
        for (int run = 0; run < 6; ++run) {
            std::vector<Click> c; int t = ri(r, 12, 60); bool down = true;
            while (t < 420) { c.push_back({t, down}); down = !down; t += down ? ri(r, 6, 70) : ri(r, 2, 40); }
            k.full(c, o);
        }
    });

    // ---- spam: fast clicks in every mode, some of them faster than the window
    for (auto m : kModes) for (int gap : {2, 5, 9, 15}) add(std::string("spam: ") + name(m) + " every " + std::to_string(2 * gap) + " ticks", [=](CaseResult& st) {
        Level l = begin("spam", m); l.ticks = 330;
        for (float x = 260; x < 420; x += 75) l.objs.push_back(onGround(l, x));
        Tester k(l, 16, st);
        for (int phase = 0; phase < 6; ++phase) {
            std::vector<Click> c; bool down = true;
            for (int t = 15 + phase; t < 300; t += gap, down = !down) c.push_back({t, down});
            if (!down) c.push_back({310, false});
            auto r = k.play(c, l.ticks); k.inputs(r, 0, l.ticks);
        }
    });
    // Press and release within one tick still make a click.
    for (auto m : kModes) add(std::string("spam: ") + name(m) + ", press and release on the same tick", [=](CaseResult& st) {
        Level l = begin("same tick", m); l.ticks = 200; l.objs.push_back(onGround(l, 200));
        Tester k(l, 16, st);
        for (int t = 14; t < 130; t += 5) { auto r = k.play({{t, true}, {t, false}, {t + 30, true}, {t + 30, false}}, l.ticks); k.inputs(r, 0, l.ticks); }
    });

    // ---- open space: the mod has nothing to do
    for (auto m : kModes) for (float v : kSpeeds) add(std::string("open space: ") + name(m) + " at speed " + std::format("{}", v), [=](CaseResult& st) {
        Rng r(static_cast<unsigned>(m) + 5u); Level l = begin("nothing around", m, v); l.ticks = 330; Tester k(l, 16, st);
        for (int run = 0; run < 5; ++run) {
            std::vector<Click> c; bool down = true; for (int t = 15; t < 320; t += ri(r, 4, 40), down = !down) c.push_back({t, down});
            // On the ground modes a press in the air does nothing until you land. Nathan's rule
            // (Dec 2) lets it wait for the first tick that does something; the oracle checks that.
            if (m == Mode::Cube || m == Mode::Ball || m == Mode::Robot) { Oracle o(l); k.full(c, o); }
            else k.untouched(c, l.ticks, true);
        }
    });

    // ---- times the mod must stay out of
    for (auto m : kModes) {
        auto level = [=] { Level l = begin("stay out", m); l.ticks = 260; for (float x : {260.f, 330.f, 420.f}) l.objs.push_back(onGround(l, x)); l.objs.push_back({Type::YellowJumpRing, 300, 150, 36, 36, 36}); return l; };
        auto clicks = [](int from) { std::vector<Click> c; bool down = true; for (int t = from; t < 250; t += down ? 9 : 14, down = !down) c.push_back({t, down}); return c; };
        add(std::string("stay out: ") + name(m) + ", switched off", [=](CaseResult& st) { Level l = level(); Tester k(l, 16, st); for (int f = 12; f < 30; ++f) k.untouched(clicks(f), l.ticks, false); });
        add(std::string("stay out: ") + name(m) + ", platformer", [=](CaseResult& st) { Level l = level(); l.platformer = true; Tester k(l, 16, st); for (int f = 12; f < 30; ++f) k.untouched(clicks(f), l.ticks, true); });
        add(std::string("stay out: ") + name(m) + ", dual with one button", [=](CaseResult& st) { Level l = level(); l.dual = true; l.portalY = 210; Tester k(l, 16, st); for (int f = 12; f < 30; ++f) k.untouched(clicks(f), l.ticks, true); });
    }
    add("stay out: right after a respawn", [](CaseResult& st) {
        Level l = begin("respawn", Mode::Cube); l.ticks = 60; l.objs.push_back(onGround(l, 40)); Tester k(l, 16, st);
        for (int t = 0; t < 8; ++t) k.untouched(press(t, 5), l.ticks, true, 0);
    });

    // ---- dual with two players: each has their own button
    for (auto m : kModes) add(std::string("two players: ") + name(m), [=](CaseResult& st) {
        Level l = begin("two players", m); l.dual = l.two = true; l.portalY = 210; l.ticks = 260;
        for (float x : {260.f, 290.f, 480.f}) { l.objs.push_back(spike(x, 90)); }
        Tester k(l, 16, st); Rng r(static_cast<unsigned>(m) + 3u);
        for (int run = 0; run < 25; ++run) {
            std::vector<Click> c;
            for (int p = 0; p < 2; ++p) { bool down = true; for (int t = ri(r, 12, 40); t < 250; t += ri(r, 5, 45), down = !down) c.push_back({t, down, p}); }
            std::stable_sort(c.begin(), c.end(), [](auto& a, auto& b) { return a.tick < b.tick; });
            auto q = k.play(c, l.ticks); k.inputs(q, 0, l.ticks); k.inputs(q, 1, l.ticks);
        }
    });

    // ---- a new attempt starts clean: a press that was waiting doesn't fire in it
    for (int release = 0; release < 2; ++release) add(std::string("respawn: a waiting press ") + (release ? "you already let go of" : "you still hold"), [=](CaseResult& st) {
        Level l = begin("respawn", Mode::Cube); for (float x : {260.f, 290.f, 320.f}) l.objs.push_back(onGround(l, x));
        testgame::settings = defaults(16);
        // The jump that clears all three starts on tick 166: with a window of 16, a press on 151 to
        // 165 has to wait for it. (Until Dec 23 this pressed on 100 to 149, where no tick helps.)
        int waiting = 0;
        for (int t = 140; t < 170; ++t) {
            World w(l, true); w.g->resetLevel(); g_resetTick = g_tick - 100;
            for (int i = 0; i < t && !w.dead(); ++i) w.tick();
            w.tick({{t, true}});
            bool waits = w.g->m_delivered.empty() && !w.dead();
            if (release) w.tick({{t + 1, false}});
            w.g->m_delivered.clear();
            w.g->resetLevel(); w.g->m_delivered.clear();
            waiting += waits;
            for (int i = 0; i < 40; ++i) w.tick();
            ++st.checks;
            bool pressed = false; for (auto& d : w.g->m_delivered) pressed |= d.down;
            if (release && pressed) { ++st.failed; ++g_kinds["invented input"]; st.why.push_back("invented input: a press from the last attempt fired in the new one (press " + std::to_string(t) + ")"); }
            if (w.dead()) { ++st.failed; st.why.push_back("dead at the start of the new attempt"); }
            w.g->onQuit();
        }
        ++st.checks; if (waiting < 15) { ++st.failed; st.why.push_back("only " + std::to_string(waiting) + " presses were held back, 15 have to wait"); }
    });
    add("respawn: leaving the level in the middle of everything", [](CaseResult& st) {
        for (auto m : kModes) for (int t = 20; t < 100; t += 9) {
            Level l = begin("quit", m); l.objs.push_back(onGround(l, 200)); World w(l, true); w.g->resetLevel(); g_resetTick = g_tick - 100;
            for (int i = 0; i < t; ++i) w.tick();
            w.tick({{t, true}}); w.g->onQuit(); ++st.checks;
            World v(l, true); v.g->resetLevel(); g_resetTick = g_tick - 100; v.tick({{0, true}}); v.tick(); v.g->onQuit();
        }
    });

    // ---- what the mod is for: early clicks that would have killed you
    // `last`: later ticks only live by another route (under the corridor instead of through it).
    auto rescue = [](std::string what, std::function<Level()> make, int from, int to, int len, int window, int last = 1 << 30) {
        add("saves you: " + what, [=](CaseResult& st) {
            Level l = make(); Oracle o(l); Tester k(l, window, st); int saved = 0, lost = 0;
            for (int t = from; t <= to; ++t) {
                auto r = k.play(press(t, len), l.ticks); k.inputs(r, 0, l.ticks);
                o.replay({}, t); if (o.w.dead()) continue; State s; grab(o.w, s);
                bool alone = o.alone(s, t, 0, true, l.ticks - t, nullptr, len) == l.ticks - t, could = false;
                for (int d = 1; d <= window && t + d <= last; ++d) could |= o.alone(s, t, d, true, l.ticks - t, nullptr, len) == l.ticks - t;
                ++st.checks;
                if (alone && r.died >= 0) k.fail("made worse", "press " + std::to_string(t) + " lives without the mod, dies with it");
                if (!alone && could) { if (r.died < 0) ++saved; else { ++lost; k.fail("not saved", "press " + std::to_string(t) + " dies, a later tick in the window lives"); } }
            }
            if (!saved && !lost) { ++st.failed; st.why.push_back("nothing to save: this tests nothing"); }
        });
    };
    rescue("cube, triple spike", [] { Level l = begin("triple", Mode::Cube); for (float x : {290.f, 320.f, 350.f}) l.objs.push_back(onGround(l, x)); l.ticks = 400; return l; }, 130, 215, 8, 16);
    rescue("wave, one click up a tight diagonal", [] {
        Level l = begin("diagonal", Mode::Wave); l.free = true; l.ticks = 300; l.y = 200; float s = xStep(0.9f);
        // down for 60 ticks, then up: blocks above and below the way up
        float x = 60 * s, y = 200 - 60 * s;
        for (int i = 2; i < 13; ++i) { l.objs.push_back(block(x + 20.f * i + 34, y + 20.f * i, 20, 20)); l.objs.push_back(block(x + 20.f * i - 34, y + 20.f * i, 20, 20)); }
        return l; }, 36, 70, 400, 24, 64);
    // Nathan's interview, Dec 23. A wall with a hole in it, `lead` ticks up the diagonal from where you
    // should press, and a diagonal tunnel behind it. Pressed early you hit the wall above the hole.
    // Longest Wave Wait (Nathan, Dec 23) sets how long: at its default, and turned up to the whole Buffer Window.
    for (bool longWaits : {false, true}) for (int upside = 0; upside < 2; ++upside) for (int mini = 0; mini < 2; ++mini) for (float speed : {0.7f, 0.9f, 1.1f, 1.3f, 1.6f}) for (int lead : {12, 30, 90}) for (int window : {8, 16, 40})
        add("interview, wave through a hole: " + std::to_string(lead) + " ticks ahead, speed " + std::format("{}", speed) + (mini ? ", mini" : "") + (upside ? ", upside down" : "") + ", window " + std::to_string(window) + (longWaits ? ", long waits" : ""), [=](CaseResult& st) {
            Level l = begin("hole", Mode::Wave, speed, mini, upside); l.free = true; l.ticks = 330; l.floorY = 90;
            float s = xStep(speed), way = upside ? -1.f : 1.f, steep = mini ? 2.f : 1.f, x0 = 70 * s;
            l.y = 2000; float y0 = l.y - way * steep * x0, half = steep * 5 * s + 12;
            for (int i = 0; i < 8; ++i) {
                float x = x0 + lead * s + 10.f * i, y = y0 + way * steep * (x - x0), tall = i ? 100.f : 900.f;
                for (float side : {-1.f, 1.f}) l.objs.push_back({Type::Hazard, x, y + side * (half + tall / 2), 10, tall, 8});
            }
            Oracle o(l); Tester k(l, window, st); if (longWaits) k.with = {{"wave-wait", window}}; int through = 0, saved = 0;
            for (int t = 70 - std::min(window + 4, 44); t <= 76; ++t) {
                auto r = k.play({{t, true}}, l.ticks); k.inputs(r, 0, l.ticks); k.decisions(r, o);
                o.replay({}, t); State at; grab(o.w, at);
                if (o.alone(at, t, 0, true, 150) == 150) ++through; else saved += r.died < 0;
            }
            ++st.checks; if (!through) { ++st.failed; st.why.push_back("nobody gets through: this tests nothing"); }
        });
    // Ashley Wave Trials 2, right at the start: hold the press and you hit a saw 42 ticks later, press about 10
    // ticks later and you pass under it. "Delay about 10 ticks: hold-through that works wins."
    // That is longer than the default Longest Wave Wait (8), so with that turned up.
    add("interview, wave under the first saw, long waits", [](CaseResult& st) {
        Level l = begin("first saw", Mode::Wave, 0.7f); l.free = true; l.ticks = 300; l.floorY = 90;
        float s = xStep(0.7f); int const at112 = static_cast<int>(std::lround(112 / s)); l.y = 127 + at112 * s;
        l.objs.push_back({Type::Hazard, 165, 174, 14, 14, 88, false, 0, false, false, 7});
        Oracle o(l); Tester k(l, 16, st); k.with = {{"wave-wait", 16}}; int saved = 0;
        for (int t = at112 - 3; t <= at112 + 3; ++t) {
            auto r = k.play({{t, true}}, l.ticks); k.inputs(r, 0, l.ticks); k.decisions(r, o);
            o.replay({}, t); State at; grab(o.w, at); ++st.checks;
            if (o.alone(at, t, 0, true, 150) < 150) { ++saved; if (r.died >= 0) k.fail("not saved", "press " + std::to_string(t) + " hits the saw, a later tick in the window passes under it"); }
        }
        ++st.checks; if (!saved) { ++st.failed; st.why.push_back("nobody hits the saw: this tests nothing"); }
    });
    // The first click of a spam comes early, the rest is on the beat (question 5): wait if that fixes it.
    // Also when you just flew the same spot, first cleanly and then a bit earlier each time: knowing that must not hurt.
    for (bool again : {false, true}) for (float speed : {0.7f, 0.9f, 1.1f, 1.3f, 1.6f}) for (int beat : {4, 6, 8, 12})
        add(std::string("interview, wave spam entry") + (again ? ", try after try" : "") + ": every " + std::to_string(beat) + " ticks, speed " + std::format("{}", speed), [=](CaseResult& st) {
            Level l = begin("spam entry", Mode::Wave, speed); l.free = true; l.floorY = 90; l.y = 500; float s = xStep(speed);
            int const start = 40, beats = 14, end = start + beat * beats; l.ticks = end + 1;
            // A flat corridor just wide enough to go up and down in, 2.5 ticks to spare each way.
            float low = l.y - start * s, high = low + beat * s;
            for (float x = (start + 1) * s; x < (end + 20) * s; x += 10) for (float side : {-1.f, 1.f})
                l.objs.push_back({Type::Hazard, x + 10, (side < 0 ? low : high) + side * (5 + 2.5f * s + 30), 10, 60, 8});
            Oracle o(l); Tester k(l, 16, st); k.remember = again; forget(); int saved = 0;
            for (int early = 0; early <= 4; ++early) {
                auto clicks = [&](int first) { std::vector<Click> c{{first, true}}; for (int i = 1; i < beats; ++i) c.push_back({start + beat * i, i % 2 == 0}); return c; };
                auto lives = [&](int first) { o.replay(clicks(first), l.ticks); return !o.w.dead(); };
                int const t = start - early; bool now = lives(t), later = false;
                for (int d = 1; d <= 16 && t + d < start + beat; ++d) later |= lives(t + d);
                if (!now && !later) continue;
                auto r = k.play(clicks(t), l.ticks); k.inputs(r, 0, l.ticks); ++st.checks;
                if (r.died < 0) { saved += !now; continue; }
                k.fail(now ? "made worse" : "not saved", "first click " + std::to_string(early) + " ticks early, " + (now ? "it lives without the mod" : "a later one fixes it"));
            }
            ++st.checks; if (!saved && !st.failed) { ++st.failed; st.why.push_back("nothing to save: this tests nothing"); }
        });
    // Nathan, Dec 23: the wave lets go one tick before a gravity portal and misses it. You hold your way
    // up a diagonal tunnel with a portal in it. Let go in the portal and you keep going up, before it you drop.
    // Before the portal it must wait as long as it takes. After it, as long as Longest Wave Wait says: 8, or turned up.
    for (bool longWaits : {false, true}) for (int upside = 0; upside < 2; ++upside) for (int mini = 0; mini < 2; ++mini) for (float speed : {0.9f, 1.1f, 1.3f}) for (float rot : {0.f, 45.f, -45.f, 30.f, -60.f})
        add("wave into a gravity portal: turned " + std::to_string(static_cast<int>(rot)) + ", speed " + std::format("{}", speed) + (mini ? ", mini" : "") + (upside ? ", upside down" : "") + (longWaits ? ", long waits" : ""), [=](CaseResult& st) {
            Level l = begin("tunnel", Mode::Wave, speed, mini, upside); l.free = true; l.ticks = 260; l.y = upside ? 900 : 200; l.floorY = 90;
            float s = xStep(speed), way = upside ? -1.f : 1.f, steep = mini ? 2.f : 1.f, x0 = 20 * s, y0 = l.y - way * steep * x0, wide = mini ? 20.f : 28.f;
            float at80 = 80, turn = rot;
            if (g_fresh) { // -fresh: another portal, angle and tunnel width
                Rng r(static_cast<unsigned>(g_fresh * 1009 + upside * 7 + mini * 13 + static_cast<int>(speed * 100) * 17 + static_cast<int>(rot) * 31));
                at80 = static_cast<float>(ri(r, 65, 95)); turn = rot == 0 ? 0 : static_cast<float>(ri(r, -80, 80)); wide += static_cast<float>(ri(r, -3, 8));
            }
            for (float x = x0 + 60; x < 235 * s; x += 10) for (float side : {-1.f, 1.f}) l.objs.push_back(block(x + side * wide, y0 + way * steep * (x - x0), 10, 10 * steep));
            float px = at80 * s; Obj p{upside ? Type::NormalGravityPortal : Type::InverseGravityPortal, px, y0 + way * steep * (px - x0), 25, 75, upside ? 10 : 11}; p.rot = way * turn; l.objs.push_back(p);
            Oracle o(l); Tester k(l, 16, st); if (longWaits) k.with = {{"wave-wait", 16}}; int saved = 0, fine = 0;
            for (int t = 40; t <= 100; ++t) {
                std::vector<Click> clicks{{20, true}, {t, false}};
                auto r = k.play(clicks, l.ticks); k.inputs(r, 0, l.ticks); k.decisions(r, o);
                o.replay({{20, true}}, t); if (o.w.dead()) continue; State at; grab(o.w, at);
                auto lives = [&](int d) { return o.alone(at, t, d, false, l.ticks - t) == l.ticks - t; };
                bool now = lives(0), later = false; int const most = longWaits || at.d.m_isUpsideDown == (upside > 0) ? 16 : 8;
                for (int d = 1; d <= most; ++d) later |= lives(d);
                fine += now; ++st.checks;
                if (now && r.died >= 0) k.fail("made worse", "release " + std::to_string(t) + " lives without the mod, dies with it");
                if (!now && later) { if (r.died < 0) ++saved; else k.fail("not saved", "release " + std::to_string(t) + " dies, a later tick in the window lives"); }
            }
            ++st.checks; if (!saved && !st.failed && !g_fresh) { ++st.failed; st.why.push_back("nothing to save: this tests nothing (" + std::to_string(fine) + " fine as played)"); }
        });
    for (auto [n, t, id] : {std::tuple{"ship", Type::ShipPortal, 13}, {"ball", Type::BallPortal, 47}, {"ufo", Type::UfoPortal, 111}, {"wave", Type::WavePortal, 660}, {"robot", Type::RobotPortal, 745}, {"spider", Type::SpiderPortal, 1331}, {"swing", Type::SwingPortal, 1933}})
        add(std::string("through a portal: cube jump into ") + n + ", danger on the far side", [=](CaseResult& st) {
            // A jump carries you into the portal; saws right behind it leave one height open.
            for (float open : {130.f, 160.f, 190.f}) {
                Level l = begin("jump into " + std::string(n), Mode::Cube); l.ticks = 330;
                Obj p = portal(t, 330, 160); p.id = id; p.h = 200; l.objs.push_back(p);
                for (float y = 60; y < 420; y += 18) if (std::abs(y - open) > 40) l.objs.push_back({Type::Hazard, 390, y, 18, 18, 88, false, 0, false, false, 9});
                sweep(l, st, 150, 250, 12, 16, 2);
            }
        });
    // Ashley Wave Trials, 79%, Nathan, Dec 23: saws ringed with four cube portals each. Touch one and you're a
    // cube that falls to its death, so going into a portal isn't getting through. Your press has to take you
    // up between two rings: pressed too early you hit the first, too late the second.
    for (auto [n, t, id] : {std::tuple{"cube", Type::CubePortal, 12}, {"robot", Type::RobotPortal, 745}, {"ball", Type::BallPortal, 47}})
        for (int upside = 0; upside < 2; ++upside) for (int mini = 0; mini < 2; ++mini) for (float speed : kSpeeds) for (int open : {5, 10, 16}) if (speed > 0.8f || !mini || open < 16) // that one leaves nothing to save
            add(std::string("portal trap: ") + n + ", " + std::to_string(open) + " ticks to get between them, speed " + std::format("{}", speed) + (mini ? ", mini" : "") + (upside ? ", upside down" : ""), [=](CaseResult& st) {
                Level l = begin("portal trap", Mode::Wave, speed, mini, upside); l.free = true; l.floorY = -100000; l.y = 5000; l.ticks = 420;
                float const s = xStep(speed), way = upside ? -1.f : 1.f, steep = mini ? 2.f : 1.f, x0 = 120 * s, y0 = l.y - way * steep * x0;
                // How far (in height) a ring reaches from its middle, seen along your way up.
                float const reach = std::max(25 + 45 * steep, 45 + 25 * steep) + (mini ? 3.f : 5.f) * (1 + steep) + open * s * steep;
                auto ring = [&](float x, float y) {
                    l.objs.push_back({Type::Hazard, x, y, 44, 44, 88, false, 0, false, false, 22});
                    for (float side : {-1.f, 1.f}) { Obj p{t, x + side * 35, y, 20, 50, id}; l.objs.push_back(p); p.x = x; p.y = y + side * 35; std::swap(p.w, p.h); l.objs.push_back(p); }
                };
                float const near1 = 40 * s, near2 = near1 + 80;
                ring(x0 + near1, y0 + way * (near1 * steep + reach)); ring(x0 + near2, y0 + way * (near2 * steep - reach));
                // Spikes climb along under your way and kill everything that falls, soon enough for the mod to see it coming.
                float const under = 2 * open * s * steep + 30;
                l.objs.push_back({Type::Hazard, x0 + near1 + 60, y0 + way * (near1 * steep - under - 150), 120, 320, 8});
                for (int i = 0; i < 12; ++i) l.objs.push_back({Type::Hazard, x0 + near1 + 160 + 80 * i, y0 + way * ((near1 + 120 + 80 * i) * steep - under - 150), 80, 320, 8});
                Oracle o(l); int saved = 0, fine = 0;
                for (int window : {16, 24}) {
                    Tester k(l, window, st);
                    for (int at = 120 - open / 2 - window; at <= 120 + open; ++at) {
                        o.replay({}, at); if (o.w.dead()) continue; State q; grab(o.w, q);
                        auto lives = [&](int d) { return o.alone(q, at, d, true, d + 250) == d + 250 && o.w.g->m_player1->m_isDart; };
                        bool const now = lives(0); bool later = false; for (int d = 1; d <= window && !later && !now; ++d) later = lives(d);
                        if (!now && (!later || (o.alone(q, at, 0, true, 60) == 60 && o.w.g->m_player1->m_isDart))) continue; // Nathan: what's within 60 ticks counts
                        forget(); auto r = k.play({{at, true}}, l.ticks); k.inputs(r, 0, l.ticks); ++st.checks;
                        if (now) { ++fine; if (r.sent.empty() || r.sent[0].tick != at) k.fail("held for nothing", "press " + std::to_string(at) + " gets between them, sent " + (r.sent.empty() ? "never" : std::to_string(r.sent[0].tick)) + (r.died >= 0 ? ", crash on tick " + std::to_string(r.died) : "")); }
                        else if (r.died < 0) ++saved;
                        else k.fail("into the trap", "press " + std::to_string(at) + " sent " + (r.sent.empty() ? "never" : std::to_string(r.sent[0].tick)) + ", crash on tick " + std::to_string(r.died) + ", a later tick in the window gets between them");
                    }
                }
                ++st.checks; if (!fine || (!saved && !st.failed)) { ++st.failed; st.why.push_back(std::to_string(fine) + " fine, nothing to save: this tests nothing"); }
            });
    // The real spot, from the level: upside down, so letting go rises and a press dives between two rings.
    for (int window : {16, 24}) add("portal trap: Ashley Wave Trials at 79%, window " + std::to_string(window), [=](CaseResult& st) {
        Level l = begin("Ashley 79%", Mode::Wave, 1.6f, false, true); l.portalY = 240; l.y = 167.2f; l.ticks = 420;
        float const from = 533.2f;
        auto saw = [&](float x, float y) { l.objs.push_back({Type::Hazard, x - from, y, 44, 44, 1705, false, 0, false, false, 32.3f}); };
        for (auto [x, y] : {std::pair{645.f, 165.f}, {765, 285}, {885, 165}, {1005, 285}, {1109, 161}, {1215, 285}}) {
            saw(x, y);
            for (auto [dx, dy, rot] : {std::tuple{-30.f, 0.f, -180.f}, {30, 0, 0}, {0, 30, -90}, {0, -30, -270}}) l.objs.push_back({Type::CubePortal, x - from + dx, y + dy, 34, 86, 12, false, rot});
        }
        for (auto [x, y] : {std::pair{525.f, 375.f}, {645, 75}, {765, 375}, {885, 75}, {1005, 375}, {1109, 71}, {1215, 375}}) saw(x, y);
        Oracle o(l); float const step = xStep(1.6f); int fine = 0, saved = 0;
        // A press is right if you're still a wave past the second ring, with some let-go between.
        auto good = [&](int at) {
            for (int off = at + 8; off < at + 90; ++off) {
                State q; o.replay({{at, true}}, off); if (o.w.dead() || !o.w.g->m_player1->m_isDart) return false;
                grab(o.w, q); int const need = static_cast<int>((880 - from) / step) - off;
                if (o.alone(q, off, 0, false, need) == need && o.w.g->m_player1->m_isDart) return true;
            }
            return false;
        };
        Tester k(l, window, st);
        for (int at = static_cast<int>((612 - from) / step); at <= (662 - from) / step; ++at) {
            bool const now = good(at); int later = 0; for (int d = 1; d <= window && !later && !now; ++d) if (good(at + d)) later = d;
            if (!now && !later) continue;
            forget(); auto r = k.play({{at, true}}, at + window + 3); k.inputs(r, 0, l.ticks); ++st.checks;
            int const sent = r.sent.empty() ? -1 : r.sent[0].tick; std::string const what = "press " + std::to_string(at) + " (x " + std::format("{:.1f}", from + at * step) + ") sent " + std::to_string(sent);
            if (now) { ++fine; if (sent != at) k.fail("held for nothing", what + ", it gets between them as pressed"); }
            else if (sent >= 0 && good(sent)) ++saved;
            else k.fail("into the trap", what + ", " + std::to_string(at + later) + " gets between them");
        }
        ++st.checks; if (!fine || (!saved && !st.failed)) { ++st.failed; st.why.push_back(std::to_string(fine) + " fine, nothing to save: this tests nothing"); }
    });
    // Portals you're meant to take, also several of the same kind close together. Going in is getting through.
    for (auto [n, t, id] : {std::tuple{"cube", Type::CubePortal, 12}, {"ship", Type::ShipPortal, 13}, {"robot", Type::RobotPortal, 745}, {"ball", Type::BallPortal, 47}, {"ufo", Type::UfoPortal, 111}})
        for (std::string how : {"one", "two in a row, 100 apart", "two in a row, 200 apart", "three in a row, 150 apart", "two stacked"})
            for (float speed : {0.9f, 1.1f, 1.6f}) for (int mini = 0; mini < 2; ++mini)
            add(std::string("portal you're meant to take: ") + n + ", " + how + ", speed " + std::format("{}", speed) + (mini ? ", mini" : ""), [=](CaseResult& st) {
                Level l = begin("meant portal", Mode::Wave, speed, mini); l.ticks = 520;
                float const s = xStep(speed), steep = mini ? 2.f : 1.f; int const T = 60;
                l.y = 130 + T * s * steep; if (l.y > 370) l.y = 370;
                float const low = l.y - T * s * steep, x0 = T * s, ahead = 60 / steep, wall = x0 + ahead, mid = low + ahead * steep;
                // A wall with an opening; the portal stands right behind it.
                float const gap = 24 + 8 * s * steep;
                l.objs.push_back({Type::Hazard, wall, mid + gap + 150, 20, 300, 8}); l.objs.push_back({Type::Hazard, wall, mid - gap - 150, 20, 300, 8});
                auto portal = [&](float dx, float y) { l.objs.push_back({t, wall + 40 + dx, y, 34, 86, id}); };
                if (how == "two stacked") { portal(0, mid + 50); portal(0, mid - 50); }
                else for (int i = 0, many = how[0] == 'o' ? 1 : how[1] == 'h' ? 3 : 2; i < many; ++i) portal(i * (how.contains("100") ? 100.f : how.contains("200") ? 200.f : 150.f), mid);
                Oracle o(l); int saved = 0, fine = 0; Tester k(l, 16, st);
                for (int at = T - 30; at <= T + 20; ++at) {
                    o.replay({}, at); if (o.w.dead()) continue; State q; grab(o.w, q);
                    auto lives = [&](int d) { return o.alone(q, at, d, true, d + 300) == d + 300 && !o.w.g->m_player1->m_isDart; };
                    bool const now = lives(0); bool later = false; for (int d = 1; d <= 16 && !later && !now; ++d) later = lives(d);
                    if (!now && (!later || o.alone(q, at, 0, true, 60) == 60)) continue; // Nathan: what's within 60 ticks counts
                    forget(); auto r = k.play({{at, true}}, l.ticks); k.inputs(r, 0, l.ticks); ++st.checks;
                    std::string const what = "press " + std::to_string(at) + " sent " + (r.sent.empty() ? "never" : std::to_string(r.sent[0].tick)) + (r.died >= 0 ? ", crash on tick " + std::to_string(r.died) : "");
                    if (now) { ++fine; if (r.sent.empty() || r.sent[0].tick != at) k.fail("held for nothing", what + ", it goes into the portal as pressed"); }
                    else if (r.died < 0) ++saved;
                    else k.fail("not saved", what + ", a later tick in the window goes into the portal");
                }
                ++st.checks; if (!fine || (!saved && !st.failed)) { ++st.failed; st.why.push_back(std::to_string(fine) + " fine, nothing to save: this tests nothing"); }
            });
}
