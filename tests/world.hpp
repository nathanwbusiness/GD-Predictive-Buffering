#pragma once
// Levels for the offline tests, the same level twice (with the mod's hooks and
// without), and an oracle that knows nothing about the mod: it plays the plain
// game and tries every click there is.
#include <Geode/Geode.hpp>
#include <condition_variable>
#include <mutex>
#include <random>
#include <thread>
#include "main.cpp"

#include <cstdio>
#include <sstream>

namespace test {
    using Type = GameObjectType;
    enum class Mode { Cube, Ship, Ball, Ufo, Wave, Robot, Spider, Swing };
    inline constexpr Mode kModes[] = {Mode::Cube, Mode::Ship, Mode::Ball, Mode::Ufo, Mode::Wave, Mode::Robot, Mode::Spider, Mode::Swing};
    inline char const* name(Mode m) { static char const* n[] = {"cube", "ship", "ball", "ufo", "wave", "robot", "spider", "swing"}; return n[static_cast<int>(m)]; }
    inline constexpr float kSpeeds[] = {0.7f, 0.9f, 1.1f, 1.3f, 1.6f};

    // ---- levels ------------------------------------------------------------------
    struct Obj {
        Type type; float x, y, w = 30, h = 30;
        int id = 0;
        bool multi = false;                   // can be used again
        float rot = 0; bool flipX = false, flipY = false;
        float radius = 0;
        bool uphill = true, ceiling = false, deadly = false;           // slopes
        bool free = false, noSnap = false;                             // mode portals
        int exit = -1; int group = 0, target = 0;                      // teleports: object number of the exit, or a group
        bool saveOffset = false, ignoreX = false, ignoreY = false;
        int gravityMode = 0; bool force = false; float forceV = 0; bool forceAdd = false;
        float redirect = 0, redirectMin = 0, redirectMax = 0;
    };
    struct Level {
        std::string name;
        std::vector<Obj> objs;
        Mode mode = Mode::Cube;
        bool mini = false, flip = false;
        float speed = 0.9f, x = 0, y = 105, floorY = 90;
        float portalY = 240;                  // flying modes start as if a portal stood here
        bool ground = true, free = false, dual = false, two = false, platformer = false;
        bool old = false;                     // made before 2.2: keeps two of the game's old bugs
        double yVel = 0;
        int ticks = 500;
        // Objects that move: number `obj` goes `dy` up in `over` ticks, slowly at first, once player 1 is at x.
        struct Move { size_t obj; float x, dy, over; };
        std::vector<Move> moves;
        // A teleport that picks one of several exits: nobody can know what a click there leads to.
        bool random() const {
            for (auto const& o : objs) if (o.target && std::count_if(objs.begin(), objs.end(), [&](Obj const& e) { return e.group == o.target; }) > 1) return true;
            return false;
        }
    };
    struct Click { int tick; bool down; int player = 0; };

    inline Obj spike(float x, float feet = 90, bool down = false) { return {Type::Hazard, x, down ? feet - 13 : feet + 13, 6, 12, 8}; }
    inline Obj block(float x, float y, float w = 30, float h = 30) { return {Type::Solid, x, y, w, h, 1}; }
    inline Obj portal(Type t, float x, float y) { return {t, x, y, 34, 86}; }

    inline bool isRing(Type t) {
        switch (t) {
            case Type::YellowJumpRing: case Type::PinkJumpRing: case Type::GravityRing: case Type::GreenRing: case Type::DropRing:
            case Type::RedJumpRing: case Type::CustomRing: case Type::SpiderOrb: return true;
            default: return false;
        }
    }

