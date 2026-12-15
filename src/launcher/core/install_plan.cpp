// install_plan.cpp: see install_plan.hpp.
#include "install_plan.hpp"

#include <algorithm>

#include "download_queue.hpp"
#include "mod_catalog.hpp"
#include "mod_downloader.hpp"
#include "mod_library.hpp"

namespace ff7l {

namespace {
bool contains(const std::vector<const CatalogMod *> &v, const CatalogMod *m) { return std::find(v.begin(), v.end(), m) != v.end(); }

// queue.pending(m) (DownloadQueue.java:150-154; DownloadQueue::pending_locked): an item for m.id waits or runs
bool pending(const std::vector<DownloadQueue::Item> &items, const CatalogMod &m) {
    for (const DownloadQueue::Item &it : items)
        if (it.id == m.id && (it.state == DownloadQueue::State::QUEUED || it.state == DownloadQueue::State::RUNNING)) return true;
    return false;
}
}  // namespace

void add_with_requirements(const ModCatalog &cat, const CatalogMod &m, std::vector<const CatalogMod *> &order, int depth) {
    if (contains(order, &m) || depth > 8) return;   // :1641
    for (const auto &req : m.requirements) {
        const CatalogMod *rm = cat.by_id(req.first);
        if (rm && !cat.installed_of(*rm)) add_with_requirements(cat, *rm, order, depth + 1);
    }
    // the Java adds m here unconditionally (:1646), so a requirement cycle (A needs B needs A) put both in twice; asked
    // again here, each goes in once (Task 15's requirements_cycle). A fix with no toggle: a mod queued twice is never wanted.
    if (!contains(order, &m)) order.push_back(&m);
}

std::vector<const CatalogMod *> install_batch(const ModCatalog &cat, const DownloadQueue &q,
                                              const std::vector<const CatalogMod *> &wanted) {
    std::vector<const CatalogMod *> order;
    for (const CatalogMod *m : wanted) if (m) add_with_requirements(cat, *m, order, 0);
    const std::vector<DownloadQueue::Item> items = q.snapshot();
    std::vector<const CatalogMod *> todo;
    for (const CatalogMod *m : order) {
        if (cat.installed_of(*m) && !cat.update_available(*m)) continue;   // :1603
        if (!pending(items, *m)) todo.push_back(m);                        // :1604
    }
    return todo;
}

std::string link_kind_message(const CatalogMod &m) {
    std::string last;
    for (const std::string &l : m.links) {   // modPage's browserOnly (:1544-1545)
        if (ModDownloader::resolve(l)) return std::string();
        last = "this mod's download needs a browser (" + ModDownloader::host(l) + ")";   // ModDownloader.java:112
    }
    return last;
}

bool install_warnings(const ModCatalog &cat, ModLibrary &lib, const std::vector<const CatalogMod *> &batch,
                      std::vector<ConflictChecker::Warning> *out) {
    out->clear();
    if (!lib.load(true)) return false;   // a mod's info not cached: its Forbid and Require entries are not known yet
    *out = ConflictChecker::before_install(cat.view(), lib, batch);
    return true;
}

int enqueue(ModCatalog &cat, DownloadQueue &q, const std::vector<std::string> &ids) {   // :1630-1638
    int added = 0;
    for (const std::string &id : ids) {
        const CatalogMod *m = cat.by_id(id);
        if (!m) continue;
        added += q.add({m}, cat.installed_of(*m) != nullptr);   // U2: 0 when it already waits or runs there
    }
    return added;
}

std::string enqueue_toast(int added) {
    if (added <= 0) return std::string();
    return added == 1 ? "Added to Downloads" : std::to_string(added) + " mods added to Downloads";
}

bool mod_page_conflicts(const ModCatalog &cat, ModLibrary &lib, const std::vector<const CatalogMod *> &batch,
                        PageWarm warm, std::vector<ConflictChecker::Warning> *out, std::string *note) {
    note->clear();
    if (install_warnings(cat, lib, batch, out)) return true;
    *note = warm == PageWarm::Ended ? CONFLICTS_UNCHECKED : CONFLICTS_CHECKING;
    return false;
}

}  // namespace ff7l
