// test_install_plan.cpp: Task 15 of M4b: install_plan (LauncherActivity.installMods' batch choice, :1597-1606, and
// addWithRequirements, :1640-1647) and the browser-only link message (modPage's browserOnly, :1544-1545, with
// ModDownloader.install's text). Synthetic catalog mods only.
#include "check.hpp"

#include <atomic>
#include <chrono>
#include <thread>

#include "conflict_checker.hpp"
#include "download_queue.hpp"
#include "fsutil.hpp"
#include "install_plan.hpp"
#include "mod_catalog.hpp"

using namespace ff7l;
using ff7l_test::TempDir;

extern "C" int ff7l_test_rename(const char *a, const char *b) { return rename(a, b); }

namespace {

CatalogMod mod(const std::string &id, std::vector<std::string> needs = {}) {
    CatalogMod m;
    m.id = id;
    m.name = "Mod " + id;
    m.version = 1;
    m.version_text = "1";
    m.links = {"iros://Url/https$x.org/" + id + ".iro"};
    for (const std::string &n : needs) m.requirements.emplace_back(n, "");
    return m;
}

std::vector<std::string> ids(const std::vector<const CatalogMod *> &v) {
    std::vector<std::string> o;
    for (const CatalogMod *m : v) o.push_back(m->id);
    return o;
}

struct World {
    TempDir d;
    Paths p{d.path()};
    ModCatalog cat{p, nullptr};
    explicit World(std::vector<CatalogMod> mods) { cat.mods = std::move(mods); }
    std::vector<const CatalogMod *> plan(const char *id) {
        std::vector<const CatalogMod *> order;
        add_with_requirements(cat, *cat.by_id(id), order, 0);
        return order;
    }
};

}  // namespace

TEST(requirements_first) {
    World w({mod("a", {"b"}), mod("b", {"c"}), mod("c")});
    CHECK_EQ(ids(w.plan("a")), (std::vector<std::string>{"c", "b", "a"}));
}

TEST(requirements_depth_8) {   // :1641 depth > 8 stops: a chain m0 -> m1 -> ... -> m11 queues m0..m8 (depths 0..8)
    std::vector<CatalogMod> chain;
    for (int i = 0; i < 12; i++) chain.push_back(i < 11 ? mod("m" + std::to_string(i), {"m" + std::to_string(i + 1)}) : mod("m11"));
    World w(chain);
    const std::vector<std::string> got = ids(w.plan("m0"));
    CHECK_EQ(got, (std::vector<std::string>{"m8", "m7", "m6", "m5", "m4", "m3", "m2", "m1", "m0"}));
}

TEST(requirements_cycle) {
    World w({mod("a", {"b"}), mod("b", {"a"})});
    // a's walk reaches b at depth 1, whose walk reaches a again: each goes in once (the Java's order.contains), and the
    // cycle stops at depth 8 at the latest
    const std::vector<std::string> got = ids(w.plan("a"));
    CHECK_EQ(got.size(), (size_t)2);
    CHECK((got == std::vector<std::string>{"b", "a"}) || (got == std::vector<std::string>{"a", "b"}));
}

TEST(requirements_unknown_id_skipped) {   // a requirement no catalog lists is not queued (byId null)
    World w({mod("a", {"zz"})});
    CHECK_EQ(ids(w.plan("a")), (std::vector<std::string>{"a"}));
}

TEST(installed_requirement_skipped) {
    World w({mod("a", {"b"}), mod("b")});
    w.cat.mark_installed(*w.cat.by_id("b"), "Mod b.iro");
    CHECK_EQ(ids(w.plan("a")), (std::vector<std::string>{"a"}));
}