    // ---- the game with the mod in it ------------------------------------------------
    // Geode hooks a game function for every caller. Here each virtual goes to
    // the mod's version of it; if the mod has none, that name is the game's.
    #define MOD_LAYER static_cast<PIBGameLayer*>(static_cast<GJBaseGameLayer*>(this))->PIBGameLayer
    #define MOD_PLAY static_cast<PIBPlayLayer*>(static_cast<PlayLayer*>(this))->PIBPlayLayer
    struct ModdedLayer : PlayLayer {
        void handleButton(bool a, int b, bool c) override { MOD_LAYER::handleButton(a, b, c); }
        void processCommands(float a, bool b, bool c) override { MOD_LAYER::processCommands(a, b, c); }
        void collisionCheckObjects(PlayerObject* a, std::vector<GameObject*>* b, int c, float d) override { MOD_LAYER::collisionCheckObjects(a, b, c, d); }
        int checkCollisions(PlayerObject* a, float b, bool c) override { return MOD_LAYER::checkCollisions(a, b, c); }
        void toggleGroupTriggered(int a, bool b, std::vector<int> const& c, int d, int e) override { MOD_LAYER::toggleGroupTriggered(a, b, c, d, e); }
        void spawnGroup(int a, bool b, double c, std::vector<int> const& d, int e, int f) override { MOD_LAYER::spawnGroup(a, b, c, d, e, f); }
        void playerTouchedTrigger(PlayerObject* a, EffectGameObject* b) override { MOD_LAYER::playerTouchedTrigger(a, b); }
        void playerTouchedRing(PlayerObject* a, RingObject* b) override { MOD_LAYER::playerTouchedRing(a, b); }
        bool canBeActivatedByPlayer(PlayerObject* a, EffectGameObject* b) override { return MOD_LAYER::canBeActivatedByPlayer(a, b); }
        void teleportPlayer(TeleportPortalObject* a, PlayerObject* b) override { MOD_LAYER::teleportPlayer(a, b); }
        void gameEventTriggered(GJGameEvent a, int b, int c) override { MOD_LAYER::gameEventTriggered(a, b, c); }
        void lightningFlash(CCPoint a, CCPoint b, ccColor3B c, float d, float e, int f, bool g, float h) override { MOD_LAYER::lightningFlash(a, b, c, d, e, f, g, h); }
        void destroyObject(GameObject* a) override { MOD_LAYER::destroyObject(a); }
        void collectedObject(EffectGameObject* a) override { MOD_LAYER::collectedObject(a); }
        void flipGravity(PlayerObject* a, bool b, bool c) override { MOD_LAYER::flipGravity(a, b, c); }
        void toggleFlipped(bool a, bool b) override { MOD_LAYER::toggleFlipped(a, b); }
        void playerWillSwitchMode(PlayerObject* a, GameObject* b) override { MOD_LAYER::playerWillSwitchMode(a, b); }
        void updateDualGround(PlayerObject* a, int b, bool c, float d) override { MOD_LAYER::updateDualGround(a, b, c, d); }
        void toggleDualMode(GameObject* a, bool b, PlayerObject* c, bool d) override { MOD_LAYER::toggleDualMode(a, b, c, d); }
        void bumpPlayer(PlayerObject* a, EffectGameObject* b) override { MOD_LAYER::bumpPlayer(a, b); }
        void playExitDualEffect(PlayerObject* a) override { MOD_LAYER::playExitDualEffect(a); }
        void animateInDualGroundNew(GameObject* a, float b, bool c) override { MOD_LAYER::animateInDualGroundNew(a, b, c); }
        void destroyPlayer(PlayerObject* a, GameObject* b) override { MOD_PLAY::destroyPlayer(a, b); }
        void resetLevel() override { MOD_PLAY::resetLevel(); }
        void onQuit() override { MOD_PLAY::onQuit(); }
        void toggleGlitter(bool a) override { MOD_PLAY::toggleGlitter(a); }
        void playGravityEffect(bool a) override { MOD_PLAY::playGravityEffect(a); }
    };
    #undef MOD_LAYER
    #undef MOD_PLAY
    template <class B> struct ModdedObj : B {
        auto* mod() { return static_cast<PIBEnhancedObject*>(static_cast<EnhancedGameObject*>(this)); }
        void activatedByPlayer(PlayerObject* p) override { mod()->PIBEnhancedObject::activatedByPlayer(p); }
        bool hasBeenActivatedByPlayer(PlayerObject* p) override { return mod()->PIBEnhancedObject::hasBeenActivatedByPlayer(p); }
        void powerOnObject(int s) override {
            if constexpr (std::is_base_of_v<RingObject, B>) static_cast<PIBRing*>(static_cast<RingObject*>(this))->PIBRing::powerOnObject(s);
            else mod()->PIBEnhancedObject::powerOnObject(s);
        }
        void powerOffObject() override { mod()->PIBEnhancedObject::powerOffObject(); }
    };
    template <class B> struct ModdedRing : ModdedObj<B> {
        void spawnCircle() override { static_cast<PIBRing*>(static_cast<RingObject*>(this))->PIBRing::spawnCircle(); }
    };

