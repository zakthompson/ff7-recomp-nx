// test_catalog.cpp: Task 6 of M4b: ModCatalog (subscriptions, 24 h cache, merge, search, latest/installed/updates,
// catalog_installed.json) and the preview cache, over the catalogs and pictures tests/launcher/make_catalog.py generates.
// No network: the Fetcher is a fake.
#include "check.hpp"

#include <cstdlib>
#include <map>

#include "fsutil.hpp"
#include "json.hpp"
#include "log.hpp"
#include "mod_catalog.hpp"

using namespace ff7l;
using ff7l_test::TempDir;

extern "C" int ff7l_test_rename(const char *a, const char *b) { return rename(a, b); }

static std::string data() { return std::getenv("FF7L_TEST_DATA") ? std::getenv("FF7L_TEST_DATA") : "build/launcher-test/data"; }
static std::string fx(const char *n) {
    bool ok = false;
    std::string s = read_file(data() + "/catalog/" + n, &ok);
    CHECK(ok);
    return s;
}
static const char *QHIMM = "https://github.com/tsunamods-codes/7th-Heaven-Catalogs/releases/download/canary/qhimm.xml";
static const char *SEGA = "https://github.com/tsunamods-codes/7th-Heaven-Catalogs/releases/download/canary/sega.xml";

struct Fake {
    std::map<std::string, std::string> body;   // url -> body
    std::map<std::string, std::string> fail;   // url -> error
    int calls = 0;
    std::vector<std::string> urls;
    Fetcher f() {
        return [this](const std::string &url, std::string &out, std::string *err) {
            calls++;
            urls.push_back(url);
            auto e = fail.find(url);
            if (e != fail.end()) { if (err) *err = e->second; return false; }
            auto b = body.find(url);
            if (b == body.end()) { if (err) *err = "HTTP 404"; return false; }
            out = b->second;
            return true;
        };
    }
};
static const CatalogMod *find(const ModCatalog &c, const std::string &id) { return c.by_id(id); }
static std::vector<std::string> ids(const std::vector<const CatalogMod *> &v) {
    std::vector<std::string> o;
    for (auto *m : v) o.push_back(m->id);
    return o;
}

static void two_catalogs(Fake &fk) {
    fk.body[QHIMM] = fx("a.xml");
    fk.body[SEGA] = fx("b.xml");
}

TEST(parse_root_refused) {
    std::vector<CatalogMod> out;
    std::string err;
    CHECK(!ModCatalog::parse(fx("root.xml"), "X", out, &err));
    CHECK_EQ(err, "not a 7th Heaven catalog");
    CHECK(out.empty());
    CHECK(!ModCatalog::parse(fx("broken.xml"), "X", out, &err));
    CHECK(!err.empty());
}

TEST(parse_fields) {
    std::vector<CatalogMod> out;
    std::string err;
    CHECK(ModCatalog::parse(fx("a.xml"), "Qhimm Catalog", out, &err));
    CHECK_EQ(out.size(), (size_t)9);   // the empty ID is skipped; the <Mod> inside a Requirement is not a catalog mod
    for (const CatalogMod &m : out) CHECK(m.id.rfind("decoy", 0) != 0 && !m.id.empty());
    const CatalogMod &c = out[0];
    CHECK_EQ(c.id, "AAAA0001");
    CHECK_EQ(c.name, "Cloud Tifa Pack");
    CHECK_EQ(c.author, "Ann");
    CHECK_EQ(c.category, "Field Models");
    CHECK_EQ(c.description, "Models for Cloud and Tifa");
    CHECK_EQ(c.info_link, "https://example.test/info");
    CHECK_EQ(c.catalog, "Qhimm Catalog");
    CHECK_EQ(c.meta_version, 2.0);
    CHECK_EQ(c.tags, (std::vector<std::string>{"party", "hd"}));
    CHECK_EQ(c.links.size(), (size_t)2);
    CHECK_EQ(c.links[1], "iros://GDrive/abc123");
    CHECK_EQ(c.requirements.size(), (size_t)1);
    CHECK_EQ(c.requirements[0].first, "BBBB0001");
    CHECK_EQ(c.requirements[0].second, "Needs the base pack");
    CHECK_EQ(c.version_text, "1,5");
    CHECK_EQ(c.version, 1.5);
    CHECK_EQ(c.release_date, "2024-05-01T10:00:00Z");
    CHECK_EQ(c.release_notes, "First release");
    CHECK_EQ(c.preview, "https://example.test/p.png");
    CHECK_EQ(c.size_kb, 2048LL);
    CHECK_EQ(out[2].name, "AAAA0003");   // no Name: the ID
    CHECK_EQ(ModCatalog::number("1,5"), 1.5);
    CHECK_EQ(ModCatalog::number(" 2.25 "), 2.25);
    CHECK_EQ(ModCatalog::number("x"), 0.0);
    CHECK_EQ(ModCatalog::number(""), 0.0);
    CHECK_EQ(ModCatalog::number("1.5f"), 1.5);
    CHECK_EQ(ModCatalog::number("nan"), 0.0);
}