TEST(batch_skips_installed_and_pending) {
    CatalogMod up = mod("up");
    World w({mod("a", {"inst"}), mod("inst"), mod("busy"), up, mod("fresh")});
    w.cat.mark_installed(*w.cat.by_id("inst"), "Mod inst.iro");   // installed, no update
    w.cat.mark_installed(*w.cat.by_id("up"), "Mod up.iro");
    w.cat.mods[3].version = 2;                                      // "up": an update is out
    w.cat.mods[3].version_text = "2";
    CHECK(w.cat.update_available(*w.cat.by_id("up")));

    // "busy" is in the queue: the fake installer holds it RUNNING until the queue shuts down
    std::atomic<bool> started{false};
    DownloadQueue q(w.p, w.cat,
                    [&](const std::string &, const std::string &, const std::vector<std::string> &, long long, Transfer &t) {
                        started = true;
                        while (!t.cancel) std::this_thread::sleep_for(std::chrono::milliseconds(2));
                        ModDownloader::Result r;
                        r.error = t.pausing ? ModDownloader::PAUSED : ModDownloader::CANCELLED;
                        return r;
                    },
                    [](const CatalogMod &, const std::string &, bool) {});
    q.add({w.cat.by_id("busy")}, false);
    for (int i = 0; i < 1500 && !started; i++) std::this_thread::sleep_for(std::chrono::milliseconds(2));
    CHECK(started);

    const std::vector<const CatalogMod *> wanted = {w.cat.by_id("a"), w.cat.by_id("inst"), w.cat.by_id("busy"),
                                                    w.cat.by_id("up"), w.cat.by_id("fresh")};
    CHECK_EQ(ids(install_batch(w.cat, q, wanted)), (std::vector<std::string>{"a", "up", "fresh"}));
    // the requirements come first, in the batch too (installMods walks each wanted mod with addWithRequirements)
    World w2({mod("x", {"y"}), mod("y")});
    DownloadQueue q2(w2.p, w2.cat,
                     [](const std::string &, const std::string &, const std::vector<std::string> &, long long, Transfer &) {
                         return ModDownloader::Result();
                     },
                     [](const CatalogMod &, const std::string &, bool) {});
    CHECK_EQ(ids(install_batch(w2.cat, q2, {w2.cat.by_id("x"), w2.cat.by_id("y")})), (std::vector<std::string>{"y", "x"}));
    q.shutdown();
    q2.shutdown();
}

TEST(link_kind_message) {   // ModDownloader.install's text (ModDownloader.java:112, host :464-469) for the last link
    CatalogMod mega = mod("m");
    mega.links = {"iros://mega/abc#key"};
    CHECK_EQ(link_kind_message(mega), std::string("this mod's download needs a browser (Mega)"));
    CatalogMod ext = mod("e");
    ext.links = {"iros://ExternalUrl/https$x.org/page"};
    CHECK_EQ(link_kind_message(ext), std::string("this mod's download needs a browser (externalurl)"));
    CatalogMod mixed = mega;
    mixed.links.push_back("iros://Url/https$x.org/m.iro");
    CHECK_EQ(link_kind_message(mixed), std::string());
    CatalogMod none = mod("n");
    none.links.clear();   // no link at all: the Java's browserOnly starts false (!links.isEmpty(), :1544)
    CHECK_EQ(link_kind_message(none), std::string());
    CHECK_EQ(link_kind_message(mod("u")), std::string());
}

// Review Important 2: the mod-info cache is in memory only, so at every launcher start an installed mod's Forbid entries
// are unknown until its info is read. install_warnings refuses to answer from that cold cache; after ModLibrary::warm it
// gives the serious warning. A synthetic folder mod (a mod.xml only).
TEST(install_warnings_never_from_a_cold_cache) {
    World w({mod("c1")});
    std::string e;
    make_dirs(w.p.mods() + "/forbidder");
    CHECK(write_atomic(w.p.mods() + "/forbidder/mod.xml",
                       "<ModInfo><ID>h1</ID><Name>H</Name><Compatibility><Forbid ModID=\"c1\">why</Forbid></Compatibility>"
                       "</ModInfo>", &e));
    CHECK(write_atomic(w.p.mods() + "/profile.xml", "<Profile>\n  <Mod Path=\"forbidder\" Enabled=\"true\"/>\n</Profile>\n", &e));
    const std::vector<const CatalogMod *> batch = {w.cat.by_id("c1")};
    std::vector<ConflictChecker::Warning> warn = {ConflictChecker::Warning{}};
    ModLibrary cold(w.p);
    CHECK(!install_warnings(w.cat, cold, batch, &warn));   // cold: no answer (the caller warms, then asks again)
    CHECK(warn.empty());
    ModLibrary warmer(w.p);
    warmer.warm();
    ModLibrary lib(w.p);
    CHECK(install_warnings(w.cat, lib, batch, &warn));
    CHECK_EQ(warn.size(), (size_t)1);
    if (!warn.empty()) {
        CHECK_EQ(warn[0].text, std::string("H says it does not work with Mod c1: why"));
        CHECK(warn[0].serious);
    }
}