    struct World {
        PlayLayer* g = nullptr;
        std::vector<std::unique_ptr<GameObject>> objs;  // in the level's order
        std::vector<EnhancedGameObject*> special;       // those with a memory
        std::unique_ptr<LevelSettingsStub> settings = std::make_unique<LevelSettingsStub>();
        Level const* level;
        bool modded;

        static void start(PlayerObject* p, Level const& l) {
            p->setPosition({l.x, l.y});
            p->m_isPlatformer = l.platformer;
            p->updateTimeMod(l.speed, true);
            switch (l.mode) {
                case Mode::Ship: p->toggleFlyMode(true, true); break;
                case Mode::Ball: p->toggleRollMode(true, true); break;
                case Mode::Ufo: p->toggleBirdMode(true, true); break;
                case Mode::Wave: p->toggleDartMode(true, true); break;
                case Mode::Robot: p->toggleRobotMode(true, true); break;
                case Mode::Spider: p->toggleSpiderMode(true, true); break;
                case Mode::Swing: p->toggleSwingMode(true, true); break;
                default: break;
            }
            p->togglePlayerScale(l.mini, true);
            p->flipGravity(l.flip, true);
            p->m_yVelocity = l.yVel; p->m_isOnGround = p->m_touchingGround = l.ground;
            p->m_totalTime = 5; p->m_lastFlipTime = p->m_gameModeChangedTime = 0;
            p->m_lastPosition = p->m_lastPlayerPos = p->m_pos;
            p->m_fixGravityBug = !l.old;
        }
        World(Level const& l, bool mod) : level(&l), modded(mod) {
            g = mod ? static_cast<PlayLayer*>(new ModdedLayer()) : new PlayLayer();
            auto make = [&]<class B>(std::type_identity<B>) -> GameObject* {
                if constexpr (std::is_base_of_v<RingObject, B>) return mod ? static_cast<B*>(new ModdedRing<B>()) : new B();
                else return mod ? static_cast<B*>(new ModdedObj<B>()) : new B();
            };
            int id = 10;
            for (auto const& o : l.objs) {
                GameObject* q;
                switch (o.type) {
                    case Type::Solid: case Type::Hazard: case Type::Breakable: case Type::Slope: case Type::Decoration: case Type::Special: q = new GameObject(); break;
                    case Type::DashRing: case Type::GravityDashRing: q = make(std::type_identity<DashRingObject>{}); break;
                    case Type::TeleportPortal: case Type::TeleportOrb: q = make(std::type_identity<TeleportPortalObject>{}); break;
                    default: q = isRing(o.type) ? make(std::type_identity<RingObject>{}) : make(std::type_identity<EffectGameObject>{}); break;
                }
                q->m_objectType = o.type; q->m_objectID = o.id; q->m_uniqueID = ++id;
                q->m_pos = q->m_startPosition = {o.x, o.y}; q->m_box = {o.w, o.h}; q->m_rot = o.rot;
                q->m_flipX = o.flipX; q->m_flipY = o.flipY; q->m_objectRadius = o.radius;
                q->m_slopeUphill = o.uphill; q->m_slopeCeiling = o.ceiling; q->m_slopeIsHazard = o.deadly;
                q->updateIsOriented();
                if (auto* e = dynamic_cast<EffectGameObject*>(q)) {
                    e->m_isMultiActivate = o.multi; e->m_isMultiTriggered = o.multi; e->m_isTouchTriggered = o.type == Type::Modifier;
                    e->m_cameraIsFreeMode = o.free; e->m_cameraDisableGridSnap = o.noSnap; e->m_targetGroupID = o.target;
                    special.push_back(e);
                }
                if (auto* t = dynamic_cast<TeleportPortalObject*>(q)) {
                    t->m_saveOffset = o.saveOffset; t->m_ignoreX = o.ignoreX; t->m_ignoreY = o.ignoreY; t->m_gravityMode = o.gravityMode;
                    t->m_staticForceEnabled = o.force; t->m_staticForce = o.forceV; t->m_staticForceAdditive = o.forceAdd;
                    t->m_redirectForceEnabled = o.redirect > 0; t->m_redirectForceMod = o.redirect; t->m_redirectForceMin = o.redirectMin; t->m_redirectForceMax = o.redirectMax;
                }
                if (o.group) g->getGroup(o.group)->addObject(q);
                g->m_widest = std::max(g->m_widest, q->getObjectRect().size.width);
                objs.emplace_back(q);
            }
            for (size_t i = 0; i < l.objs.size(); ++i)
                if (l.objs[i].exit >= 0) static_cast<TeleportPortalObject*>(objs[i].get())->m_orangePortal = static_cast<TeleportPortalObject*>(objs[l.objs[i].exit].get());
            for (auto& o : objs) g->m_boxes.push_back(o.get());
            std::stable_sort(g->m_boxes.begin(), g->m_boxes.end(), [](auto* a, auto* b) { return a->m_pos.x < b->m_pos.x; });
            g->m_objects = new CCArray; for (auto* o : g->m_boxes) g->m_objects->addObject(o);
            settings->m_twoPlayerMode = l.two; settings->m_fixRadiusCollision = !l.old; g->m_levelSettings = settings.get();
            g->m_player1 = mod ? new PIBPlayer() : new PlayerObject();
            g->m_player2 = mod ? new PIBPlayer() : new PlayerObject();
            for (auto* p : {g->m_player1, g->m_player2}) p->m_gameLayer = g;
            g->m_player1->m_uniqueID = 1; g->m_player2->m_uniqueID = 2;
            g->m_isPlatformer = l.platformer;
            begin();
            g->m_onReset = [this] { begin(); };
        }
        World(World const&) = delete;
        ~World() {
            delete g->m_player1; delete g->m_player2; delete g->m_objects;
            for (auto& [i, a] : g->m_groupObjects) delete a;
            delete g;
        }
        // The start of an attempt.
        void begin() {
            Level const& l = *level;
            g->m_gameState = GJGameState{}; g->m_dice = 1; g->m_triggeredIDs.clear(); g->m_coins.clear();
            for (auto* p : {g->m_player1, g->m_player2}) {
                static_cast<PlayerData&>(*p) = PlayerData{}; p->m_isDead = false; p->m_maybeIsColliding = false; p->m_rot = 0;
                p->m_touchingRings->removeAllObjects(); p->clearLogs();
                start(p, l);
            }
            moving.assign(l.moves.size(), 0); for (auto const& m : l.moves) objs[m.obj]->m_pos.y = l.objs[m.obj].y;
            for (auto& o : objs) { o->m_isDisabled = o->m_isDisabled2 = false; if (auto* e = dynamic_cast<EnhancedGameObject*>(o.get())) e->m_activated = e->m_activatedByPlayer1 = e->m_activatedByPlayer2 = false; }
            auto& s = g->m_gameState;
            s.m_isFreeMode = l.free;
            auto* p = g->m_player1;
            float h = p->flying() ? 300.f : p->m_isBall ? 240.f : 270.f;
            s.m_lastModeHeight = h; s.m_portalY = l.portalY;
            s.m_flyCameraTargetY = std::max(90.f, std::floor((l.portalY - h / 2) / 30) * 30) + h / 2;
            s.m_flyGroundActive = p->flying() || p->m_isBall || p->m_isSpider;
            if (l.dual) g->toggleDualMode(nullptr, true, p, true);
            g->m_fx.clear();
        }
        std::vector<int> moving; // how long each move has been going on
        void moveObjects() {
            for (size_t i = 0; i < moving.size(); ++i) {
                auto const& m = level->moves[i];
                if (!moving[i] && g->m_player1->m_pos.x < m.x) continue;
                float const part = std::min(1.f, static_cast<float>(++moving[i]) / m.over);
                objs[m.obj]->m_pos.y = level->objs[m.obj].y + m.dy * part * part;
            }
        }
        PlayerObject* player(int i) { return i ? g->m_player2 : g->m_player1; }
        bool dead() { return g->m_player1->m_isDead || (g->m_gameState.m_isDualMode && g->m_player2->m_isDead); }
        void tick(std::vector<Click> const& clicks = {}) {
            for (auto const& c : clicks) g->m_queuedButtons.push_back({1, c.down, c.player == 1, 0, 0});
            GameManager::get()->m_playLayer = g; testgame::playLayer = g;
            g->gameTick(0.25f, true);
            moveObjects();
        }
    };

