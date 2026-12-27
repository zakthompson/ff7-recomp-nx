// test_mod_saves.cpp: whatever deletes a mod's files deletes no progress (src/mods/mods.h, "The player's saves"): a saveNN.ff7
// in the mod cache comes back to the player's saves, one in a mod that is a folder goes to save-trash. And the progress that
// comes back is in the lists of saves.
#include "check.hpp"
#include "../mods/write_iro.hpp"

#include <algorithm>
#include <functional>
#include <stdexcept>
#include <sys/stat.h>
#include <unistd.h>

#include "cache_refresh.hpp"
#include "cancel.hpp"
#include "fsutil.hpp"
#include "mod_catalog.hpp"
#include "mod_downloader.hpp"
#include "mod_library.hpp"
#include "mod_trim.hpp"
#include "mods.h"
#include "paths.hpp"
#include "play.hpp"
#include "psx_saves.hpp"
#include "save_files.hpp"
#include "settings.hpp"
#include "uninstall.hpp"

using namespace ff7l;
using ff7l_test::TempDir;
using Names = std::vector<std::string>;

extern "C" int ff7l_test_rename(const char *a, const char *b) { return rename(a, b); }

static void put(const std::string &p, const std::string &s) { std::string e; CHECK(write_atomic(p, s, &e)); }

static std::string g_fail;   // the steps on a save file that fail (mods.h ff7_mods_test_save_fault)
static int g_replaced;       // renames asked for where a file is: Horizon refuses these, and so does this
static int fault(const char *step, const char *path) {
    if ((!strcmp(step, "rename") || !strcmp(step, "place")) && file_size(path) >= 0) { g_replaced++; return 1; }
    return g_fail.find(step) != std::string::npos;
}

struct Fix {
    TempDir td;
    Paths p{td.path()};
    LauncherSettings s{p.config("launcher.json")};
    ModLibrary lib{p};
    std::string deep = p.modcache() + "/a.iro/opt/deep/Save03.ff7";
    Fix() {
        put(p.mods() + "/A.iro", "an archive");
        put(p.saves() + "/save03.ff7", "the player's own");
        CHECK(lib.load());
        fill();
        g_fail.clear();
        ff7_mods_test_save_fault(fault);
    }
    ~Fix() {
        ff7_mods_test_save_fault(nullptr);
        CHECK_EQ(g_replaced, 0);
        g_replaced = 0;
        reset_shutdown_for_tests();
    }
    void fill(const std::string &bytes = "progress") {
        put(deep, bytes);
        put(p.modcache() + "/a.iro/opt/deep/x.bin", "x");
        put(p.modcache() + "/a.iro/.ff7r-stamp", "a stamp");
    }
    // the progress of a mod's save 03 is a save of the player's (03 is taken, so 00), and their own as it was
    bool back() const {
        return list_dir(p.saves()) == Names{"save00.ff7", "save03.ff7"} && read_file(p.saves() + "/save00.ff7") == "progress" &&
               read_file(p.saves() + "/save03.ff7") == "the player's own" && !is_dir(p.trash());
    }
    bool in_trash() const {   // a folder mod's
        return list_dir(p.trash()) == Names{"mod-save03.ff7"} && read_file(p.trash() + "/mod-save03.ff7") == "progress" &&
               list_dir(p.saves()) == Names{"save03.ff7"} && read_file(p.saves() + "/save03.ff7") == "the player's own";
    }
    // A.iro as a real archive with that save, unpacked untouched beside the copy with progress of another
    void archive(const std::string &other = "") {
        write_iro(p.mods() + "/A.iro", {{"opt\\deep\\Save03.ff7", 0, "theirs"}, {"save05.ff7", 0, "untouched"}, {"x.txt", 0, other}});
        put(p.modcache() + "/a.iro/save05.ff7", "untouched");
        CHECK(lib.load());
    }
    void refresh() { CacheRefresh::refresh(p, s, lib, "kit"); }
};

