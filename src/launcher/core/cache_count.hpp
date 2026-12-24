// cache_count.hpp: the mod cache's size, for Settings' row (fix E): at most one count (CacheRefresh::cache_bytes, on the pool)
// at a time, whatever the player does. A count goes on when its page is left, and the page shown next takes its result: the
// simpler way, since a stopped one would have to be waited for before the next could start. Its total is kept and shown at
// once until the cache changes. Pure state: the UI keeps one (app.cpp), on the main thread; only `stop` is read on the pool.
#pragma once
#include <atomic>

namespace ff7l {

struct CacheCount {
    int shown = 0;                    // pages that show the size: with none, no count starts
    bool running = false;
    long long bytes = -1;             // the last count's total; -1: none ("counting...")
    unsigned at = 0;                  // CacheRefresh::changes() when the last count started
    std::atomic<bool> stop{false};    // the running count ends at its next file, its total unused

    // A page is shown, or (again) its row pressed, with the cache at `now`: a total from before a change is dropped, and so is
    // a count that started before one. One that runs already is the count asked for.
    void ask(unsigned now, bool again) {
        if (running) { if (at != now) stop = true; }
        else if (again || at != now) bytes = -1;
    }
    // Play, a clear or a removed mod's delete begins: no count beside it, and no total from before it
    void drop() {
        bytes = -1;
        if (running) stop = true;
    }
    // True: the caller starts a count now. may: nothing that a count waits for runs.
    bool start(unsigned now, bool may) {
        if (running || shown <= 0 || bytes >= 0 || !may) return false;
        running = true;
        stop = false;
        at = now;
        return true;
    }
    void ended(long long n) {   // -1: stopped
        running = false;
        bytes = stop ? -1 : n;
    }
};

}  // namespace ff7l