    // ---- are two worlds in the same state? ----------------------------------------------
    inline std::string show(double v) { char b[40]; std::snprintf(b, sizeof b, "%.4f", v); return b; }
    inline std::string show(GameObject* o) { return o ? "#" + std::to_string(o->m_uniqueID) : "none"; }
    inline std::string show(CCPoint p) { return show(p.x) + "," + show(p.y); }
    inline std::string show(std::unordered_set<int> const& s) { std::string r = "{"; for (int i : std::set<int>(s.begin(), s.end())) r += std::to_string(i) + " "; return r + "}"; }
    inline bool same(GameObject* a, GameObject* b) { return (a ? a->m_uniqueID : 0) == (b ? b->m_uniqueID : 0); }
    inline bool same(DashRingObject* a, DashRingObject* b) { return same(static_cast<GameObject*>(a), static_cast<GameObject*>(b)); }
    template <class T> bool same(T const& a, T const& b) { return a == b; }

    // What differs, or nothing. `a` is the game with the mod.
    inline std::string difference(World& a, World& b) {
        for (int i = 0; i < 2; ++i) {
            auto *p = a.player(i), *q = b.player(i);
            std::string who = i ? "player 2 " : "player ";
            if (!(p->m_pos == q->m_pos)) return who + "position " + show(p->m_pos) + " instead of " + show(q->m_pos);
            if (p->m_isDead != q->m_isDead) return who + (p->m_isDead ? "dead" : "alive");
            #define GD_CMP(type, name, start) if (!same(p->name, q->name)) return who + #name + " " + show(p->name) + " instead of " + show(q->name);
            GD_PLAYER_FIELDS(GD_CMP)
            #undef GD_CMP
            if (p->m_jumps != q->m_jumps) return who + "jump count";
            if (p->m_rot != q->m_rot) return who + "rotation";
            if (p->m_holdingButtons[1] != q->m_holdingButtons[1]) return who + "holding";
            if (p->m_maybeIsColliding != q->m_maybeIsColliding) return who + "m_maybeIsColliding";
            if (p->m_touchingRings->count() != q->m_touchingRings->count()) return who + "touching orbs";
            if (p->m_collisionLogTop->count() != q->m_collisionLogTop->count() || p->m_collisionLogBottom->count() != q->m_collisionLogBottom->count()) return who + "collision log";
        }
        auto &s = a.g->m_gameState, &t = b.g->m_gameState;
        #define GD_CMP(f) if (!same(s.f, t.f)) return std::string("layer ") + #f;
        GD_CMP(m_isDualMode) GD_CMP(m_isFreeMode) GD_CMP(m_disableCameraGridSnap) GD_CMP(m_flyGroundActive) GD_CMP(m_isFlipped) GD_CMP(m_unlinkDualGravity)
        GD_CMP(m_cameraZoom) GD_CMP(m_lastModeHeight) GD_CMP(m_portalY) GD_CMP(m_flyCameraTargetY) GD_CMP(m_cameraOffset) GD_CMP(m_commandIndex)
        GD_CMP(m_lastActivatedPortal1) GD_CMP(m_lastActivatedPortal2) GD_CMP(m_timeModRelated) GD_CMP(m_timeModRelated2) GD_CMP(m_activatedObjectIDs)
        GD_CMP(m_dualRelated) GD_CMP(m_teleportCameraEaseTimer)
        #undef GD_CMP
        if (a.g->m_triggeredIDs != b.g->m_triggeredIDs) return "touch triggers used";
        if (a.g->m_coins.size() != b.g->m_coins.size()) return "coins taken";
        for (size_t i = 0; i < a.objs.size(); ++i) {
            auto *o = a.objs[i].get(), *q = b.objs[i].get();
            std::string what = "object " + std::to_string(i) + " (type " + std::to_string(static_cast<int>(o->m_objectType)) + ") ";
            if (o->m_isDisabled != q->m_isDisabled) return what + (o->m_isDisabled ? "gone" : "still there");
            if (o->m_shines != q->m_shines) return what + "flashed " + std::to_string(o->m_shines) + " times instead of " + std::to_string(q->m_shines);
            if (!(o->m_pos == q->m_pos)) return what + "moved";
        }
        for (size_t i = 0; i < a.special.size(); ++i) {
            auto *o = a.special[i], *q = b.special[i];
            if (o->m_activated != q->m_activated || o->m_activatedByPlayer1 != q->m_activatedByPlayer1 || o->m_activatedByPlayer2 != q->m_activatedByPlayer2) return "object used, type " + std::to_string(static_cast<int>(o->m_objectType));
            if (o->m_poweredOn != q->m_poweredOn) return "orb lit up";
        }
        if (a.g->m_fx != b.g->m_fx) {
            for (auto& [k, n] : a.g->m_fx) if (b.g->m_fx[k] != n) return "\"" + k + "\" happened " + std::to_string(n) + " times instead of " + std::to_string(b.g->m_fx[k]);
            return "an effect is missing";
        }
        return "";
    }

