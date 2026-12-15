// install_plan.hpp: which catalog mods an Install (or Update) queues, and in what order (LauncherActivity.installMods and
// addWithRequirements, LauncherActivity.java:1597-1606 and :1640-1647), and the browser-only note of a mod's page
// (modPage's browserOnly, :1544-1545), and the conflict warnings an install shows (install_warnings). The catalog and the
// queue are only read. Main thread (ModCatalog's contract: the CatalogMod pointers are the catalog's, valid until its next
// rebuild).
#pragma once
#include <string>
#include <vector>

#include "catalog_mod.hpp"
#include "conflict_checker.hpp"

namespace ff7l {

class ModCatalog;
class DownloadQueue;

// m after the catalog mods it needs that are not installed, each walked the same way first (:1640-1647). A requirement no
// catalog lists is left out; the walk stops below depth 8 (depth > 8 returns, :1641); a mod already in `order` is not added
// again.
void add_with_requirements(const ModCatalog &cat, const CatalogMod &m, std::vector<const CatalogMod *> &order, int depth);
// installMods' batch (:1597-1606): every wanted mod with its requirements first, then without a mod that is installed with
// no update out, or that waits or runs in the queue (queue.pending). Empty: nothing to do.
std::vector<const CatalogMod *> install_batch(const ModCatalog &cat, const DownloadQueue &q,
                                              const std::vector<const CatalogMod *> &wanted);
// "" when one of m's links downloads here (or m has no link); else ModDownloader.install's error for it,
// "this mod's download needs a browser (<host>)" (ModDownloader.java:112), naming the last link's host
std::string link_kind_message(const CatalogMod &m);
// ConflictChecker::before_install's warnings for batch, from the installed mods as lib loads them with their cached info
// only (ModLibrary::load(true): the main thread). False, with *out empty, while any installed mod's info is not cached:
// its Forbid and Require entries would be missing, and the mod-info cache is in memory only, empty at every launcher
// start. The caller then warms the library (ModLibrary::warm, on a background thread) and asks again.
bool install_warnings(const ModCatalog &cat, ModLibrary &lib, const std::vector<const CatalogMod *> &batch,
                      std::vector<ConflictChecker::Warning> *out);

// enqueue (:1630-1638; mod_page.cpp): each id the catalog still lists goes in the queue, as an update when it is
// installed. Returns how many the queue took (U2: not one that already waits or runs there, DownloadQueue::add).
int enqueue(ModCatalog &cat, DownloadQueue &q, const std::vector<std::string> &ids);
// The toast after enqueue: "Added to Downloads", "<n> mods added to Downloads", or "" when none was added
std::string enqueue_toast(int added);

// U3: where a mod page's warm-up stands (the one it asks for when install_warnings has no answer)
enum class PageWarm { NotAsked, Running, Ended };
constexpr const char *CONFLICTS_CHECKING = "Checking your installed mods for conflicts\xE2\x80\xA6";
constexpr const char *CONFLICTS_UNCHECKED = "Conflicts could not be checked for this mod";
// A catalog mod's page, for a mod not installed (:1535-1540): the conflicts its install would bring. True: *out holds
// install_warnings' answer. False: an installed mod's info is not cached, and *note is the line the page shows instead:
// CONFLICTS_CHECKING until the page's warm-up has ended, then CONFLICTS_UNCHECKED (U3: a mod still not cached then is one
// whose file changed while it was read; the page warms once, so a file that keeps changing cannot loop it).
bool mod_page_conflicts(const ModCatalog &cat, ModLibrary &lib, const std::vector<const CatalogMod *> &batch,
                        PageWarm warm, std::vector<ConflictChecker::Warning> *out, std::string *note);

}  // namespace ff7l
