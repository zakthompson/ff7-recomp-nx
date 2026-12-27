// test_mod_saves.cpp: whatever deletes a mod's files deletes no save (src/mods/mods.h, "The player's saves"): a saveNN.ff7 in the
// mod cache, or in a mod's folder, goes to save-trash. And the progress a Play brings back is in the lists of saves.
#include "check.hpp"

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
static int fault(const char *step, const char *) { return g_fail.find(step) != std::string::npos; }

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
        reset_shutdown_for_tests();
    }
    void fill(const std::string &bytes = "progress") {
        put(deep, bytes);
        put(p.modcache() + "/a.iro/opt/deep/x.bin", "x");
        put(p.modcache() + "/a.iro/.ff7r-stamp", "a stamp");
    }
    bool kept(const Names &names = {"mod-save03.ff7"}) const {   // in save-trash, and the player's own as it was
        return list_dir(p.trash()) == names && read_file(p.trash() + "/mod-save03.ff7") == "progress" &&
               read_file(p.saves() + "/save03.ff7") == "the player's own";
    }
    void refresh() { CacheRefresh::refresh(p, s, lib, "kit"); }
};

TEST(clear_keeps_saves) {
    Fix f;
    CHECK(CacheRefresh::clear(f.p));
    CHECK(f.kept() && !is_dir(f.p.modcache()));
    f.fill();   // the same bytes again: nothing more in save-trash
    CHECK(CacheRefresh::clear(f.p));
    CHECK(f.kept() && !is_dir(f.p.modcache()));
    f.fill("more progress");
    put(f.p.cache("modfiles") + "/a.iro/save03.ff7", "and there");
    CHECK(CacheRefresh::clear(f.p));
    CHECK(f.kept({"mod-save03-2.ff7", "mod-save03-3.ff7", "mod-save03.ff7"}) && !is_dir(f.p.cache("modfiles")));
    // the launcher's own delete of a save replaces the last one it deleted, not these
    std::string err;
    for (int i = 0; i < 2; i++) {
        CHECK(SaveFiles::remove(f.p.saves(), 4, f.p.trash(), &err));
        put(f.p.saves() + "/save03.ff7", "the player's own");
    }
    CHECK(f.kept({"mod-save03-2.ff7", "mod-save03-3.ff7", "mod-save03.ff7", "save03.ff7"}));
}

// It cannot go to save-trash: it stays, with the folders it is in; the rest goes. The next time takes it along
TEST(clear_leaves_a_save_that_cannot_be_moved) {
    Fix f;
    g_fail = "rename write";
    CHECK(CacheRefresh::clear(f.p));
    CHECK_EQ(read_file(f.deep), std::string("progress"));
    CHECK_EQ(list_dir(f.p.modcache() + "/a.iro/opt/deep"), Names{"Save03.ff7"});
    CHECK_EQ(list_dir(f.p.modcache() + "/a.iro"), Names{"opt"});
    CHECK(list_dir(f.p.trash()).empty());
    g_fail = "rename";   // a whole copy, then the source
    CHECK(CacheRefresh::clear(f.p));
    CHECK(f.kept() && !is_dir(f.p.modcache()));
}

TEST(clear_on_start_keeps_saves) {
    Fix f;
    f.s.set_bool("modcache_clear_on_close", true);
    CacheRefresh::clear_on_start_if_set(f.p, f.s);
    CHECK(f.kept() && list_dir(f.p.modcache()).empty());
}

TEST(a_mods_cache_folder_keeps_saves) {
    Fix f;
    CHECK(CacheRefresh::remove_mod_cache(f.p, "a.iro"));
    CHECK(f.kept() && list_dir(f.p.modcache()).empty());
}

TEST(refresh_keeps_saves) {
    {   // the archive was replaced
        Fix f;
        f.s.set_bool("cache_refresh", true);
        f.refresh();
        CHECK(read_file(f.deep) == "progress");
        put(f.p.mods() + "/A.iro", "another archive");
        f.refresh();
        CHECK(f.kept() && !is_dir(f.p.modcache() + "/a.iro"));
    }
    {   // the mod cache in another format, and what an earlier stop left aside
        Fix f;
        put(f.p.modcache() + "/.ff7r-removed-1/save03.ff7", "progress");
        f.s.set_int("modcache_format", CacheRefresh::kModCacheFormat + 1);
        f.refresh();
        CHECK(f.kept() && list_dir(f.p.modcache()).empty());
    }
    {   // the same where nothing can be moved aside: emptied in its place
        Fix f;
        f.s.set_int("modcache_format", CacheRefresh::kModCacheFormat + 1);
        CHECK_EQ(::chmod(f.p.modcache().c_str(), 0555), 0);
        f.refresh();
        CHECK_EQ(::chmod(f.p.modcache().c_str(), 0755), 0);
        CHECK(f.kept() && list_dir(f.p.modcache() + "/a.iro").empty());
    }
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
        CHECK(f.kept() && !is_dir(f.p.mods() + "/Folder"));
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
        CHECK(f.kept() && !is_dir(f.p.mods() + "/F.old") && is_dir(f.p.mods() + "/F"));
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
    std::string d("\x49\x52\x4F\x53\x02\x00\x01\x00\x00\x00\x00\x00\x16\x00\x00\x00" "theirs" "\x01\x00\x00\x00\x28\x00\x14\x00", 30);
    for (char c : std::string("save01.ff7")) { d += c; d += '\0'; }
    d += std::string("\0\0\0\0" "\x10\0\0\0\0\0\0\0" "\x06\0\0\0", 16);
    put(f.p.mods() + "/A.iro", d);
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
