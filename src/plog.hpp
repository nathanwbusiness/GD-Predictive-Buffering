#pragma once
// v2.1.40: cheap logging. The game thread only formats the line and appends
// it to a memory buffer (one lock, no I/O); a background thread hands the
// lines to Geode's logger every 100 ms. Lines keep their order and their
// "PIB ..." text, so logs read the same as before. Costs are counted so the
// summary can show what logging took on the game thread and on the writer.
#include <Geode/Geode.hpp>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace plog {
    struct Line { bool warn; std::string text; };
    struct State {
        std::mutex m;
        std::condition_variable cv;
        std::vector<Line> pending;
        bool kick = false, started = false;
        // game thread (format + append), writer thread (Geode's logger)
        unsigned long long lines = 0, bytes = 0, gameNs = 0, writerNs = 0, writerLines = 0, flushes = 0;
        unsigned long long maxGameNs = 0, extraNs = 0, extraN = 0; // extraNs: look-ahead done only to write log lines
    };
    inline State& st() { static State* s = new State(); return *s; } // never destroyed: no exit-order problems

    inline void writer() {
        auto& s = st();
        std::vector<Line> mine;
        for (;;) {
            {
                std::unique_lock<std::mutex> lk(s.m);
                s.cv.wait_for(lk, std::chrono::milliseconds(100), [&] { return s.kick; });
                s.kick = false;
                mine.swap(s.pending);
            }
            if (mine.empty()) continue;
            auto t0 = std::chrono::steady_clock::now();
            for (auto& l : mine) {
                if (l.warn) geode::log::warn("{}", l.text); else geode::log::info("{}", l.text);
            }
            auto ns = static_cast<unsigned long long>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now() - t0).count());
            {
                std::lock_guard<std::mutex> lk(s.m);
                s.writerNs += ns; s.writerLines += mine.size(); ++s.flushes;
            }
            mine.clear();
        }
    }

    inline void push(bool warn, std::string&& text, bool urgent) {
#ifdef PIB_OFFLINE
        if (testgame::log) testgame::log(text);
        return;
#endif
        auto& s = st();
        std::lock_guard<std::mutex> lk(s.m);
        if (!s.started) { s.started = true; std::thread(writer).detach(); }
        s.bytes += text.size(); ++s.lines;
        s.pending.push_back({warn, std::move(text)});
        if (urgent || s.pending.size() > 256) { s.kick = true; s.cv.notify_one(); }
    }

    template <class... A>
    void emit(bool warn, bool urgent, fmt::format_string<A...> f, A&&... a) {
        auto t0 = std::chrono::steady_clock::now();
        push(warn, fmt::format(f, std::forward<A>(a)...), urgent);
        auto ns = static_cast<unsigned long long>(std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now() - t0).count());
        auto& s = st();
        std::lock_guard<std::mutex> lk(s.m);
        s.gameNs += ns; if (ns > s.maxGameNs) s.maxGameNs = ns;
    }
    template <class... A> void info(fmt::format_string<A...> f, A&&... a) { emit(false, false, f, std::forward<A>(a)...); }
    template <class... A> void warn(fmt::format_string<A...> f, A&&... a) { emit(true, false, f, std::forward<A>(a)...); }
    template <class... A> void urgent(fmt::format_string<A...> f, A&&... a) { emit(false, true, f, std::forward<A>(a)...); }

    // Counters since the last call, as one short text for the summary line.
    inline void addExtra(unsigned long long ns) { auto& s = st(); std::lock_guard<std::mutex> lk(s.m); s.extraNs += ns; ++s.extraN; }
    inline std::string takeStats() {
        auto& s = st();
        std::lock_guard<std::mutex> lk(s.m);
        std::string r = fmt::format("{} lines {} bytes; game thread {} us (avg {} ns/line, max {} ns); writer thread {} us in {} flushes ({} ns/line)",
            s.lines, s.bytes, s.gameNs / 1000, s.lines ? s.gameNs / s.lines : 0, s.maxGameNs, s.writerNs / 1000, s.flushes,
            s.writerLines ? s.writerNs / s.writerLines : 0);
        r += fmt::format("; extra look-ahead only for log lines {} us in {} lines", s.extraNs / 1000, s.extraN);
        s.extraNs = s.extraN = 0;
        s.lines = s.bytes = s.gameNs = s.writerNs = s.writerLines = s.flushes = s.maxGameNs = 0;
        return r;
    }
}
