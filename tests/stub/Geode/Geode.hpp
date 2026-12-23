#pragma once
// A stand-in for Geode and Geometry Dash 2.2091, big enough to compile the
// real src/main.cpp on Linux and play it offline. This file has the engine
// parts (cocos2d, Geode); gd.hpp has the game itself.
#include <algorithm>
#include <array>
#include <chrono>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <format>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace fmt {
    using std::format;
    template <class... A> using format_string = std::format_string<A...>;
}

// ---- cocos2d ---------------------------------------------------------------
struct CCPoint {
    float x = 0, y = 0;
    CCPoint() = default;
    CCPoint(float a, float b) : x(a), y(b) {}
    CCPoint operator+(CCPoint const& o) const { return {x + o.x, y + o.y}; }
    CCPoint operator-(CCPoint const& o) const { return {x - o.x, y - o.y}; }
    CCPoint operator*(float k) const { return {x * k, y * k}; }
    bool operator==(CCPoint const& o) const { return x == o.x && y == o.y; }
};
struct CCSize {
    float width = 0, height = 0;
    CCSize() = default;
    CCSize(float w, float h) : width(w), height(h) {}
};
struct CCRect {
    CCPoint origin; CCSize size;
    CCRect() = default;
    CCRect(float x, float y, float w, float h) : origin(x, y), size(w, h) {}
    float getMinX() const { return origin.x; }
    float getMaxX() const { return origin.x + size.width; }
    float getMidX() const { return origin.x + size.width / 2; }
    float getMinY() const { return origin.y; }
    float getMaxY() const { return origin.y + size.height; }
    float getMidY() const { return origin.y + size.height / 2; }
    // cocos counts touching edges as an overlap
    bool intersectsRect(CCRect const& o) const {
        return !(getMaxX() < o.getMinX() || o.getMaxX() < getMinX() || getMaxY() < o.getMinY() || o.getMaxY() < getMinY());
    }
};
struct ccColor3B { unsigned char r, g, b; };
struct ccColor4F { float r, g, b, a; };
inline float ccpDistance(CCPoint a, CCPoint b) { return std::hypot(a.x - b.x, a.y - b.y); }

struct CCObject {
    int refs = 1;
    virtual ~CCObject() = default;
    void retain() { ++refs; }
    void release() { if (--refs == 0) delete this; }
};
struct CCArray : CCObject {
    std::vector<CCObject*> v;
    static CCArray* create() { return new CCArray(); }
    unsigned count() const { return static_cast<unsigned>(v.size()); }
    CCObject* objectAtIndex(unsigned i) { return v[i]; }
    bool containsObject(CCObject* o) const { return std::find(v.begin(), v.end(), o) != v.end(); }
    void addObject(CCObject* o) { v.push_back(o); }
    void removeObject(CCObject* o, bool = true) { std::erase(v, o); }
    void removeAllObjects() { v.clear(); }
    void addObjectsFromArray(CCArray* o) { v.insert(v.end(), o->v.begin(), o->v.end()); }
};
// The game's collision logs: object id -> object.
struct CCDictionary : CCObject {
    std::map<long, CCObject*> v;
    unsigned count() const { return static_cast<unsigned>(v.size()); }
    CCObject* objectForKey(long k) const { auto i = v.find(k); return i == v.end() ? nullptr : i->second; }
    void setObject(CCObject* o, long k) { v[k] = o; }
    void removeAllObjects() { v.clear(); }
};
template <class T> struct CCArrayExt {
    std::vector<T> v;
    explicit CCArrayExt(CCArray* a) { if (a) for (auto* o : a->v) v.push_back(dynamic_cast<T>(o)); }
    auto begin() { return v.begin(); }
    auto end() { return v.end(); }
    size_t size() const { return v.size(); }
};
struct CCAction : CCObject {};
struct CCNode : CCObject {
    CCPoint m_pos; float m_rot = 0; int m_tag = 0; bool m_visible = true;
    CCPoint getPosition() const { return m_pos; }
    float getPositionX() const { return m_pos.x; }
    float getPositionY() const { return m_pos.y; }
    void setPosition(CCPoint p) { m_pos = p; }
    float getRotation() const { return m_rot; }
    void setRotation(float r) { m_rot = r; }
    void setVisible(bool v) { m_visible = v; }
    bool isVisible() const { return m_visible; }
    void setTag(int t) { m_tag = t; }
    void setAnchorPoint(CCPoint) {}
    void setScale(float) {}
    void setZOrder(int) {}
    void removeFromParent() {}
    void addChild(CCNode*, int = 0) {}
    CCNode* getChildByTag(int) { return nullptr; }
    void runAction(CCAction*) {}
};
struct CCLayer : CCNode { static CCLayer* create() { return new CCLayer(); } };
struct CCScene : CCNode {};
struct CCDrawNode : CCNode {
    static CCDrawNode* create() { return new CCDrawNode(); }
    void clear() {}
    void drawDot(CCPoint, float, ccColor4F) {}
};
struct CCLabelBMFont : CCNode {
    static CCLabelBMFont* create(char const*, char const*) { return new CCLabelBMFont(); }
    void setString(char const*) {}
    void setColor(ccColor3B) {}
};
struct CCDirector {
    static CCDirector* get() { static CCDirector d; return &d; }
    CCScene* getRunningScene() { return nullptr; }
    CCSize getWinSize() { return {569, 320}; }
};

// ---- the test harness ---------------------------------------------------------
struct PlayerObject;
struct GameObject;
struct PlayLayer;
namespace testgame {
    inline unsigned long long fakeNs = 0;    // the look-ahead's clock: physics steps and loads cost what they cost in GD
    inline unsigned long long physSteps = 0;
    inline unsigned long long stepNs = 1200, saveNs = 180, loadNs = 550;
    inline std::function<void(PlayerObject*, GameObject*)> kill; // play.cpp: told about every death
    inline PlayLayer* playLayer = nullptr;   // what PlayLayer::get() answers
    inline std::map<std::string, long long> settings;
    inline std::function<void(std::string const&)> log;
}

#include "../gd.hpp"

// ---- Geode -----------------------------------------------------------------
struct VersionStub { std::string toVString() const { return "offline"; } };
struct Mod {
    static Mod* get() { static Mod m; return &m; }
    template <class T> T getSettingValue(char const* k) { return static_cast<T>(testgame::settings[k]); }
    template <class T> void setSettingValue(char const* k, T v) { testgame::settings[k] = v; }
    VersionStub getVersion() { return {}; }
};
namespace geode {
    namespace prelude {}
    namespace log { template <class... A> void info(A&&...) {} template <class... A> void warn(A&&...) {} }
}
#define $modify(Name, Base) Name : public Base