TEST(merge_version_then_meta) {
    TempDir t;
    Fake fk;
    two_catalogs(fk);
    ModCatalog c(Paths{t.path()}, fk.f());
    CHECK_EQ(c.refresh(true, 1000), "");
    CHECK_EQ(c.mods.size(), (size_t)10);
    CHECK_EQ(find(c, "SAME0001")->name, "Shared Mod (new)");     // higher Version wins
    CHECK_EQ(find(c, "SAME0001")->catalog, "Sega Catalog");
    CHECK_EQ(find(c, "SAME0002")->name, "Shared Meta (meta)");   // equal Versions: higher MetaVersion
    CHECK_EQ(find(c, "SAME0003")->name, "Shared Low");           // the other catalog is older
    CHECK_EQ(find(c, "same0003")->id, "SAME0003");               // by_id ignores case
    CHECK(find(c, "nope") == nullptr);
    std::vector<std::string> names;
    for (auto &m : c.mods) names.push_back(m.name);
    CHECK_EQ(names, (std::vector<std::string>{"AAAA0003", "alpha first", "Base Pack", "Beta nocat", "Cloud Tifa Pack", "Old Mod",
                                              "Shared Low", "Shared Meta (meta)", "Shared Mod (new)", "Tifa Battle Models"}));
    CHECK_EQ(c.subs[0].count, 9);
    CHECK_EQ(c.subs[1].count, 4);
}

TEST(refresh_24h_cache) {
    TempDir t;
    Fake fk;
    two_catalogs(fk);
    const long long H = 3600LL * 1000;
    {
        ModCatalog c(Paths{t.path()}, fk.f());
        CHECK_EQ(c.refresh(false, 100 * H), "");
        CHECK_EQ(fk.calls, 2);
        CHECK(is_file(t.at("catalogs/Qhimm_Catalog.xml")));
        CHECK(is_file(t.at("catalogs/Sega_Catalog.xml")));
        CHECK(!is_file(t.at("catalogs/Qhimm_Catalog.xml.part")));
        CHECK_EQ(c.refresh(false, 100 * H + 23 * H), "");   // under 24 h: nothing fetched
        CHECK_EQ(fk.calls, 2);
        CHECK_EQ(c.mods.size(), (size_t)10);                // but the list is rebuilt
        CHECK_EQ(c.refresh(true, 100 * H + 23 * H), "");    // force
        CHECK_EQ(fk.calls, 4);
        CHECK_EQ(fk.urls[0], QHIMM);                        // the iros:// link, resolved
        CHECK_EQ(c.refresh(false, 100 * H + 23 * H + 24 * H + 1), "");   // a day on
        CHECK_EQ(fk.calls, 6);
    }
    {   // a fetch error keeps the old cache
        ModCatalog c(Paths{t.path()}, fk.f());   // subscriptions.json carries lastCheck
        c.rebuild();
        CHECK_EQ(c.mods.size(), (size_t)10);
        fk.fail[QHIMM] = "HTTP 503";
        const std::string r = c.refresh(true, 500 * H);
        CHECK_EQ(r, "Qhimm Catalog: HTTP 503");
        CHECK_EQ(c.subs[0].error, "HTTP 503");
        CHECK_EQ(c.mods.size(), (size_t)10);
        CHECK_EQ(fk.body[QHIMM], read_file(t.at("catalogs/Qhimm_Catalog.xml")));
        // a catalog that does not parse never replaces the cache
        fk.fail.clear();
        fk.body[QHIMM] = fx("root.xml");
        CHECK_EQ(c.refresh(true, 600 * H), "Qhimm Catalog: not a 7th Heaven catalog");
        CHECK_EQ(read_file(t.at("catalogs/Qhimm_Catalog.xml")), fx("a.xml"));
        CHECK(!is_file(t.at("catalogs/Qhimm_Catalog.xml.part")));
        CHECK_EQ(c.mods.size(), (size_t)10);
        // the error survives a restart
        ModCatalog d(Paths{t.path()}, fk.f());
        CHECK_EQ(d.subs[0].error, "not a 7th Heaven catalog");
        fk.body[QHIMM] = fx("a.xml");
        CHECK_EQ(c.refresh(true, 700 * H), "");
        CHECK_EQ(c.subs[0].error, "");
    }
}

