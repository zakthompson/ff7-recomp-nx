// download_queue.hpp: DownloadQueue.java: catalog mods installed one at a time, in the order they were added, on one
// worker thread, while the launcher stays usable. downloads/queue.txt holds the waiting and running items ("id\tupdate"
// lines), so a queue cut short carries on at the next start (the running download resumes from its .part);
// downloads/queue.paused keeps a paused queue paused across starts.
//
// Threading: every public method may be called from the main thread while the worker runs (one mutex). The worker never
// touches ModCatalog: whether a mod is installed, and the base name it installs under, are read when it is added
// (restore/add/retry, on the main thread; ModCatalog's contract). OnInstalled runs on the worker thread: it must hand
// ModCatalog::mark_installed (DownloadQueue.java:253) and the library refresh to the main thread. on_changed callbacks
// run on whichever thread made the change, never under the queue's lock.
#pragma once
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "catalog_mod.hpp"
#include "mod_catalog.hpp"
#include "mod_downloader.hpp"
#include "paths.hpp"

namespace ff7l {

class DownloadQueue {
public:
    enum class State { QUEUED, RUNNING, DONE, FAILED, CANCELLED };   // :28
    struct Item {
        std::string id;
        bool update = false;
        State state = State::QUEUED;
        std::string phase = "Waiting", error, file;
        long long have = 0, total = 0;
        long long size = 0;   // the catalog's size (size_kb * 1024), for percent() when the server sent none
    };
    using OnInstalled = std::function<void(const CatalogMod &, const std::string &file, bool was_update)>;
    using Installer = std::function<ModDownloader::Result(const std::string &id, const std::string &base,
                                                          const std::vector<std::string> &links, long long size,
                                                          Transfer &t)>;
    DownloadQueue(const Paths &p, ModCatalog &cat, ModDownloader &dl, OnInstalled done);   // binds dl.install
    DownloadQueue(const Paths &p, ModCatalog &cat, Installer install, OnInstalled done);   // the tests' fake
    ~DownloadQueue();   // shutdown()
    DownloadQueue(const DownloadQueue &) = delete;
    DownloadQueue &operator=(const DownloadQueue &) = delete;

    void restore();                                                      // :110-142
    // :169; resumes a paused queue. Returns how many went in: a mod already waiting or running is not added again (U2)
    int add(const std::vector<const CatalogMod *> &mods, bool update);
    void cancel(const std::string &id);                                  // :189
    void move(const std::string &id, int delta);                         // :195; only among QUEUED
    void retry(const std::string &id);                                   // :205
    void clear_finished();                                               // :210
    void pause();                                                        // :82
    void resume();                                                       // :93
    bool paused() const;
    // L7 fix round 1: a Play the fail-safe refused kept the network closed. Before restore: the queue is paused for
    // this start only (no queue.paused, so the next start carries on) and nothing resumes it (Continue, add and retry
    // queue but do not start the worker: every download would fail for want of a network).
    void hold_offline();
    std::vector<Item> snapshot() const;
    int percent() const;   // the running item's 0..100 (Item.percent, :40); -1 when none runs or its size is unknown
    static int percent(const Item &it);
    // id's item that waits or runs (queue.pending, DownloadQueue.java:150), or null
    static const Item *pending(const std::vector<Item> &items, const std::string &id);
    void on_changed(std::function<void()> cb);   // progress coalesced to one call per 100 ms; other changes at once
    void set_clock_for_tests(std::function<long long()> now_ms);   // the coalescer's clock
    // M4b-R5: the running download stops and keeps its .part (a pause that writes no queue.paused), an unpack is
    // cancelled, nothing else starts, and the worker is joined. on_changed is dropped first. Idempotent.
    void shutdown();

private:
    struct Entry {
        Item it;
        CatalogMod mod;           // a copy: the catalog's pointers do not outlive its next rebuild
        bool installed = false;   // catalog.installedOf(m) != null when added
        bool up_to_date = false;  // installed and no update available: DONE without a download (:234)
        std::string base;         // the library name it installs as (:236)
    };
    Paths p_;
    ModCatalog &cat_;
    ModDownloader files_;   // downloads/ housekeeping: sweep, discard, the .installing marker
    Installer install_;
    OnInstalled done_;
    mutable std::mutex m_;
    std::vector<std::shared_ptr<Entry>> items_;
    std::thread worker_;
    bool working_ = false;     // the worker is between its first next() and the next() that ends it
    bool paused_ = false;
    bool offline_ = false;     // hold_offline(): paused until the next start
    bool stopping_ = false;    // shutdown()
    Transfer *cur_ = nullptr;  // the running item's, while it installs
    std::mutex cb_m_;
    std::function<void()> cb_;
    std::function<long long()> clock_;
    long long last_fire_ = 0;
    bool fired_ = false;

    std::string queue_file() const;
    std::string paused_file() const;
    bool queue_locked(const CatalogMod &m, bool update);   // :175
    std::shared_ptr<Entry> pending_locked(const std::string &id) const;
    std::shared_ptr<Entry> find_locked(const std::string &id) const;
    std::shared_ptr<Entry> running_locked() const;
    int pending_count_locked() const;
    void start_worker_locked();      // :102
    void resume_locked();
    void save_locked();              // :283
    void finish_locked(Entry &e, State s, const std::string &error);   // :271
    void set_phase_locked(Item &it, const std::string &phase);
    std::shared_ptr<Entry> next(Transfer &t);   // :219; the item it returns runs with t (cur_)
    void work();                     // :228
    void changed(bool progress);     // :297, outside the lock
};

}  // namespace ff7l
