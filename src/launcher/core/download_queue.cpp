// download_queue.cpp: DownloadQueue.java on one std::thread worker (M4b-R25), started per run as startWorker (:102) and
// joined by the next start or by shutdown() (M4b-R5). Files go through write_atomic (M4b-R19).
#include "download_queue.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <system_error>

#include "cache_refresh.hpp"
#include "fsutil.hpp"
#include "log.hpp"

namespace ff7l {
namespace {

constexpr long long COALESCE_MS = 100;   // DownloadQueue.java:305
const char *const MARKER_FAILED = "the launcher closed while installing this mod. Retry, or remove it from the list";

long long steady_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

std::string without_iro(const std::string &file) {   // replaceAll("(?i)\\.iro$", "")
    if (file.size() >= 4 && lower_ascii(file.substr(file.size() - 4)) == ".iro") return file.substr(0, file.size() - 4);
    return file;
}

std::vector<std::string> split_tab(const std::string &line) {   // line.trim().split("\t")
    std::vector<std::string> f;
    const std::string t = jtrim(line);
    size_t at = 0;
    for (;;) {
        const size_t tab = t.find('\t', at);
        f.push_back(t.substr(at, tab == std::string::npos ? std::string::npos : tab - at));
        if (tab == std::string::npos) break;
        at = tab + 1;
    }
    return f;
}

std::vector<std::string> lines_of(const std::string &s) {
    std::vector<std::string> v;
    size_t at = 0;
    while (at < s.size()) {
        size_t nl = s.find('\n', at);
        if (nl == std::string::npos) nl = s.size();
        v.push_back(s.substr(at, nl - at));
        at = nl + 1;
    }
    return v;
}

}  // namespace

DownloadQueue::DownloadQueue(const Paths &p, ModCatalog &cat, ModDownloader &dl, OnInstalled done)
    : DownloadQueue(p, cat,
                    Installer([&dl](const std::string &id, const std::string &base, const std::vector<std::string> &links,
                                    long long size, Transfer &t) { return dl.install(id, base, links, size, t); }),
                    std::move(done)) {}

DownloadQueue::DownloadQueue(const Paths &p, ModCatalog &cat, Installer install, OnInstalled done)
    : p_(p), cat_(cat), files_(p), install_(std::move(install)), done_(std::move(done)), clock_(steady_ms) {
    paused_ = is_file(paused_file());   // :72
}

DownloadQueue::~DownloadQueue() { shutdown(); }

std::string DownloadQueue::queue_file() const { return p_.downloads() + "/queue.txt"; }
std::string DownloadQueue::paused_file() const { return p_.downloads() + "/queue.paused"; }

void DownloadQueue::restore() {   // :110-142
    bool ok = false;
    const std::string text = read_file(queue_file(), &ok);
    // what the queue still holds, so the sweep keeps their partial downloads
    std::vector<std::string> ids;
    if (ok)
        for (const std::string &line : lines_of(text)) {
            const auto f = split_tab(line);
            if (!f[0].empty()) ids.push_back(f[0]);
        }
    const long long freed = files_.sweep(ids);
    if (freed > 0) log("launcher: queue: freed %lld MB of unfinished downloads and unpack folders", freed >> 20);
    ModDownloader::recover_old(p_);   // a placement stopped between its renames (M4b-R14)
    if (!ok) return;
    for (const std::string &line : lines_of(text)) {
        const auto f = split_tab(line);
        if (f[0].empty()) continue;
        const CatalogMod *m = cat_.by_id(f[0]);
        if (!m) continue;
        const bool update = f.size() > 1 && f[1] == "1";
        const std::string marker = files_.marker_path(m->id);
        if (is_file(marker)) {
            // the launcher died while unpacking this mod: starting it again would only loop
            std::remove(marker.c_str());
            log("launcher: queue: restored %s (it was installing: failed)", m->id.c_str());
            {
                std::lock_guard<std::mutex> l(m_);
                auto e = std::make_shared<Entry>();
                e->it.id = m->id;
                e->it.update = update;
                e->it.size = m->size_kb * 1024;
                e->mod = *m;
                items_.push_back(e);
                finish_locked(*e, State::FAILED, MARKER_FAILED);
            }
            changed(false);
            continue;
        }
        const int64_t have = file_size(files_.part_path(m->id));
        log("launcher: queue: restored %s (resume from %lld)", m->id.c_str(), (long long)(have > 0 ? have : 0));
        bool added;
        {
            std::lock_guard<std::mutex> l(m_);
            added = queue_locked(*m, update);   // a paused queue stays paused
        }
        if (added) changed(false);
    }
}

int DownloadQueue::add(const std::vector<const CatalogMod *> &mods, bool update) {   // :169-173
    int count = 0;
    for (const CatalogMod *m : mods) {
        if (!m) continue;
        bool added;
        {
            std::lock_guard<std::mutex> l(m_);
            added = queue_locked(*m, update);
            if (added && paused_) resume_locked();   // the player asked for a download
        }
        if (added) {
            count++;
            changed(false);
        }
    }
    return count;
}

bool DownloadQueue::queue_locked(const CatalogMod &m, bool update) {   // :175-186
    if (pending_locked(m.id)) return false;
    // a finished / failed entry for the same mod gives way to the new one
    items_.erase(std::remove_if(items_.begin(), items_.end(), [&](const std::shared_ptr<Entry> &e) { return e->it.id == m.id; }),
                 items_.end());
    auto e = std::make_shared<Entry>();
    e->it.id = m.id;
    e->it.update = update;
    e->it.size = m.size_kb * 1024;
    if (paused_) e->it.phase = "Paused";
    e->mod = m;
    // read here, on the caller's (main) thread: the worker never touches the catalog (:233-236)
    const Installed *in = cat_.installed_of(m);
    e->installed = in != nullptr;
    e->up_to_date = in && !cat_.update_available(m);
    // an update keeps the library name, so the load order and options stay
    e->base = in ? without_iro(in->file) : m.name;
    items_.push_back(e);
    save_locked();
    start_worker_locked();
    return true;
}

void DownloadQueue::cancel(const std::string &id) {   // :189-192
    bool now = false;
    {
        std::lock_guard<std::mutex> l(m_);
        auto e = find_locked(id);
        if (!e) return;
        if (e->it.state == State::QUEUED) {
            e->it.state = State::CANCELLED;
            save_locked();
            now = true;
        } else if (e->it.state == State::RUNNING && cur_) {
            cur_->cancel = true;   // the download, or the unpack (it polls the same flag)
        }
    }
    if (now) changed(false);
}

void DownloadQueue::move(const std::string &id, int delta) {   // :195-203
    {
        std::lock_guard<std::mutex> l(m_);
        int i = -1;
        for (size_t k = 0; k < items_.size(); k++) if (items_[k]->it.id == id) i = (int)k;
        const int j = i + delta;
        if (i < 0 || j < 0 || j >= (int)items_.size() || items_[(size_t)i]->it.state != State::QUEUED ||
            items_[(size_t)j]->it.state != State::QUEUED)
            return;
        std::swap(items_[(size_t)i], items_[(size_t)j]);
        save_locked();
    }
    changed(false);
}

void DownloadQueue::retry(const std::string &id) {   // :205-207
    bool added = false;
    {
        std::lock_guard<std::mutex> l(m_);
        auto e = find_locked(id);
        if (!e || (e->it.state != State::FAILED && e->it.state != State::CANCELLED)) return;
        const CatalogMod m = e->mod;
        added = queue_locked(m, e->it.update);
        if (added && paused_) resume_locked();
    }
    if (added) changed(false);
}

void DownloadQueue::clear_finished() {   // :210-217
    {
        std::lock_guard<std::mutex> l(m_);
        for (size_t i = items_.size(); i-- > 0;) {
            const State s = items_[i]->it.state;
            if (s == State::FAILED) files_.discard(items_[i]->it.id);
            if (s != State::QUEUED && s != State::RUNNING) items_.erase(items_.begin() + (long)i);
        }
    }
    changed(false);
}

void DownloadQueue::pause() {   // :82-90
    {
        std::lock_guard<std::mutex> l(m_);
        if (paused_) return;
        paused_ = true;
        std::string err;
        if (!write_atomic(paused_file(), "", &err)) log("launcher: queue: cannot write queue.paused: %s", err.c_str());
        for (auto &e : items_) if (e->it.state == State::QUEUED) set_phase_locked(e->it, "Paused");
        auto r = running_locked();
        // the running download stops and keeps its .part; an unpack finishes first
        if (r && r->it.phase != "Installing" && cur_) {
            cur_->pausing = true;
            cur_->cancel = true;
        }
    }
    changed(false);
}

void DownloadQueue::resume() {   // :93-100
    {
        std::lock_guard<std::mutex> l(m_);
        if (!paused_) return;
        resume_locked();
    }
    changed(false);
}

void DownloadQueue::hold_offline() {
    std::lock_guard<std::mutex> l(m_);
    offline_ = true;
    paused_ = true;   // in memory only: no queue.paused, so the next start carries on
    for (auto &e : items_) if (e->it.state == State::QUEUED) set_phase_locked(e->it, "Paused");
}

void DownloadQueue::resume_locked() {
    if (offline_) {   // L7 fix round 1: no network until the next start; Continue, add and retry leave it held
        log("launcher: queue: offline until the launcher starts again (a refused Play kept the network closed): "
            "the downloads wait");
        return;
    }
    paused_ = false;
    std::remove(paused_file().c_str());
    for (auto &e : items_) if (e->it.state == State::QUEUED) set_phase_locked(e->it, "Waiting");
    start_worker_locked();
}

bool DownloadQueue::paused() const {
    std::lock_guard<std::mutex> l(m_);
    return paused_;
}

std::vector<DownloadQueue::Item> DownloadQueue::snapshot() const {
    std::lock_guard<std::mutex> l(m_);
    std::vector<Item> v;
    v.reserve(items_.size());
    for (auto &e : items_) v.push_back(e->it);
    return v;
}

const DownloadQueue::Item *DownloadQueue::pending(const std::vector<Item> &items, const std::string &id) {
    for (const Item &it : items)
        if (it.id == id && (it.state == State::QUEUED || it.state == State::RUNNING)) return &it;
    return nullptr;
}

int DownloadQueue::percent(const Item &it) {   // :40-43
    const long long t = it.total > 0 ? it.total : it.size;
    return t > 0 ? (int)std::min<long long>(100, it.have * 100 / t) : -1;
}

int DownloadQueue::percent() const {
    std::lock_guard<std::mutex> l(m_);
    auto r = running_locked();
    return r ? percent(r->it) : -1;
}

void DownloadQueue::on_changed(std::function<void()> cb) {
    std::lock_guard<std::mutex> l(cb_m_);
    cb_ = std::move(cb);
}

void DownloadQueue::set_clock_for_tests(std::function<long long()> now_ms) {
    std::lock_guard<std::mutex> l(cb_m_);
    clock_ = now_ms ? std::move(now_ms) : std::function<long long()>(steady_ms);
}

void DownloadQueue::shutdown() {
    {
        std::lock_guard<std::mutex> l(m_);
        stopping_ = true;   // next() hands out nothing more, and no worker starts
        if (cur_) {         // a pause that writes no queue.paused: the item is requeued, its .part kept
            cur_->pausing = true;
            cur_->cancel = true;
        }
    }
    {
        std::lock_guard<std::mutex> l(cb_m_);
        cb_ = nullptr;
    }
    if (worker_.joinable()) worker_.join();   // stopping_ is set: nothing assigns worker_ any more
}

std::shared_ptr<DownloadQueue::Entry> DownloadQueue::pending_locked(const std::string &id) const {   // :150-154
    for (auto &e : items_)
        if (e->it.id == id && (e->it.state == State::QUEUED || e->it.state == State::RUNNING)) return e;
    return nullptr;
}

std::shared_ptr<DownloadQueue::Entry> DownloadQueue::find_locked(const std::string &id) const {
    for (auto &e : items_) if (e->it.id == id) return e;
    return nullptr;
}

std::shared_ptr<DownloadQueue::Entry> DownloadQueue::running_locked() const {
    for (auto &e : items_) if (e->it.state == State::RUNNING) return e;
    return nullptr;
}

int DownloadQueue::pending_count_locked() const {
    int n = 0;
    for (auto &e : items_) if (e->it.state == State::QUEUED || e->it.state == State::RUNNING) n++;
    return n;
}

void DownloadQueue::start_worker_locked() {   // :102-107
    if (working_ || paused_ || stopping_ || pending_count_locked() == 0) return;
    // the last run's thread is past its final lock (next() returned null): joining here cannot wait on us
    if (worker_.joinable()) worker_.join();
    working_ = true;
    try {
        worker_ = std::thread(&DownloadQueue::work, this);
    } catch (const std::system_error &e) {
        working_ = false;
        log("launcher: queue: cannot start the download thread: %s", e.what());
    }
}

void DownloadQueue::save_locked() {   // :283-294, queue.txt: the waiting and running items, in order
    std::string b;
    for (auto &e : items_)
        if (e->it.state == State::QUEUED || e->it.state == State::RUNNING) b += e->it.id + "\t" + (e->it.update ? "1" : "0") + "\n";
    if (b.empty()) {
        std::remove(queue_file().c_str());
        return;
    }
    std::string err;
    if (!write_atomic(queue_file(), b, &err)) log("launcher: queue: cannot save the download queue: %s", err.c_str());
}

void DownloadQueue::set_phase_locked(Item &it, const std::string &phase) {
    if (it.phase == phase) return;
    it.phase = phase;
    log("launcher: queue: %s %s", it.id.c_str(), phase.c_str());
}

void DownloadQueue::finish_locked(Entry &e, State s, const std::string &error) {   // :271-280
    e.it.error = error;
    e.it.state = s;
    if (!error.empty()) log("launcher: queue: %s: %s", e.mod.name.c_str(), error.c_str());
    set_phase_locked(e.it, s == State::DONE ? "Installed" : s == State::CANCELLED ? "Cancelled" : "Failed");
    save_locked();
}

std::shared_ptr<DownloadQueue::Entry> DownloadQueue::next(Transfer &t) {   // :219-226
    std::shared_ptr<Entry> got;
    {
        std::lock_guard<std::mutex> l(m_);
        if (!paused_ && !stopping_)
            for (auto &e : items_)
                if (e->it.state == State::QUEUED) {
                    e->it.state = State::RUNNING;
                    set_phase_locked(e->it, "Starting");
                    cur_ = &t;
                    got = e;
                    break;
                }
        if (!got) working_ = false;   // the next add() starts a new worker
    }
    if (got) changed(false);
    return got;
}

void DownloadQueue::work() {   // :228-260
    for (;;) {
        Transfer t;   // this item's progress and stop flags; pause()/cancel()/shutdown() reach it through cur_
        std::shared_ptr<Entry> e = next(t);
        if (!e) return;
        if (e->up_to_date) {
            {
                std::lock_guard<std::mutex> l(m_);
                cur_ = nullptr;
                finish_locked(*e, State::DONE, "");
            }
            changed(false);
            continue;
        }
        t.on_update = [this, e, &t] {   // the Java's progress lambda (:239-244)
            const std::string ph = t.phase_now();
            bool phase_changed;
            {
                std::lock_guard<std::mutex> l(m_);
                phase_changed = e->it.phase != ph;
                set_phase_locked(e->it, ph);
                e->it.have = t.have;
                e->it.total = t.total;
            }
            changed(!phase_changed);
        };
        ModDownloader::Result r;
        try {
            r = install_(e->mod.id, e->base, e->mod.links, e->mod.size_kb * 1024, t);
        } catch (const std::exception &x) {   // fail the item, never the launcher
            r = ModDownloader::Result();
            r.error = x.what();
        }
        {
            std::lock_guard<std::mutex> l(m_);
            cur_ = nullptr;
            if (r.error == ModDownloader::PAUSED) {   // its download is kept; it waits again, first in line (:263-269)
                e->it.state = State::QUEUED;
                set_phase_locked(e->it, "Paused");
                e->it.error.clear();
                save_locked();
            } else if (r.error == ModDownloader::CANCELLED) {
                finish_locked(*e, State::CANCELLED, "");
            } else if (!r.error.empty()) {
                finish_locked(*e, State::FAILED, r.error);
            }
        }
        if (r.error.empty()) {
            std::string why;
            try {
                // the host marks it installed in the catalog (on the main thread) and refreshes the library
                if (done_) done_(e->mod, r.file, e->installed);
            } catch (const std::exception &x) {
                why = x.what();
            }
            std::lock_guard<std::mutex> l(m_);
            e->it.file = r.file;
            finish_locked(*e, why.empty() ? State::DONE : State::FAILED, why);
        }
        changed(false);
        // What the placement moved out of the way (a folder mod's old copy, the unpack folder: tens of thousands of files
        // perhaps), now that the item is finished and recorded. Paced; it ends at the next file for shutdown() (the exit,
        // Play) and for the next download; what is left goes after that one, or at the next Play.
        CacheRefresh::remove_set_aside(p_, [this] {
            std::lock_guard<std::mutex> l(m_);
            if (stopping_) return true;
            if (!paused_)
                for (auto &x : items_) if (x->it.state == State::QUEUED) return true;
            return false;
        });
    }
}

void DownloadQueue::changed(bool progress) {   // :297-306
    std::function<void()> cb;
    {
        std::lock_guard<std::mutex> l(cb_m_);
        if (!cb_) return;
        const long long now = clock_();
        if (progress && fired_ && now - last_fire_ < COALESCE_MS) return;
        fired_ = true;
        last_fire_ = now;
        cb = cb_;
    }
    cb();
}

}  // namespace ff7l