TEST(clear_brings_progress_back) {
    Fix f;
    f.archive();
    CHECK(CacheRefresh::clear(f.p));
    CHECK(f.back() && !is_dir(f.p.modcache()));   // and the untouched one is deleted: the archive has it
    f.fill();   // the same bytes again: the player has them
    CHECK(CacheRefresh::clear(f.p));
    CHECK(f.back() && !is_dir(f.p.modcache()));
    // no number is free: save-trash, and not under the name that the launcher's own delete of a save replaces
    for (int n = 1; n < 10; n++) if (n != 3) put(f.p.saves() + "/save0" + std::to_string(n) + ".ff7", "mine");
    f.fill("more progress");
    put(f.p.cache("modfiles") + "/a.iro/save03.ff7", "and there");   // the menu's cache: the game never writes there
    CHECK(CacheRefresh::clear(f.p));
    CHECK_EQ(list_dir(f.p.trash()), (Names{"mod-save03-2.ff7", "mod-save03.ff7"}));
    CHECK(!is_dir(f.p.modcache()) && !is_dir(f.p.cache("modfiles")));
    std::string err;
    for (int i = 0; i < 2; i++) {
        CHECK(SaveFiles::remove(f.p.saves(), 4, f.p.trash(), &err));
        put(f.p.saves() + "/save03.ff7", "the player's own");
    }
    CHECK_EQ(read_file(f.p.trash() + "/mod-save03.ff7"), std::string("more progress"));
    CHECK_EQ(list_dir(f.p.trash()), (Names{"mod-save03-2.ff7", "mod-save03.ff7", "save03.ff7"}));
}

// It cannot be moved, or the save folder not be read: it stays, with the folders it is in; the rest goes. The next time it is back
TEST(clear_leaves_a_save_that_cannot_be_moved) {
    for (const char *steps : {"rename write", "look"}) {
        Fix f;
        g_fail = steps;
        CHECK(CacheRefresh::clear(f.p));
        CHECK_EQ(read_file(f.deep), std::string("progress"));
        CHECK_EQ(list_dir(f.p.modcache() + "/a.iro/opt/deep"), Names{"Save03.ff7"});
        CHECK_EQ(list_dir(f.p.modcache() + "/a.iro"), Names{"opt"});
        CHECK(list_dir(f.p.trash()).empty());
        g_fail = "rename";   // a whole copy, then the source
        CHECK(CacheRefresh::clear(f.p));
        CHECK(f.back() && !is_dir(f.p.modcache()));
    }
}

// The first start after the update, with "Clear it when the game closes" on: before any Play has looked at the copies
TEST(clear_on_start_brings_progress_back) {
    Fix f;
    f.archive();
    f.s.set_bool("modcache_clear_on_close", true);
    CacheRefresh::clear_on_start_if_set(f.p, f.s);
    CHECK(f.back() && list_dir(f.p.modcache()).empty());
}

TEST(a_mods_cache_folder_brings_progress_back) {
    Fix f;
    f.archive();
    CHECK(CacheRefresh::remove_mod_cache(f.p, "a.iro"));
    CHECK(f.back() && list_dir(f.p.modcache()).empty());
}

// The mod removed before the first Play: its untouched save is known for what it is while the archive is still there
TEST(uninstall_brings_progress_back) {
    for (bool movable : {true, false}) {
        Fix f;
        f.archive();
        ModCatalog cat(f.p, [](const std::string &, std::string &, std::string *) { return false; });
        std::string err;
        if (!movable) CHECK_EQ(::chmod(f.p.modcache().c_str(), 0555), 0);
        CHECK(uninstall(f.p, f.lib, cat, "A.iro", &err));
        CHECK_EQ(::chmod(f.p.modcache().c_str(), 0755), 0);
        CHECK(CacheRefresh::remove_set_aside(f.p) && CacheRefresh::clear(f.p));
        CHECK(f.back());
    }
}