TEST(subscriptions) {
    TempDir t;
    Fake fk;
    ModCatalog c(Paths{t.path()}, fk.f());
    CHECK_EQ(c.subs.size(), (size_t)2);
    CHECK_EQ(c.subs[0].name, "Qhimm Catalog");
    CHECK_EQ(c.subs[1].name, "Sega Catalog");
    CHECK_EQ(c.add_subscription("ftp://x", ""), "not a catalog link (iros://Url/... or https://...)");
    CHECK_EQ(c.add_subscription("https://cats.example.org/x/my.xml", ""), "");
    CHECK_EQ(c.subs.size(), (size_t)3);
    CHECK_EQ(c.subs[2].name, "cats.example.org");   // the host
    CHECK_EQ(c.add_subscription("iros://Url/https$cats.example.org/x/my.xml", "Other"), "already subscribed: cats.example.org");
    CHECK_EQ(c.add_subscription(" iros://Url/https$other.example.org/y.xml ", " Mine "), "");
    CHECK_EQ(c.subs[3].name, "Mine");
    CHECK_EQ(c.subs[3].url, "iros://Url/https$other.example.org/y.xml");
    // a restart keeps them; a default cannot be removed; a custom one can, with its cache
    ModCatalog d(Paths{t.path()}, fk.f());
    CHECK_EQ(d.subs.size(), (size_t)4);
    write_atomic(t.at("catalogs/Mine.xml"), "<Catalog/>", nullptr);
    CHECK(!d.remove_subscription("iros://Url/https$github.com/tsunamods-codes/7th-Heaven-Catalogs/releases/download/canary/qhimm.xml"));
    CHECK_EQ(d.subs.size(), (size_t)4);
    CHECK(d.remove_subscription("iros://Url/https$other.example.org/y.xml"));
    CHECK(!is_file(t.at("catalogs/Mine.xml")));
    CHECK(!d.remove_subscription("https://nowhere.example.org/"));
    CHECK_EQ(d.subs.size(), (size_t)3);
    // the defaults come back when the file lacks them, at their built-in address
    CHECK(write_atomic(t.at("catalogs/subscriptions.json"),
                       R"([{"name":"qhimm catalog","url":"https://old.example/x.xml","lastCheck":5,"count":3,"error":"boom"},)"
                       R"({"name":"Mine","url":"https://m.example/m.xml"}])", nullptr));
    ModCatalog e(Paths{t.path()}, fk.f());
    CHECK_EQ(e.subs.size(), (size_t)3);
    CHECK_EQ(e.subs[0].name, "qhimm catalog");
    CHECK_EQ(e.subs[0].url, ModCatalog::defaults()[0].url);
    CHECK_EQ(e.subs[0].last_check, 5LL);
    CHECK_EQ(e.subs[0].error, "boom");
    CHECK_EQ(e.subs[1].name, "Mine");
    CHECK_EQ(e.subs[2].name, "Sega Catalog");
    // an unreadable file: defaults only
    CHECK(write_atomic(t.at("catalogs/subscriptions.json"), "{{{", nullptr));
    ModCatalog f(Paths{t.path()}, fk.f());
    CHECK_EQ(f.subs.size(), (size_t)2);
}

TEST(defaults_match_res_file) {
    // src/launcher/res/catalogs.txt (romfs) and the core's constants are the same two lines
    std::string here = __FILE__;
    here = here.substr(0, here.rfind('/')) + "/../../src/launcher/res/catalogs.txt";
    bool ok = false;
    const std::string txt = read_file(here, &ok);
    CHECK(ok);
    std::string want;
    for (const Subscription &s : ModCatalog::defaults()) want += s.name + "\t" + s.url + "\n";
    CHECK_EQ(txt, want);
    CHECK_EQ(ModCatalog::categories().size(), (size_t)14);
}

static CatalogMod mk(const std::string &id, const std::string &ver) {
    CatalogMod m;
    m.id = id;
    m.name = id;
    m.version_text = ver;
    m.version = ModCatalog::number(ver);
    return m;
}

TEST(installed_and_updates) {
    TempDir t;
    Fake fk;
    two_catalogs(fk);
    ModCatalog c(Paths{t.path()}, fk.f());
    c.refresh(true, 1000);
    const CatalogMod *tifa = find(c, "AAAA0002");    // 2.0
    const CatalogMod *shared = find(c, "SAME0001");  // 1.1
    c.mark_installed(*tifa, "Tifa.iro");
    CatalogMod older = *shared;
    older.version_text = "1.0";
    older.version = 1.0;
    c.mark_installed(older, "Shared.iro");
    const nlohmann::json j = nlohmann::json::parse(read_file(t.at("mods/catalog_installed.json")));
    CHECK_EQ(j["AAAA0002"]["file"].get<std::string>(), "Tifa.iro");
    CHECK_EQ(j["AAAA0002"]["version"].get<std::string>(), "2.0");
    CHECK_EQ(j["AAAA0002"]["name"].get<std::string>(), "Tifa Battle Models");
    CHECK_EQ(j.size(), (size_t)2);
    CHECK(!is_file(t.at("mods/catalog_installed.json.part")));
    CHECK(!c.update_available(*tifa));
    CHECK(c.update_available(*shared));    // catalog 1.1 > installed 1.0
    CHECK_EQ(ids(c.updates()), (std::vector<std::string>{"same0001"}));   // Sega's spelling of the id
    CHECK_EQ(ids(c.installed()), (std::vector<std::string>{"same0001", "AAAA0002"}));   // sorted by name: Shared Mod, Tifa
    CHECK(!c.update_available(*find(c, "AAAA0001")));   // not installed
    CHECK(c.installed_of(*find(c, "AAAA0001")) == nullptr);
    CHECK_EQ(c.installed_of(*tifa)->file, "Tifa.iro");
    // the CatalogView ConflictChecker uses
    CatalogView v = c.view();
    CHECK(v.installed_by_file("tifa.IRO") == tifa);   // file names compare ignoring case; it is the catalog's own mod
    CHECK(v.installed_by_file("Nope.iro") == nullptr);
    CHECK(v.by_id("aaaa0002") == tifa);
    CHECK_EQ(v.all().size(), c.mods.size());
    CHECK_EQ(v.installed_file("AAAA0002"), "Tifa.iro");
    CHECK_EQ(v.installed_file("AAAA0001"), "");
    CHECK_EQ(c.installed_entry_by_file("Shared.iro")->version, "1.0");
    // a restart reads it back
    ModCatalog d(Paths{t.path()}, fk.f());
    d.refresh(false, 2000);
    CHECK(d.installed_of(*d.by_id("SAME0001")) != nullptr);
    CHECK(d.update_available(*d.by_id("SAME0001")));
    // an installed mod that left every catalog: no catalog mod for its file
    CatalogMod gone = mk("GONE0001", "1.0");
    d.mark_installed(gone, "Gone.iro");
    CHECK(d.installed_by_file("Gone.iro") == nullptr);
    CHECK(d.installed_entry_by_file("Gone.iro") != nullptr);
    // prune drops entries whose library file is gone; forget drops one by file
    d.prune({"Tifa.iro", "Shared.iro"});
    CHECK(d.installed_entry_by_file("Gone.iro") == nullptr);
    CHECK(d.installed_entry_by_file("Tifa.iro") != nullptr);
    d.forget("shared.iro");
    CHECK(d.installed_entry_by_file("Shared.iro") == nullptr);
    CHECK_EQ(nlohmann::json::parse(read_file(t.at("mods/catalog_installed.json"))).size(), (size_t)1);
    // an unreadable file is an empty set
    write_atomic(t.at("mods/catalog_installed.json"), "[1,", nullptr);
    ModCatalog e(Paths{t.path()}, fk.f());
    CHECK(e.installed().empty());
}

TEST(search_words_all_fields) {
    TempDir t;
    Fake fk;
    two_catalogs(fk);
    ModCatalog c(Paths{t.path()}, fk.f());
    c.refresh(true, 1000);
    CHECK_EQ(ids(c.search("cloud tifa", "")), (std::vector<std::string>{"AAAA0001"}));    // both words: Tifa Battle lacks cloud
    CHECK_EQ(ids(c.search("TIFA", "")), (std::vector<std::string>{"AAAA0001", "AAAA0002"}));
    CHECK_EQ(ids(c.search("tifa", "battle models")), (std::vector<std::string>{"AAAA0002"}));   // a category filter narrows it
    CHECK(c.search("tifa", "Gameplay").empty());
    CHECK_EQ(ids(c.search("ann", "")), (std::vector<std::string>{"AAAA0001"}));          // author
    CHECK_EQ(ids(c.search("party", "")), (std::vector<std::string>{"AAAA0001"}));        // a tag
    CHECK_EQ(ids(c.search("hd  party", "")), (std::vector<std::string>{"AAAA0001"}));    // runs of blanks
    CHECK_EQ(ids(c.search("field models", "")), (std::vector<std::string>{"AAAA0001"}));   // category text
    CHECK_EQ(ids(c.search("nameless", "")), (std::vector<std::string>{"AAAA0003"}));     // description
    CHECK_EQ(c.search("", "").size(), c.mods.size());
    CHECK_EQ(c.search("  ", "").size(), c.mods.size());
    CHECK(c.search("cloud zzzz", "").empty());
}

TEST(latest_newest_first) {
    CHECK_EQ(ModCatalog::date_key("2024-05-01T10:00:00Z"), "2024-05-01T10:00:00");
    CHECK_EQ(ModCatalog::date_key(" 2024-05-01 "), "2024-05-01");
    CHECK_EQ(ModCatalog::date_key("not a date"), "");
    CHECK_EQ(ModCatalog::date_key("2024-5-1"), "");
    CHECK_EQ(ModCatalog::date_key(""), "");
    TempDir t;
    Fake fk;
    two_catalogs(fk);
    ModCatalog c(Paths{t.path()}, fk.f());
    c.refresh(true, 1000);
    const auto l = c.latest();
    CHECK_EQ(l.size(), c.mods.size());
    CHECK_EQ(l[0]->id, "AAAA0002");   // 2024-06-15
    CHECK_EQ(l[1]->id, "AAAA0001");   // 2024-05-01
    // the undated and malformed ones come last, in name order (a stable sort)
    CHECK_EQ(l[2]->id, "AAAA0003");
    CHECK_EQ(l.back()->id, "same0001");
}

TEST(category_counts) {
    TempDir t;
    Fake fk;
    two_catalogs(fk);
    ModCatalog c(Paths{t.path()}, fk.f());
    c.refresh(true, 1000);
    const auto cc = c.category_counts();
    int sum = 0;
    for (auto &kv : cc) sum += kv.second;
    CHECK_EQ((size_t)sum, c.mods.size());
    CHECK_EQ(cc.front().first, "Miscellaneous");
    CHECK_EQ(cc.front().second, 1);
    bool gameplay = false, other = false, none = false;
    for (auto &kv : cc) {
        if (kv.first == "Gameplay") gameplay = kv.second == 4;   // AAAA0003 + three shared
        if (kv.first == "Zzz Unlisted") other = kv.second == 1;
        if (kv.first.empty()) none = kv.second == 1;
    }
    CHECK(gameplay);
    CHECK(other);
    CHECK(none);
    CHECK(cc.back().first.empty() == false || cc.size() > 1);
}

TEST(cache_name_rule) {
    CHECK_EQ(ModCatalog::cache_name("Qhimm Catalog"), "Qhimm_Catalog.xml");
    CHECK_EQ(ModCatalog::cache_name("a/b:c*d"), "a_b_c_d.xml");
    CHECK_EQ(ModCatalog::cache_name("  "), "mod.xml");
    CHECK_EQ(ModCatalog::cache_name(std::string(200, 'x')), std::string(80, 'x') + ".xml");
}

TEST(resolve_link_forms) {
    CHECK_EQ(resolve_link("https://a.example/x y.xml"), "https://a.example/x%20y.xml");
    CHECK_EQ(resolve_link("iros://Url/https$a.example/p[1]&amp;q"), "https://a.example/p%5B1%5D&q");
    CHECK_EQ(resolve_link("iros://Url/https://a.example/p"), "https://a.example/p");
    CHECK_EQ(resolve_link("iros://Url/a.example/p"), "https://a.example/p");
    CHECK_EQ(resolve_link("iros://GDrive/XYZ"), "https://docs.google.com/uc?id=XYZ&export=download");
    CHECK_EQ(resolve_link("iros://ExternalUrl/foo"), "");
    CHECK_EQ(resolve_link("ftp://x"), "");
}

TEST(preview_file_name) {
    TempDir t;
    PreviewCache pc(Paths{t.path()}, nullptr);
    const std::string f = pc.file_for("abc");
    CHECK_EQ(f, t.at("catalogs/previews/17862.img"));   // Java: Integer.toHexString("abc".hashCode())
    CHECK_EQ(PreviewCache::java_hash_hex(""), "0");
    CHECK_EQ(PreviewCache::java_hash_hex("Hello World"), "cc969a84");   // "Hello World".hashCode() = -862545276
}

TEST(preview_fetch) {
    TempDir t;
    Fake fk;
    fk.body["https://example.test/p.png"] = fx("wide1600.png");
    PreviewCache pc(Paths{t.path()}, fk.f());
    std::string err;
    CHECK(pc.fetch("https://example.test/p.png", &err));
    CHECK_EQ(fk.calls, 1);
    CHECK_EQ(read_file(pc.file_for("https://example.test/p.png")), fx("wide1600.png"));
    CHECK(pc.fetch("https://example.test/p.png", &err));   // present: no second fetch
    CHECK_EQ(fk.calls, 1);
    CHECK(!pc.fetch("https://example.test/missing.png", &err));
    CHECK_EQ(err, "HTTP 404");
    CHECK(!is_file(pc.file_for("https://example.test/missing.png")));
    fk.body["https://example.test/empty.png"] = "";
    CHECK(!pc.fetch("https://example.test/empty.png", &err));
}

TEST(preview_decode_halves) {
    TempDir t;
    const std::string wide = t.at("w.img"), narrow = t.at("n.img"), junk = t.at("j.img");
    write_atomic(wide, fx("wide4000.png"), nullptr);
    write_atomic(narrow, fx("wide1600.png"), nullptr);
    write_atomic(junk, fx("notpng.bin"), nullptr);
    Rgba r;
    CHECK(PreviewCache::decode(wide, 1600, r));
    // 4000/2 = 2000 is over 1600 and 4000/4 = 1000 is not: the sample is 4
    CHECK_EQ(r.w, 1000);
    CHECK_EQ(r.h, 4);
    CHECK_EQ(r.px.size(), (size_t)1000 * 4 * 4);
    CHECK_EQ((int)r.px[3], 255);
    CHECK_EQ((int)r.px[1], 40);
    CHECK((int)r.px[(999) * 4] > 240);   // the gradient's far end survives the averaging
    Rgba n;
    CHECK(PreviewCache::decode(narrow, 1600, n));   // 1600 wide is not scaled
    CHECK_EQ(n.w, 1600);
    CHECK_EQ(n.h, 8);
    Rgba q;
    CHECK(PreviewCache::decode(narrow, 500, q));    // 1600 -> 800 -> 400 (sample 4)
    CHECK_EQ(q.w, 400);
    CHECK_EQ(q.h, 2);
    Rgba bad;
    CHECK(!PreviewCache::decode(junk, 1600, bad));
    CHECK(!PreviewCache::decode(t.at("absent.img"), 1600, bad));
}

// ---- fix round 1 -------------------------------------------------------------------------------------------------------

static std::vector<std::string> g_lines;
static void hook(const char *l) { g_lines.push_back(l); }
static bool logged(const char *needle) {
    for (const std::string &l : g_lines) if (l.find(needle) != std::string::npos) return true;
    return false;
}

TEST(failed_saves_are_logged) {
    TempDir t;
    Fake fk;
    two_catalogs(fk);
    ModCatalog c(Paths{t.path()}, fk.f());
    set_log_hook_for_tests(hook);
    g_lines.clear();
    // a folder where the file belongs: write_atomic's rename cannot replace it
    make_dirs(t.at("catalogs/subscriptions.json/x"));
    std::string err;
    CHECK(!c.save_subs(&err));
    CHECK(!err.empty());
    CHECK(logged("launcher: cannot save subscriptions.json: "));
    CHECK(logged(err.c_str()));   // the reason is in the line
    g_lines.clear();
    make_dirs(t.at("mods/catalog_installed.json/x"));
    CHECK(!c.save_installed(&err));
    CHECK(logged("launcher: cannot save catalog_installed.json: "));
    g_lines.clear();
    c.mark_installed(mk("ID1", "1.0"), "A.iro");   // the silent callers log too
    CHECK(logged("launcher: cannot save catalog_installed.json: "));
    g_lines.clear();
    make_dirs(t.at("catalogs/Qhimm_Catalog.xml/x"));
    const std::string r = c.refresh(true, 1000);
    CHECK(r.find("Qhimm Catalog: cannot write the cache") == 0);
    CHECK(logged("launcher: cannot write the catalog cache "));
    CHECK(logged("launcher: catalog problem: Qhimm Catalog: cannot write the cache"));
    set_log_hook_for_tests(nullptr);
}

TEST(preview_link_fails_closed) {
    TempDir t;
    Fake fk;
    fk.body["HTTP://example.test/up.png"] = fx("wide1600.png");
    fk.body["ftp://x"] = fx("wide1600.png");
    fk.body["file:///x"] = fx("wide1600.png");
    PreviewCache pc(Paths{t.path()}, fk.f());
    std::string err;
    CHECK(!pc.fetch("ftp://x", &err));
    CHECK_EQ(err, "not a picture link");
    CHECK(!pc.fetch("file:///x", &err));
    CHECK_EQ(err, "not a picture link");
    CHECK(!pc.fetch("iros://ExternalUrl/foo", &err));
    CHECK_EQ(err, "not a picture link");
    CHECK_EQ(fk.calls, 0);   // never reached the fetcher
    CHECK(pc.fetch("HTTP://example.test/up.png", &err));   // plain http(s) is kept, case-insensitively
    CHECK_EQ(fk.calls, 1);
}

TEST(preview_size_caps) {
    TempDir t;
    Fake fk;
    fk.body["https://example.test/big.png"] = std::string(16u * 1024 * 1024 + 1, 'x');
    PreviewCache pc(Paths{t.path()}, fk.f());
    std::string err;
    CHECK(!pc.fetch("https://example.test/big.png", &err));
    CHECK_EQ(err, "picture is over 16 MB");
    CHECK(!is_file(pc.file_for("https://example.test/big.png")));
    // a body over 16 MB already on disk is not decoded; neither is a picture over 16 MP
    write_atomic(t.at("big.img"), std::string(16u * 1024 * 1024 + 1, 'x'), nullptr);
    Rgba r;
    CHECK(!PreviewCache::decode(t.at("big.img"), 1600, r));
    write_atomic(t.at("huge.img"), fx("huge.png"), nullptr);
    CHECK(!PreviewCache::decode(t.at("huge.img"), 1600, r));
}

TEST(catalog_deep_nesting_and_size_cap) {
    const int N = 100000;
    std::string deep = "<Catalog><Mods><Mod><ID>deep</ID><Name>";
    for (int i = 0; i < N; i++) deep += "<x>a";
    for (int i = 0; i < N; i++) deep += "</x>";
    deep += "</Name></Mod></Mods>";
    for (int i = 0; i < N; i++) deep += "<y>";
    for (int i = 0; i < N; i++) deep += "</y>";
    deep += "</Catalog>";
    std::vector<CatalogMod> out;
    std::string err;
    CHECK(ModCatalog::parse(deep, "Deep", out, &err));   // no stack overflow under ASan
    CHECK_EQ(out.size(), (size_t)1);
    CHECK_EQ(out[0].id, "deep");
    CHECK_EQ(out[0].name.size(), (size_t)N);   // the text of every level, in order
    std::vector<CatalogMod> none;
    CHECK(!ModCatalog::parse(std::string(16u * 1024 * 1024 + 1, ' '), "Big", none, &err));
    CHECK_EQ(err, "catalog is over 16 MB");
}

TEST(subscriptions_json_huge_number) {
    TempDir t;
    Fake fk;
    CHECK(write_atomic(t.at("catalogs/subscriptions.json"),
                       R"([{"name":"Mine","url":"https://m.example/m.xml","lastCheck":1e300,"count":-1e300}])", nullptr));
    ModCatalog c(Paths{t.path()}, fk.f());   // no out-of-range cast
    CHECK_EQ(c.subs[0].last_check, 0LL);
    CHECK_EQ(c.subs[0].count, 0);
}