// U2 (Task 15 Minor 6): the toast after an Install counts the mods the queue took, not those already waiting or running
// there (an Install pressed again while its confirm was open, or a requirement queued since the batch was made)
TEST(test_enqueue_toast_counts_added_only) {
    World w({mod("a"), mod("b"), mod("c")});
    std::atomic<bool> started{false};
    DownloadQueue q(w.p, w.cat,
                    [&](const std::string &, const std::string &, const std::vector<std::string> &, long long, Transfer &t) {
                        started = true;
                        while (!t.cancel) std::this_thread::sleep_for(std::chrono::milliseconds(2));
                        ModDownloader::Result r;
                        r.error = t.pausing ? ModDownloader::PAUSED : ModDownloader::CANCELLED;
                        return r;
                    },
                    [](const CatalogMod &, const std::string &, bool) {});
    CHECK_EQ(enqueue(w.cat, q, {"a"}), 1);   // a runs (the fake holds it), then b waits
    for (int i = 0; i < 1500 && !started; i++) std::this_thread::sleep_for(std::chrono::milliseconds(2));
    CHECK(started);
    CHECK_EQ(enqueue(w.cat, q, {"b"}), 1);
    CHECK_EQ(enqueue(w.cat, q, {"a", "b", "c", "gone"}), 1);   // only c is new; "gone" is in no catalog
    CHECK_EQ(q.snapshot().size(), (size_t)3);
    CHECK_EQ(enqueue(w.cat, q, {"a", "b"}), 0);
    CHECK_EQ(enqueue_toast(0), std::string());
    CHECK_EQ(enqueue_toast(1), std::string("Added to Downloads"));
    CHECK_EQ(enqueue_toast(2), std::string("2 mods added to Downloads"));
    q.shutdown();
}

// U3 (Task 15 minor): a mod page whose conflict check has no answer (an installed mod's info not cached) shows
// "Checking…" while its warm-up is to come or runs; once that ended with a mod still not cached (its file changed while it
// was read), it says the conflicts could not be checked, not "Checking…" for as long as the page is open
TEST(test_mod_page_conflict_check_finishes_when_uncached) {
    World w({mod("c1")});
    std::string e;
    make_dirs(w.p.mods() + "/forbidder");
    CHECK(write_atomic(w.p.mods() + "/forbidder/mod.xml",
                       "<ModInfo><ID>h1</ID><Name>H</Name><Compatibility><Forbid ModID=\"c1\">why</Forbid></Compatibility>"
                       "</ModInfo>", &e));
    CHECK(write_atomic(w.p.mods() + "/profile.xml", "<Profile>\n  <Mod Path=\"forbidder\" Enabled=\"true\"/>\n</Profile>\n", &e));
    const std::vector<const CatalogMod *> batch = {w.cat.by_id("c1")};
    std::vector<ConflictChecker::Warning> warn;
    std::string note;
    {
        ModLibrary lib(w.p);
        CHECK(!mod_page_conflicts(w.cat, lib, batch, PageWarm::NotAsked, &warn, &note));
        CHECK_EQ(note, std::string("Checking your installed mods for conflicts\xE2\x80\xA6"));
    }
    {
        ModLibrary lib(w.p);
        CHECK(!mod_page_conflicts(w.cat, lib, batch, PageWarm::Running, &warn, &note));
        CHECK_EQ(note, std::string("Checking your installed mods for conflicts\xE2\x80\xA6"));
    }
    ModLibrary warmer(w.p);
    warmer.warm();
    // the mod's file changed after the warm-up read it: its stamp no longer matches, so it is not cached again
    CHECK(write_atomic(w.p.mods() + "/forbidder/mod.xml",
                       "<ModInfo><ID>h1</ID><Name>H2</Name><Compatibility><Forbid ModID=\"c1\">why not</Forbid>"
                       "</Compatibility></ModInfo>", &e));
    {
        ModLibrary lib(w.p);
        CHECK(!mod_page_conflicts(w.cat, lib, batch, PageWarm::Ended, &warn, &note));
        CHECK_EQ(note, std::string("Conflicts could not be checked for this mod"));
        CHECK(warn.empty());
    }
    warmer.warm();   // read again (a later page's warm-up): the warnings, and no note
    {
        ModLibrary lib(w.p);
        CHECK(mod_page_conflicts(w.cat, lib, batch, PageWarm::Ended, &warn, &note));
        CHECK(note.empty());
        CHECK_EQ(warn.size(), (size_t)1);
    }
}