    // ---- the oracle ------------------------------------------------------------------------
    // Plays the plain game from a given moment and answers: can anyone still get
    // out of this, with any clicks at all?
    struct State {
        PlayerData d; CCPoint pos; float rot; bool dead, held; std::vector<CCObject*> touching;
        GJGameState gs; std::set<std::pair<int, int>> triggered; std::vector<unsigned char> objs;
    };
    inline void grab(World& w, State& s) {
        auto* p = w.g->m_player1;
        s.d = *p; s.pos = p->m_pos; s.rot = p->m_rot; s.dead = p->m_isDead; s.held = p->m_holdingButtons[1]; s.touching = p->m_touchingRings->v;
        s.gs = w.g->m_gameState; s.triggered = w.g->m_triggeredIDs;
        s.objs.clear();
        for (auto* e : w.special) s.objs.push_back(e->m_isDisabled | e->m_activated << 1 | e->m_activatedByPlayer1 << 2);
        for (auto& o : w.objs) if (o->m_objectType == Type::Breakable) s.objs.push_back(o->m_isDisabled);
    }
    inline void put(World& w, State const& s) {
        auto* p = w.g->m_player1;
        static_cast<PlayerData&>(*p) = s.d; p->m_pos = s.pos; p->m_rot = s.rot; p->m_isDead = s.dead; p->m_holdingButtons[1] = s.held; p->m_touchingRings->v = s.touching;
        w.g->m_gameState = s.gs; w.g->m_triggeredIDs = s.triggered;
        size_t i = 0;
        for (auto* e : w.special) { auto b = s.objs[i++]; e->m_isDisabled = e->m_isDisabled2 = b & 1; e->m_activated = b & 2; e->m_activatedByPlayer1 = b & 4; }
        for (auto& o : w.objs) if (o->m_objectType == Type::Breakable) o->m_isDisabled = o->m_isDisabled2 = s.objs[i++];
    }
    // Tight: only with a click on one exact tick (1/240 s), or with clicks less than 4 ticks
    // apart. The rules say "can still be saved", but a person can't do that, so either
    // answer is accepted.
    enum class Can { No, Tight, Yes, Unsure };
    struct Oracle {
        World w;
        int nodes = 0, cap;
        std::unordered_set<uint64_t> seen;
        int best = 0; // the last tick anyone could reach
        // "Safe" lasts well past the mod's look-ahead, "doomed" ends well inside it. In between: no verdict.
        static constexpr int kSafe = 150, kDoomed = 100;