// The mod updated, or trimmed, before the first Play
TEST(update_and_trim_bring_progress_back) {
    {
        Fix f;
        f.archive();
        f.s.set_bool("cache_refresh", true);
        f.refresh();
        ModDownloader dl(f.p);
        Transfer t;
        write_iro(f.p.downloads() + "/a.part", {{"y.txt", 0, "the new one has no save"}});
        CHECK_EQ(dl.place(f.p.downloads() + "/a.part", "A.iro", "A", t), std::string("A.iro"));
        CHECK(f.lib.load());
        f.refresh();
        CHECK(f.back() && !is_dir(f.p.modcache() + "/a.iro"));
    }
    {
        Fix f;
        write_iro(f.p.mods() + "/A.iro", {{"mod.xml", 0, "<ModInfo><ConfigOption><Type>Bool</Type><Default>0</Default><ID>O</ID></ConfigOption>"
            "<ModFolder Folder=\"on\"/><ModFolder Folder=\"opt\" ActiveWhen=\"O = 1\"/></ModInfo>"}, {"on\\a.bin", 0, "a"},
            {"opt\\deep\\Save03.ff7", 0, "theirs"}, {"opt\\save05.ff7", 0, "untouched"}});
        put(f.p.modcache() + "/a.iro/opt/save05.ff7", "untouched");
        const std::string r = run_trim(f.p.mods() + "/A.iro", {{"o", 0}}, f.p.mods(), true);
        CHECK(r.find("error") == std::string::npos && r.find("\"files\":2") != std::string::npos);
        CHECK(CacheRefresh::remove_mod_cache(f.p, "a.iro"));
        CHECK(f.back() && list_dir(f.p.modcache()).empty());
    }
}

TEST(refresh_brings_progress_back) {
    {   // the archive was replaced, not by the launcher
        Fix f;
        f.s.set_bool("cache_refresh", true);
        f.refresh();
        CHECK(read_file(f.deep) == "progress");
        put(f.p.mods() + "/A.iro", "another archive");
        f.refresh();
        CHECK(f.back() && !is_dir(f.p.modcache() + "/a.iro"));
    }
    {   // the mod cache in another format, and what an earlier stop left aside: of 0.2.1, which does not say whose it was
        Fix f;
        put(f.p.modcache() + "/.ff7r-removed-1/save03.ff7", "progress");
        f.s.set_int("modcache_format", CacheRefresh::kModCacheFormat + 1);
        f.refresh();
        CHECK(f.back() && list_dir(f.p.modcache()).empty());
    }
    {   // the same where nothing can be moved aside: emptied in its place
        Fix f;
        f.s.set_int("modcache_format", CacheRefresh::kModCacheFormat + 1);
        CHECK_EQ(::chmod(f.p.modcache().c_str(), 0555), 0);
        f.refresh();
        CHECK_EQ(::chmod(f.p.modcache().c_str(), 0755), 0);
        CHECK(f.back() && list_dir(f.p.modcache() + "/a.iro").empty());
    }
}

// The archive was taken off the card by hand, and the game's own prune has emptied its folder but for the save: every Play
// brings it back, whatever the settings are, and the mods are not loaded for it
TEST(refresh_brings_a_gone_mods_save_back) {
    Fix f;
    f.s.set_bool("cache_refresh", false);
    f.refresh();
    auto pruned = [&] {
        ::unlink((f.p.modcache() + "/a.iro/opt/deep/x.bin").c_str());
        ::unlink((f.p.modcache() + "/a.iro/.ff7r-stamp").c_str());
    };
    auto stays = [&] {
        f.refresh();
        return read_file(f.deep) == "progress" && list_dir(f.p.saves()) == Names{"save03.ff7"} && !is_dir(f.p.trash());
    };
    CHECK(f.lib.mods.size() == 1);
    f.lib.mods[0].enabled = false;
    pruned();
    CHECK(stays());             // the mod is there, and off
    f.lib.mods.clear();
    CHECK(stays());             // it is there, whatever the library could read
    CHECK_EQ(::rename((f.p.mods() + "/A.iro").c_str(), (f.p.mods() + "/A.iro.bak").c_str()), 0);
    CHECK(stays());             // as the trim, or a placement (.old), sets it aside
    CHECK_EQ(::unlink((f.p.mods() + "/A.iro.bak").c_str()), 0);
    for (Listed how : {Listed::Failed, Listed::Stopped}) {   // mods/ cannot be read, or not to its end
        set_dir_lister_for_tests([&f, how](const std::string &dir, const EachEntry &) {
            CHECK_EQ(dir, f.p.mods());
            return how;
        });
        CHECK(stays());
        set_dir_lister_for_tests(nullptr);
    }
    f.fill();
    CHECK(stays() && is_file(f.p.modcache() + "/a.iro/opt/deep/x.bin"));   // still full: the prune's work
    pruned();
    CacheRefresh::refresh(f.p, f.s, f.lib, "kit", nullptr, [] { return true; });
    CHECK_EQ(read_file(f.deep), std::string("progress"));   // skipped: the next Play
    f.refresh();
    CHECK(f.back() && list_dir(f.p.modcache()).empty());
}

