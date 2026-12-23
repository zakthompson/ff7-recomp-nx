// DownloadQueue (DownloadQueue.java) with a fake installer through the Installer constructor: no network.
#include "check.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <map>
#include <mutex>
#include <thread>

#include "busy.hpp"
#include "cancel.hpp"
#include "download_queue.hpp"
#include "fsutil.hpp"
#include "log.hpp"
#include "mod_catalog.hpp"
#include "play.hpp"

// the Mac's rename replaces, as ff7_rename_replace wants (tools/test_launcher.sh: -DFF7_RENAME_IMPL)
extern "C" int ff7l_test_rename(const char *a, const char *b) { return rename(a, b); }

using namespace ff7l;
using State = DownloadQueue::State;

namespace ff7l {
std::ostream &operator<<(std::ostream &o, DownloadQueue::State s) {   // CHECK_EQ's message
    static const char *n[] = {"QUEUED", "RUNNING", "DONE", "FAILED", "CANCELLED"};
    const int i = (int)s;
    return o << (i >= 0 && i < 5 ? n[i] : "(none)");
}
}  // namespace ff7l

namespace {

using Clock = std::chrono::steady_clock;

template <class F>
bool wait_until(F pred, int ms = 3000) {
    const auto end = Clock::now() + std::chrono::milliseconds(ms);
    while (Clock::now() < end) {
        if (pred()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return pred();
}

struct Gate {
    std::mutex m;
    std::condition_variable cv;
    bool open = false;
    void set(bool o) { { std::lock_guard<std::mutex> l(m); open = o; } cv.notify_all(); }
    // waits until open, or until the transfer is stopped; true when opened
    bool wait(Transfer &t) {
        std::unique_lock<std::mutex> l(m);
        while (!open && !t.cancel) cv.wait_for(l, std::chrono::milliseconds(2));
        return open;
    }
};

struct Call { std::string id, base; long long size; };

// The fake: records each call, blocks on the gate (when `block`), and answers as install() would.
struct Fake {
    std::mutex m;
    std::vector<Call> calls;
    std::atomic<int> active{0};
    Gate gate;
    bool block = false;
    std::map<std::string, std::string> fail;   // id -> error, once
    DownloadQueue::Installer fn() {
        return [this](const std::string &id, const std::string &base, const std::vector<std::string> &,
                      long long size, Transfer &t) {
            active++;
            { std::lock_guard<std::mutex> l(m); calls.push_back({id, base, size}); }
            ModDownloader::Result r;
            if (block && !gate.wait(t)) {
                r.error = t.pausing ? ModDownloader::PAUSED : ModDownloader::CANCELLED;
                active--;
                return r;
            }
            std::string f;
            { std::lock_guard<std::mutex> l(m); auto it = fail.find(id); if (it != fail.end()) { f = it->second; fail.erase(it); } }
            if (!f.empty()) r.error = f;
            else r.file = base + ".iro";
            active--;
            return r;
        };
    }
    std::vector<std::string> ids() {
        std::lock_guard<std::mutex> l(m);
        std::vector<std::string> v;
        for (auto &c : calls) v.push_back(c.id);
        return v;
    }
};

CatalogMod mod(const std::string &id, const std::string &name, long long kb = 0) {
    CatalogMod m;
    m.id = id;
    m.name = name;
    m.size_kb = kb;
    m.links = {"iros://Url/https$x.org/" + id + ".iro"};
    m.version = 1;
    m.version_text = "1";
    return m;
}

struct World {
    ff7l_test::TempDir d;
    Paths p{d.path()};
    ModCatalog cat{p, nullptr};
    Fake fake;
    std::mutex im;
    std::vector<std::string> installed;   // "id file was_update"
    World(std::vector<CatalogMod> mods = {mod("a", "Mod A"), mod("b", "Mod B"), mod("c", "Mod C")}) { cat.mods = std::move(mods); }
    std::unique_ptr<DownloadQueue> queue() {
        return std::make_unique<DownloadQueue>(p, cat, fake.fn(), [this](const CatalogMod &m, const std::string &f, bool up) {
            std::lock_guard<std::mutex> l(im);
            installed.push_back(m.id + " " + f + " " + (up ? "1" : "0"));
        });
    }
    std::vector<const CatalogMod *> pick(std::initializer_list<const char *> ids) {
        std::vector<const CatalogMod *> v;
        for (const char *id : ids) v.push_back(cat.by_id(id));
        return v;
    }
    std::string qfile() const { return d.at("downloads/queue.txt"); }
    std::string pfile() const { return d.at("downloads/queue.paused"); }
};

const DownloadQueue::Item *item(const std::vector<DownloadQueue::Item> &s, const std::string &id) {
    for (auto &i : s) if (i.id == id) return &i;
    return nullptr;
}
State state(DownloadQueue &q, const std::string &id) {
    auto s = q.snapshot();
    auto *i = item(s, id);
    return i ? i->state : (State)-1;
}
bool all_settled(DownloadQueue &q) {
    for (auto &i : q.snapshot()) if (i.state == State::QUEUED || i.state == State::RUNNING) return false;
    return true;
}
std::vector<std::string> order(DownloadQueue &q) {
    std::vector<std::string> v;
    for (auto &i : q.snapshot()) v.push_back(i.id);
    return v;
}

std::mutex g_log_m;
std::vector<std::string> g_log;
void hook(const char *line) { std::lock_guard<std::mutex> l(g_log_m); g_log.push_back(line); }
bool logged(const std::string &line) {
    std::lock_guard<std::mutex> l(g_log_m);
    for (auto &s : g_log) if (s == line) return true;
    return false;
}

}  // namespace

TEST(queue_file_format) {   // queue.txt: id\tupdate for QUEUED/RUNNING only, gone when empty; queue.paused while paused
    World w;
    w.fake.block = true;
    auto q = w.queue();
    q->add(w.pick({"a", "b"}), false);
    q->add(w.pick({"c"}), true);
    CHECK(wait_until([&] { return state(*q, "a") == State::RUNNING; }));
    CHECK_EQ(read_file(w.qfile()), std::string("a\t0\nb\t0\nc\t1\n"));
    q->cancel("b");
    CHECK_EQ(state(*q, "b"), State::CANCELLED);
    CHECK_EQ(read_file(w.qfile()), std::string("a\t0\nc\t1\n"));
    w.fake.gate.set(true);
    CHECK(wait_until([&] { return all_settled(*q); }));
    CHECK(!is_file(w.qfile()));
    CHECK_EQ(w.fake.ids(), (std::vector<std::string>{"a", "c"}));
    CHECK(!is_file(w.pfile()));
    q->pause();
    CHECK(q->paused());
    CHECK(is_file(w.pfile()));
    q->resume();
    CHECK(!q->paused());
    CHECK(!is_file(w.pfile()));
}

TEST(queue_cancel_running) {   // :189-192: the running one is stopped (its .part deleted by install)
    World w;
    w.fake.block = true;
    auto q = w.queue();
    q->add(w.pick({"a"}), false);
    CHECK(wait_until([&] { return state(*q, "a") == State::RUNNING; }));
    q->cancel("a");
    CHECK(wait_until([&] { return state(*q, "a") == State::CANCELLED; }));
    auto s = q->snapshot();
    CHECK_EQ(item(s, "a")->phase, std::string("Cancelled"));
    CHECK(!is_file(w.qfile()));
}

TEST(queue_restore_resumes) {   // :110-142
    {   // paused: they come back QUEUED and stay
        World w;
        write_atomic(w.qfile(), "a\t0\nb\t1\nzz\t0\n", nullptr);
        write_atomic(w.pfile(), "", nullptr);
        auto q = w.queue();
        CHECK(q->paused());
        q->restore();
        auto s = q->snapshot();
        CHECK_EQ(order(*q), (std::vector<std::string>{"a", "b"}));   // zz left the catalogs
        CHECK(item(s, "a")->state == State::QUEUED && item(s, "a")->phase == "Paused");
        CHECK(item(s, "b")->state == State::QUEUED && item(s, "b")->update);
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        CHECK(w.fake.ids().empty());
        CHECK_EQ(read_file(w.qfile()), std::string("a\t0\nb\t1\n"));
    }
    {   // not paused: they run, in order, each logged with its resume point
        World w;
        write_atomic(w.qfile(), "a\t0\nb\t1\n", nullptr);
        write_atomic(w.d.at("downloads/b.part"), std::string(123, 'x'), nullptr);
        { std::lock_guard<std::mutex> l(g_log_m); g_log.clear(); }
        set_log_hook_for_tests(hook);
        auto q = w.queue();
        q->restore();
        CHECK(wait_until([&] { return all_settled(*q); }));
        set_log_hook_for_tests(nullptr);
        CHECK_EQ(w.fake.ids(), (std::vector<std::string>{"a", "b"}));
        CHECK_EQ(state(*q, "a"), State::DONE);
        CHECK_EQ(state(*q, "b"), State::DONE);
        CHECK(logged("launcher: queue: restored a (resume from 0)"));
        CHECK(logged("launcher: queue: restored b (resume from 123)"));
        CHECK(logged("launcher: queue: a Starting"));
        CHECK(logged("launcher: queue: a Installed"));
        std::lock_guard<std::mutex> l(w.im);
        CHECK_EQ(w.installed, (std::vector<std::string>{"a Mod A.iro 0", "b Mod B.iro 0"}));
    }
}

TEST(queue_restore_marker_failed) {
    World w;
    write_atomic(w.qfile(), "a\t0\nb\t0\n", nullptr);
    write_atomic(w.d.at("downloads/a.installing"), "", nullptr);
    auto q = w.queue();
    q->restore();
    CHECK(wait_until([&] { return all_settled(*q); }));
    auto s = q->snapshot();
    CHECK_EQ(item(s, "a")->state, State::FAILED);
    CHECK_EQ(item(s, "a")->error, std::string("the launcher closed while installing this mod. Retry, or remove it from the list"));
    CHECK_EQ(item(s, "a")->phase, std::string("Failed"));
    CHECK(!is_file(w.d.at("downloads/a.installing")));
    CHECK_EQ(w.fake.ids(), (std::vector<std::string>{"b"}));
    CHECK(!is_file(w.qfile()));
}

TEST(queue_move_only_queued) {   // :195-203
    World w(std::vector<CatalogMod>{mod("a", "A"), mod("b", "B"), mod("c", "C"), mod("d", "D")});
    w.fake.block = true;
    auto q = w.queue();
    q->add(w.pick({"a", "b", "c", "d"}), false);
    CHECK(wait_until([&] { return state(*q, "a") == State::RUNNING; }));
    q->move("c", -1);
    CHECK_EQ(order(*q), (std::vector<std::string>{"a", "c", "b", "d"}));
    q->move("c", -1);   // would pass the running one
    q->move("a", +1);   // not waiting
    q->move("d", +1);   // the end
    CHECK_EQ(order(*q), (std::vector<std::string>{"a", "c", "b", "d"}));
    CHECK_EQ(read_file(w.qfile()), std::string("a\t0\nc\t0\nb\t0\nd\t0\n"));
    q->move("b", +1);
    CHECK_EQ(order(*q), (std::vector<std::string>{"a", "c", "d", "b"}));
    w.fake.gate.set(true);
    CHECK(wait_until([&] { return all_settled(*q); }));
    CHECK_EQ(w.fake.ids(), (std::vector<std::string>{"a", "c", "d", "b"}));
}

TEST(queue_retry) {   // :205
    World w;
    w.fake.fail["a"] = "boom";
    auto q = w.queue();
    q->add(w.pick({"a", "b"}), false);
    CHECK(wait_until([&] { return all_settled(*q); }));
    auto s = q->snapshot();
    CHECK_EQ(item(s, "a")->state, State::FAILED);
    CHECK_EQ(item(s, "a")->error, std::string("boom"));
    q->retry("b");   // DONE: not retried
    q->retry("a");
    CHECK(wait_until([&] { return all_settled(*q); }));
    CHECK_EQ(state(*q, "a"), State::DONE);
    CHECK_EQ(order(*q), (std::vector<std::string>{"b", "a"}));   // the retried one is queued anew, at the end
    CHECK_EQ(w.fake.ids(), (std::vector<std::string>{"a", "b", "a"}));
}

TEST(queue_clear_finished_discards_failed) {   // :210-217
    World w;
    w.fake.fail["a"] = "boom";
    auto q = w.queue();
    q->add(w.pick({"a", "b"}), false);
    CHECK(wait_until([&] { return all_settled(*q); }));
    write_atomic(w.d.at("downloads/a.part"), "partial", nullptr);
    write_atomic(w.d.at("downloads/b.part"), "kept", nullptr);
    q->clear_finished();
    CHECK(q->snapshot().empty());
    CHECK(!is_file(w.d.at("downloads/a.part")));
    CHECK(is_file(w.d.at("downloads/b.part")));   // only a failed one's download is dropped
}

TEST(queue_add_resumes_paused) {   // :169-173
    World w;
    auto q = w.queue();
    q->pause();
    CHECK(is_file(w.pfile()));
    q->add(w.pick({"a"}), false);
    CHECK(!q->paused());
    CHECK(!is_file(w.pfile()));
    CHECK(wait_until([&] { return state(*q, "a") == State::DONE; }));
}

TEST(queue_already_installed_done) {   // :228-260
    World w(std::vector<CatalogMod>{mod("x", "Ex"), mod("y", "Why", 300), mod("z", "Zed Mod", 7)});
    w.cat.mark_installed(*w.cat.by_id("x"), "Ex Old.iro");
    w.cat.mark_installed(*w.cat.by_id("y"), "Y File.IRO");
    w.cat.mods[1].version = 2;   // y: an update is available
    w.cat.mods[1].version_text = "2";
    auto q = w.queue();
    q->add(w.pick({"x", "y", "z"}), false);
    CHECK(wait_until([&] { return all_settled(*q); }));
    CHECK_EQ(state(*q, "x"), State::DONE);
    CHECK_EQ(state(*q, "y"), State::DONE);
    CHECK_EQ(state(*q, "z"), State::DONE);
    std::lock_guard<std::mutex> l(w.fake.m);
    CHECK_EQ(w.fake.calls.size(), (size_t)2);   // x: no download
    if (w.fake.calls.size() == 2) {
        CHECK_EQ(w.fake.calls[0].base, std::string("Y File"));
        CHECK_EQ(w.fake.calls[0].size, 300LL * 1024);
        CHECK_EQ(w.fake.calls[1].base, std::string("Zed Mod"));
        CHECK_EQ(w.fake.calls[1].size, 7LL * 1024);
    }
    std::lock_guard<std::mutex> l2(w.im);
    CHECK_EQ(w.installed, (std::vector<std::string>{"y Y File.iro 1", "z Zed Mod.iro 0"}));
}

TEST(queue_paused_requeued) {   // :249, :263-269: a pause while running puts the item back, first in line
    World w;
    w.fake.block = true;
    auto q = w.queue();
    q->add(w.pick({"a", "b"}), false);
    CHECK(wait_until([&] { return state(*q, "a") == State::RUNNING; }));
    q->pause();
    CHECK(wait_until([&] { return w.fake.active == 0 && state(*q, "a") == State::QUEUED; }));
    auto s = q->snapshot();
    CHECK_EQ(item(s, "a")->phase, std::string("Paused"));
    CHECK_EQ(item(s, "b")->phase, std::string("Paused"));
    CHECK_EQ(read_file(w.qfile()), std::string("a\t0\nb\t0\n"));
    w.fake.block = false;
    q->resume();
    CHECK(wait_until([&] { return all_settled(*q); }));
    CHECK_EQ(w.fake.ids(), (std::vector<std::string>{"a", "a", "b"}));
    CHECK_EQ(state(*q, "a"), State::DONE);
}

TEST(queue_changed_coalesced) {   // progress at most once per 100 ms of the queue's clock
    World w;
    std::atomic<long long> now{1000};
    std::atomic<int> calls{0};
    Gate go, mid, go2, done1, done2;
    auto q = std::make_unique<DownloadQueue>(w.p, w.cat,
        [&](const std::string &, const std::string &, const std::vector<std::string> &, long long, Transfer &t) {
            go.wait(t);
            for (int i = 1; i <= 50; i++) t.update("Downloading", i * 1000, 100000);
            done1.set(true);
            go2.wait(t);
            t.update("Downloading", 60000, 100000);
            done2.set(true);
            mid.wait(t);
            return ModDownloader::Result{"a.iro", ""};
        }, nullptr);
    q->set_clock_for_tests([&] { return now.load(); });
    q->on_changed([&] { calls++; });
    q->add(w.pick({"a"}), false);
    CHECK(wait_until([&] { return state(*q, "a") == State::RUNNING; }));
    calls = 0;
    go.set(true);
    Transfer dummy;
    done1.wait(dummy);
    CHECK_EQ(calls.load(), 1);   // the phase change fires; the 49 updates at the same tick do not
    auto s = q->snapshot();
    CHECK_EQ(item(s, "a")->have, 50000LL);   // the state is current even when the call was coalesced
    CHECK_EQ(item(s, "a")->total, 100000LL);
    CHECK_EQ(q->percent(), 50);
    now += 100;
    go2.set(true);
    done2.wait(dummy);
    CHECK_EQ(calls.load(), 2);
    mid.set(true);
    CHECK(wait_until([&] { return all_settled(*q); }));
    CHECK_EQ(q->percent(), -1);
}

TEST(queue_percent) {   // Item.percent (:40-43): the server's total, else the catalog's size
    DownloadQueue::Item it;
    it.size = 2000;
    it.have = 500;
    CHECK_EQ(DownloadQueue::percent(it), 25);
    it.total = 1000;
    CHECK_EQ(DownloadQueue::percent(it), 50);
    it.have = 5000;
    CHECK_EQ(DownloadQueue::percent(it), 100);
    DownloadQueue::Item none;
    CHECK_EQ(DownloadQueue::percent(none), -1);
}

TEST(queue_shutdown_joins_mid_fetch) {   // M4b-R5
    World w;
    w.fake.block = true;
    std::atomic<int> changed{0};
    auto q = w.queue();
    q->on_changed([&] { changed++; });
    q->add(w.pick({"a", "b"}), false);
    CHECK(wait_until([&] { return state(*q, "a") == State::RUNNING && w.fake.active == 1; }));
    const auto t0 = Clock::now();
    q->shutdown();
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - t0).count();
    CHECK(ms < 1000);
    CHECK_EQ(w.fake.active.load(), 0);
    CHECK_EQ(w.fake.ids(), (std::vector<std::string>{"a"}));   // nothing started after
    CHECK(!is_file(w.pfile()));
    CHECK_EQ(read_file(w.qfile()), std::string("a\t0\nb\t0\n"));   // both carry on at the next start
    const int after = changed;
    q->shutdown();   // idempotent
    q->add(w.pick({"c"}), false);   // nothing starts once shut down
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    CHECK_EQ(w.fake.ids(), (std::vector<std::string>{"a"}));
    CHECK_EQ(changed.load(), after);   // on_changed was dropped
}

TEST(sweep_removes_orphans) {   // ModDownloader.sweep (:155-169), run by restore
    World w;
    const std::string dl = w.d.at("downloads");
    write_atomic(dl + "/a.part", "keep", nullptr);
    write_atomic(dl + "/gone.part", "12345", nullptr);
    write_atomic(dl + "/Mod A.unpack/x/y.bin", "123", nullptr);
    write_atomic(dl + "/queue.txt", "a\t0\n", nullptr);
    write_atomic(dl + "/notes.txt", "n", nullptr);
    ModDownloader md(w.p);
    CHECK_EQ(md.sweep({"a"}), 5LL);   // gone.part; the unpack folder is only moved into the mod cache, and not counted
    CHECK(is_file(dl + "/a.part"));
    CHECK(!is_file(dl + "/gone.part"));
    CHECK(!is_dir(dl + "/Mod A.unpack"));
    CHECK(is_file(dl + "/notes.txt"));
    // through restore: the queue's ids are kept
    write_atomic(dl + "/gone.part", "12345", nullptr);
    w.fake.block = true;
    auto q = w.queue();
    q->pause();
    q->restore();
    CHECK(is_file(dl + "/a.part"));
    CHECK(!is_file(dl + "/gone.part"));
}

// L5 (Task 15 Minor 1): Downloads' Retry of an update whose installed file the Mod Trimmer has open (its dry run or its
// run) is refused, as Get mods' Update is: the worker would replace the file the trim reads or rewrites
TEST(test_retry_refused_while_trimming) {
    World w;
    w.fake.fail["a"] = "boom";
    auto q = w.queue();
    q->add(w.pick({"a"}), true);
    CHECK(wait_until([&] { return all_settled(*q); }));
    CHECK_EQ(state(*q, "a"), State::FAILED);
    Busy b;
    b.trimming = "Mod A.IRO";
    const std::string why = b.retry_refusal("Mod A", "mod a.iro");
    CHECK_EQ(why, std::string("Not now: Mod A is being trimmed. Wait for the trim to finish."));
    if (why.empty()) q->retry("a");   // downloads_page.cpp's Retry
    CHECK_EQ(state(*q, "a"), State::FAILED);
    CHECK_EQ(b.retry_refusal("Mod A", ""), std::string());            // not installed: nothing of it is trimmed
    CHECK_EQ(b.retry_refusal("Mod B", "Mod B.iro"), std::string());   // another mod is
    b.trimming.clear();
    CHECK_EQ(b.retry_refusal("Mod A", "Mod A.iro"), std::string());
}

// L5: the trim's run, asked for from its confirm, asks again what the dry run asked: an update of the mod queued since
// (the confirm was open) refuses it, with DownloadQueue::pending (queued or running) as the pages ask it
TEST(test_run_trim_now_rechecks_pending) {
    World w;
    w.fake.block = true;
    auto q = w.queue();
    Busy b;
    CHECK_EQ(b.trim_run_refusal("Mod A", DownloadQueue::pending(q->snapshot(), "a") != nullptr), std::string());
    q->add(w.pick({"a", "b"}), true);   // the update arrives while the confirm is open
    CHECK(wait_until([&] { return state(*q, "a") == State::RUNNING; }));
    CHECK(DownloadQueue::pending(q->snapshot(), "a") != nullptr);
    CHECK(DownloadQueue::pending(q->snapshot(), "b") != nullptr);   // queued counts too
    CHECK_EQ(b.trim_run_refusal("Mod A", DownloadQueue::pending(q->snapshot(), "a") != nullptr),
             std::string("Mod A is in Downloads; wait for it to finish first."));
    q->cancel("b");
    q->cancel("a");
    CHECK(wait_until([&] { return all_settled(*q); }));
    CHECK(DownloadQueue::pending(q->snapshot(), "a") == nullptr);
    CHECK_EQ(b.trim_run_refusal("Mod A", false), std::string());
    b.trimming = "Other.iro";   // and another trim, as before
    CHECK_EQ(b.trim_run_refusal("Mod A", false), std::string("Not now: another mod is being trimmed."));
}

// L7 (Task 14 Minor 3): Play stops the downloads (the queue's shutdown, then play_commit's request_shutdown, which aborts
// every curl transfer) before the fail-safe decides. When it refuses, the request is withdrawn and a new queue restores
// the downloads from queue.txt: they carry on, as after the gate's Wait. The installer answers as ModDownloader::install
// does: PAUSED while the shutdown is requested.
TEST(test_failsafe_refusal_restores_downloads) {
    reset_shutdown_for_tests();
    World w;
    w.fake.block = true;
    const DownloadQueue::Installer fake = w.fake.fn();
    const DownloadQueue::Installer like_install = [fake](const std::string &id, const std::string &base,
                                                         const std::vector<std::string> &links, long long size,
                                                         Transfer &t) {
        if (shutdown_requested()) { ModDownloader::Result r; r.error = ModDownloader::PAUSED; return r; }
        return fake(id, base, links, size, t);
    };
    auto make = [&]() {
        return std::make_unique<DownloadQueue>(w.p, w.cat, like_install, [&w](const CatalogMod &m, const std::string &f, bool) {
            std::lock_guard<std::mutex> l(w.im);
            w.installed.push_back(m.id + " " + f);
        });
    };
    auto q = make();
    q->add(w.pick({"a", "b"}), false);
    CHECK(wait_until([&] { return state(*q, "a") == State::RUNNING; }));
    q->shutdown();        // app.cpp write_and_commit, before the engine files
    request_shutdown();   // host::play_commit, once the gate lets Play through; then the fail-safe refuses
    CHECK_EQ(read_file(w.qfile()), std::string("a\t0\nb\t0\n"));
    w.fake.block = false;
    w.fake.gate.set(true);
    std::unique_ptr<DownloadQueue> q2;
    DownloadQueue &r = Play::resume_after_refusal([&]() -> DownloadQueue & { q2 = make(); return *q2; }, true);
    CHECK(&r == q2.get());
    CHECK(!shutdown_requested());   // curl works again
    CHECK(q2 && wait_until([&] { return all_settled(*q2); }));
    CHECK_EQ(state(*q2, "a"), State::DONE);
    CHECK_EQ(state(*q2, "b"), State::DONE);
    CHECK(!is_file(w.qfile()));
    {
        std::lock_guard<std::mutex> l(w.im);
        CHECK_EQ(w.installed, (std::vector<std::string>{"a Mod A.iro", "b Mod B.iro"}));
    }
    reset_shutdown_for_tests();
}

// L7 fix round 1: when the host could not open the sockets again (the socket's own lease still held, or the exit
// already asked for), the restored queue is held for this start: its items stay queued in queue.txt (no queue.paused:
// the next start carries on), nothing runs, and neither Continue nor a new add starts the worker (curl would only fail
// them for want of a network)
TEST(test_failsafe_refusal_offline_holds_downloads) {
    reset_shutdown_for_tests();
    World w;
    write_atomic(w.qfile(), "a\t0\nb\t0\n", nullptr);   // what the stopped queue left (Play's shutdown)
    request_shutdown();
    std::unique_ptr<DownloadQueue> q2;
    DownloadQueue &r = Play::resume_after_refusal([&]() -> DownloadQueue & { q2 = w.queue(); return *q2; }, false);
    CHECK(&r == q2.get());
    CHECK(!shutdown_requested());
    CHECK(q2->paused());
    CHECK_EQ(state(*q2, "a"), State::QUEUED);
    CHECK_EQ(state(*q2, "b"), State::QUEUED);
    q2->resume();                    // Downloads' Continue: refused while offline
    q2->add(w.pick({"c"}), false);   // Get mods' Install: queued, not started
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    CHECK(q2->paused());
    CHECK_EQ(state(*q2, "c"), State::QUEUED);
    CHECK(w.fake.ids().empty());
    CHECK_EQ(read_file(w.qfile()), std::string("a\t0\nb\t0\nc\t0\n"));
    CHECK(!is_file(w.pfile()));   // the next start resumes them
    reset_shutdown_for_tests();
}