        bool turns = false; // turned objects: how the player is turned decides what they touch
        explicit Oracle(Level const& l, int cap = 40000) : w(l, false), cap(cap) { for (auto& o : w.objs) turns |= o->m_shouldUseOuterOb; }

        uint64_t key(int t) {
            auto* p = w.g->m_player1; auto& g = w.g->m_gameState;
            uint64_t h = 1469598103934665603ull;
            auto mix = [&](auto v) { uint64_t b = 0; std::memcpy(&b, &v, sizeof v); h = (h ^ b) * 1099511628211ull; h ^= h >> 29; };
            auto recent = [&](double when, double span) { double d = p->m_totalTime - when; return when > 0 && d < span ? std::round(d * 240) : -1.0; };
            mix(t); mix(p->m_pos.x); mix(p->m_pos.y); mix(p->m_yVelocity); mix(p->m_playerSpeed); mix(p->m_vehicleSize);
            unsigned f = 0; for (bool b : {p->m_isShip, p->m_isBird, p->m_isBall, p->m_isDart, p->m_isRobot, p->m_isSpider, p->m_isSwing, p->m_isUpsideDown, p->m_isOnGround,
                p->m_isRising, p->m_jumpBuffered, p->m_stateRingJump, p->m_stateJumpBuffered, p->m_statePreJump, p->m_touchedRing, p->m_touchedPad, p->m_isDashing, p->m_isAccelerating,
                p->m_isOnSlope, p->m_wasTeleported, p->m_isOutOfBounds, g.m_isFreeMode, g.m_isDualMode, p->m_holdingButtons[1], p->m_touchingGround}) f = f * 2 + b;
            mix(f); mix(p->m_dashY); if (p->m_isRobot) mix(p->m_accelerationOrSpeed);
            if (turns) { mix(std::round(p->m_rot * 4)); mix(p->m_rotationSpeed); }
            mix(recent(p->m_lastFlipTime, 0.2)); mix(recent(p->m_gameModeChangedTime, 0.2)); mix(recent(p->m_lastSpiderFlipTime, 0.04));
            if (p->m_isOnSlope) { mix(p->m_slopeVelocity); mix(recent(p->m_slopeStartTime, 0.1)); }
            mix(g.m_lastModeHeight); mix(g.m_flyCameraTargetY); mix(g.m_timeModRelated);
            for (auto* o : p->m_touchingRings->v) mix(static_cast<GameObject*>(o)->m_uniqueID);
            int used = 0; for (int i : p->m_usedRings) used += i * 7919; mix(used);
            for (auto* e : w.special) mix(static_cast<char>(e->m_isDisabled | e->m_activated << 1));
            for (auto& [k, v] : g.m_activatedObjectIDs) mix(k.first);
            mix(static_cast<int>(w.g->m_triggeredIDs.size()));
            return h;
        }
        // From the start of the level, with these button changes, up to (not including) tick t.
        void replay(std::vector<Click> const& clicks, int t) {
            w.begin(); w.g->m_player1->m_holdingButtons[1] = false;
            size_t k = 0;
            for (int i = 0; i < t && !w.dead(); ++i) {
                std::vector<Click> now; while (k < clicks.size() && clicks[k].tick == i) now.push_back(clicks[k++]);
                w.tick(now);
            }
        }
        // Tries leaving the button alone first, then changing it as late as possible. True: alive at `end`.
        // With `grid`, only every other tick may have a change, at least `gap` after the one
        // before: if both halves have a way out, it doesn't hang on one exact tick.
        int grid = -1, gap = 4;
        std::vector<Click> route; // the clicks of the last way out found, last one first
        std::string way() const { std::string r; for (size_t i = route.size(); i-- > 0;) r += (r.empty() ? "" : " ") + std::string(route[i].down ? "press " : "release ") + std::to_string(route[i].tick); return r.empty() ? "no more clicks" : r; }
        bool intoDual = false; // some path went through a dual portal: a second player, not followed here
        bool search(int t, int end, int last) {
            best = std::max(best, t);
            if (t >= end) { route.clear(); return true; }
            if (nodes >= cap) return false;
            if (w.g->m_gameState.m_isDualMode) { intoDual = true; return false; }
            if (!seen.insert(key(t) + (grid < 0 ? 0 : std::min(t - last, gap))).second) return false;
            State s; grab(w, s);
            for (int change = 0; change < (grid < 0 || ((t & 1) == grid && t - last >= gap) ? 2 : 1); ++change) {
                if (change) put(w, s);
                ++nodes;
                bool held = w.g->m_player1->m_holdingButtons[1];
                w.tick(change ? std::vector<Click>{{t, !held}} : std::vector<Click>{});
                if (!w.dead() && search(t + 1, end, change ? t : last)) { if (change) route.push_back({t, !held}); return true; }
                if (nodes >= cap) return false;
            }
            return false;
        }
        // The world stands at tick t. The button changes to `down` d ticks later: can that still be survived?
        Can savable(State const& at, int t, int d, bool down) {
            put(w, at);
            for (int i = 0; i < d; ++i) { w.tick(); if (w.dead()) return Can::No; }
            w.tick({{t + d, down}});
            if (w.dead()) return Can::No;
            State after; grab(w, after);
            intoDual = false;
            int ways = 0;
            for (grid = 0; grid < 2; ++grid) {
                put(w, after); seen.clear(); nodes = 0; best = t + d;
                ways += search(t + d + 1, t + d + kSafe, t + d);
            }
            grid = -1;
            if (ways == 2) return Can::Yes;
            if (ways == 1) return Can::Tight;
            put(w, after); seen.clear(); nodes = 0; best = t + d;
            if (search(t + d + 1, t + d + kSafe, t + d)) return Can::Tight;
            if (nodes >= cap || intoDual) return Can::Unsure;
            return best - (t + d) < kDoomed ? Can::No : Can::Unsure;
        }
        // The same, but every click and every let-go after this change lasts at least 8 ticks. In wave
        // only that counts as a fix (Nathan's interview, Dec 23: questions 3 and 3b).
        static constexpr int kFixGap = 8;
        Can fixable(State const& at, int t, int d, bool down) {
            gap = kFixGap; Can c = savable(at, t, d, down); gap = 4; return c;
        }
        // A press that is still held when it runs into an orb fires it there. Nathan died from
        // clicks that could only be saved by letting go just before the orb (green orb, v2.1.29),
        // so such a press counts as fired, and only clicks after that can save it. That goes
        // against "a click you can be saved from goes at once", so where only letting go
        // before the orb saves you, either answer is accepted.
        Can press(State const& at, int t, int d) {
            Can c = savable(at, t, d, true);
            if (c != Can::Yes) return c;
            put(w, at);
            for (int i = 0; i < d; ++i) w.tick();
            w.tick({{t + d, true}});
            if (w.g->m_player1->m_ringJumpedSincePress) return c;
            int fire = t + d + 1, end = t + d + kSafe;
            for (; fire < end && !w.dead() && !w.g->m_player1->m_ringJumpedSincePress; ++fire) w.tick();
            if (!w.g->m_player1->m_ringJumpedSincePress) return c;
            if (w.dead()) return Can::Tight;
            State after; grab(w, after);
            for (grid = 0; grid < 2; ++grid) {
                put(w, after); seen.clear(); nodes = 0;
                if (!search(fire, end, t + d)) { c = Can::Tight; break; }
            }
            grid = -1;
            return c;
        }
        // Ticks survived (up to n) if the button changes d ticks from now and then never again; the path goes to `out`.
        int alone(State const& at, int t, int d, bool down, int n, std::vector<CCPoint>* out = nullptr, int releaseAfter = -1) {
            put(w, at);
            for (int i = 0; i < n; ++i) {
                std::vector<Click> c;
                if (i == d) c.push_back({t + i, down});
                if (releaseAfter >= 0 && i == d + releaseAfter) c.push_back({t + i, !down});
                w.tick(c);
                if (out) out->push_back(w.g->m_player1->m_pos);
                if (w.dead()) return i;
            }
            return n;
        }
    };
}