// A mod that is a folder: the game wrote into its own file. Removed, replaced, or trimmed
TEST(folder_mods_keep_saves) {
    for (bool movable : {true, false}) {
        Fix f;
        put(f.p.mods() + "/Folder/mod.xml", "<ModInfo/>");
        put(f.p.mods() + "/Folder/sub/save03.ff7", "progress");
        CHECK(f.lib.load());
        remove_tree(f.p.modcache());
        if (!movable) put(f.p.modcache(), "a file in its way");
        ModCatalog cat(f.p, [](const std::string &, std::string &, std::string *) { return false; });
        std::string err;
        if (!movable) {   // nor can the save: then the mod stays too
            g_fail = "rename write";
            CHECK(!uninstall(f.p, f.lib, cat, "Folder", &err));
            CHECK_EQ(read_file(f.p.mods() + "/Folder/sub/save03.ff7"), std::string("progress"));
            g_fail.clear();
        }
        CHECK(uninstall(f.p, f.lib, cat, "Folder", &err));
        if (movable) CHECK(CacheRefresh::remove_set_aside(f.p));
        CHECK(f.in_trash() && !is_dir(f.p.mods() + "/Folder"));
    }
    for (bool movable : {true, false}) {   // the old copy a placement left
        Fix f;
        put(f.p.mods() + "/F/mod.xml", "<ModInfo/>");
        put(f.p.mods() + "/F.old/save03.ff7", "progress");
        put(f.p.downloads() + "/F.placing", "in");
        remove_tree(f.p.modcache());
        if (!movable) put(f.p.modcache(), "a file in its way");
        ModDownloader::recover_old(f.p);
        if (movable) CHECK(CacheRefresh::remove_set_aside(f.p));
        CHECK(f.in_trash() && !is_dir(f.p.mods() + "/F.old") && is_dir(f.p.mods() + "/F"));
    }
    Fix f;   // trimmed: the file stays in the mod
    const std::string m = f.p.mods() + "/T";
    put(m + "/mod.xml", "<ModInfo><ConfigOption><Type>Bool</Type><Default>0</Default><ID>O</ID></ConfigOption><ModFolder Folder=\"on\"/>"
                        "<ModFolder Folder=\"off\" ActiveWhen=\"O = 1\"/></ModInfo>");
    put(m + "/on/a.bin", "a");
    put(m + "/off/b.bin", "b");
    put(m + "/off/save03.ff7", "progress");
    const std::string r = run_trim(m, {{"o", 0}}, f.p.mods(), true);
    CHECK(r.find("error") == std::string::npos);
    CHECK_EQ(list_dir(m + "/off"), Names{"save03.ff7"});
}

// After a Play that brings progress back, the Saves tab and Quick Launch see what the game sees: files of the game's own names
TEST(the_lists_see_a_rescued_save) {
    Fix f;
    const std::string head("\x71\x73\x27\x06", 4), save = head + std::string(PsxSaves::PC_SIZE - 4, '\0');
    remove_tree(f.p.modcache());
    remove_tree(f.p.saves());
    write_iro(f.p.mods() + "/A.iro", {{"save01.ff7", 0, "theirs"}});
    put(f.p.mods() + "/profile.xml", "<Profile Language=\"en\"><Mod Path=\"A.iro\"/></Profile>");
    put(f.p.game() + "/FFNx.template.toml", "ff7_fps_limiter = 0\n");
    put(f.p.modcache() + "/a.iro/save01.ff7", save);
    CHECK(f.lib.load());
    f.s.set_int("modcache_prepare_mb", Play::kPrepareEverythingMb);
    std::string err;
    CHECK(!SaveFiles::describe(f.p.saves(), 2));
    CHECK(Play::write_engine_files(f.p, f.s, f.lib, "", "v-test", &err, Console::Switch1));
    CHECK_EQ(SaveFiles::describe(f.p.saves(), 2).value_or("none"), std::string("Empty"));   // (a whole save file with no slot used)
    CHECK_EQ(list_dir(f.p.saves()), Names{"save01.ff7"});                                  // quickboot.cpp have_saves: save*.ff7
    CHECK_EQ(read_file(f.p.saves() + "/save01.ff7"), save);
}
