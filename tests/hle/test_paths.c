/* Host test for src/hle/ff7_paths.c (tools/test_paths.sh): hle_host_path against the test's own
 * getcwd/stat stubs and a stub mod redirect. Covers device-prefixed host paths (Horizon's
 * "sdmc:/...") and the C:\ drive-letter mapping, which must keep its meaning. And (S1c Task 3) the mapping with the
 * path index on over the same fake card: the same strings with no stat, a folder that is not there answered from
 * memory, and the mod overlay still asked for a path the card does not have. And (S1c Task 11) ff7_paths_source: what a
 * host path opens, named on the mapping's own split, and whether the open then served that. */
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <dirent.h>
#include <stdlib.h>
#include <unistd.h>
#include "ff7_paths.h"
#include "ff7_path_index.h"

const char *hle_host_path(const char *guest, char *buf, unsigned n);
const char *hle_host_path_write(const char *guest, char *buf, unsigned n);
const char *ff7_mods_redirect(const char *rel, char *buf, unsigned n);
void ff7_restore_guest_cwd(const char *cwd);
int ff7_set_guest_cwd(const char *guest_path);

/* ---- the fake card: absolute paths, matched in any case (Horizon's FAT/exFAT); the game folder is /test/game ---- */
static struct { char path[128]; int dir; } g_card[32] = {
    { "/test", 1 }, { "/test/game", 1 }, { "/test/game/data", 1 }, { "/test/game/data/x.lgp", 0 },
    { "/test/game/data/battle", 1 }, { "/test/game/data/battle/rtaa.p", 0 },
    { "/test/modcache", 1 }, { "/test/modcache/m", 1 }, { "/test/modcache/m/data", 1 },
    { "/test/modcache/m/data/battle", 1 },
};
static int g_ncard = 10;
static void card_add(const char *p, int dir) { snprintf(g_card[g_ncard].path, sizeof g_card[0].path, "%s", p); g_card[g_ncard++].dir = dir; }
static int card_find(const char *abs) {
    for (int i = 0; i < g_ncard; i++) if (!strcasecmp(g_card[i].path, abs)) return i;
    return -1;
}
/* a path as the mapper gives it (relative to the game folder, "./x", or absolute) made absolute */
static void card_abs(const char *p, char *out, size_t n) {
    if (p[0] == '/') { snprintf(out, n, "%s", p); return; }
    while (p[0] == '.' && p[1] == '/') p += 2;
    snprintf(out, n, "/test/game%s%s", strcmp(p, ".") ? "/" : "", strcmp(p, ".") ? p : "");
}

/* ---- the mapper's stubs (ff7_paths.c is compiled with -Dstat=test_stat ...) ---- */
static int g_stats;   /* the mapper's stat calls */
char *test_getcwd(char *buf, size_t n) { snprintf(buf, n, "/test/game"); return buf; }
int test_stat(const char *path, struct stat *st) {
    g_stats++;
    char a[256];
    card_abs(path, a, sizeof a);
    int i = card_find(a);
    if (i < 0) { errno = ENOENT; return -1; }
    memset(st, 0, sizeof *st);
    st->st_mode = g_card[i].dir ? S_IFDIR : S_IFREG;
    return 0;
}
DIR *test_opendir(const char *p) { (void)p; errno = ENOENT; return NULL; }

/* The mod overlay: off, or (S1c Task 3) a mod that supplies data/battle/modonly.p (not on the card) from its cache, as
 * mods.cpp's materialize does: extracted on this first use, then noted to the index, before the redirect returns.
 * g_mod_quiet extracts data/battle/quiet.p without the note: what a writer that does not notify leaves. */
static int g_mods_on, g_redirects;
/* S1c Task 11: a mod texture (mods.cpp's name "0a:textures/menu/usfont_a_h_00.dds"); g_extract_fail makes its
 * extraction fail (SD full, a read error): the redirect then serves nothing and the game folder's file opens. */
static const char g_tex_rel[] = "mods/textures/menu/usfont_a_h_00.dds", g_tex_name[] = "0a:textures/menu/usfont_a_h_00.dds";
static int g_extract_fail;
static unsigned long long g_served;   /* ff7_mods_served_hash: the last redirect's */
unsigned long long ff7_mods_served_hash(void) { return g_served; }
int ff7_mods_source(const char *rel, char *buf, unsigned n) {
    if (!g_mods_on || strcasecmp(rel, g_tex_rel)) return 0;
    return snprintf(buf, n, "%s", g_tex_name) < (int)n ? 1 : -1;
}
/* 0.2.2: what the mapping asks: the redirect, and of an open that may write the copy of data/battle/stored.p, which a read
 * gets as the device's path. g_own, g_write: what it said of the game folder's own file (a save's rule is mods.cpp's). */
static char g_own[256];
static int g_write;
const char *ff7_mods_redirect_own(const char *rel, const char *own, int write, char *buf, unsigned n) {
    snprintf(g_own, sizeof g_own, "%s", own);
    g_write = write;
    if (!write || !g_mods_on || strcasecmp(rel, "data/battle/stored.p")) return ff7_mods_redirect(rel, buf, n);
    g_served = 2;
    snprintf(buf, n, "/test/modcache/m/data/battle/stored.p");
    return buf;
}
const char *ff7_mods_redirect(const char *rel, char *buf, unsigned n) {
    g_served = 0;
    if (g_mods_on && !strcasecmp(rel, "data/battle/stored.p")) {
        g_served = 2;
        snprintf(buf, n, "iro:/m/data/battle/Stored.p");
        return buf;
    }
    if (!g_mods_on) return 0;
    g_redirects++;
    if (!strcasecmp(rel, g_tex_rel)) {
        if (g_extract_fail) return 0;
        snprintf(buf, n, "/test/modcache/m/%s", g_tex_rel);
        g_served = ff7_paths_hash(g_tex_name, 0);
        return buf;
    }
    static const char *const supplied[] = { "data/battle/modonly.p", "data/battle/quiet.p" };
    for (int k = 0; k < 2; k++) {
        if (strcasecmp(rel, supplied[k])) continue;
        snprintf(buf, n, "/test/modcache/m/%s", supplied[k]);
        if (card_find(buf) < 0) {
            card_add(buf, 0);                                       /* extracted: the file is there ... */
            if (k == 0) ff7_pathindex_note(buf, FF7PI_CREATED_FILE);   /* ... then noted */
        }
        return buf;
    }
    return 0;
}

/* ---- the index's filesystem: the same card ---- */
struct fdir { int n, pos; char names[32][64]; int dirs[32]; };
static void *fake_opendir(const char *p) {
    int d = card_find(p);
    if (d < 0 || !g_card[d].dir) return NULL;
    struct fdir *h = calloc(1, sizeof *h);
    size_t pl = strlen(g_card[d].path);
    for (int i = 0; i < g_ncard; i++) {
        const char *q = g_card[i].path;
        if (strncasecmp(q, g_card[d].path, pl) || q[pl] != '/' || strchr(q + pl + 1, '/')) continue;
        snprintf(h->names[h->n], sizeof h->names[0], "%s", q + pl + 1);
        h->dirs[h->n++] = g_card[i].dir;
    }
    return h;
}
static int fake_readdir(void *d, char *name, size_t n, int *type) {
    struct fdir *h = d;
    if (h->pos >= h->n) return 0;
    snprintf(name, n, "%s", h->names[h->pos]);
    *type = h->dirs[h->pos++] ? FF7PI_DIR : FF7PI_FILE;
    return 1;
}
static void fake_closedir(void *d) { free(d); }
static int fake_stat_is_dir(const char *p) { int i = card_find(p); return i < 0 ? -1 : g_card[i].dir; }
static const ff7pi_fs FAKE = { fake_opendir, fake_readdir, fake_closedir, fake_stat_is_dir };

static int fails;
static void expect(const char *guest, const char *want) {
    char buf[1024];
    const char *got = hle_host_path(guest, buf, sizeof buf);
    int ok = got && !strcmp(got, want);
    printf("%s  %-48s -> %s%s%s\n", ok ? "ok  " : "FAIL", guest, got ? got : "(null)",
           ok ? "" : "   wanted ", ok ? "" : want);
    if (!ok) fails++;
}

static void expect_parent(const char *cwd, const char *name, size_t n, int want_rc, const char *want) {
    char buf[64] = "untouched";
    int rc = ff7_paths_parent_from(cwd, buf, n, name);
    int ok = rc == want_rc && (want_rc != 0 || !strcmp(buf, want));
    printf("%s  parent(%s, %s) -> %d %s\n", ok ? "ok  " : "FAIL", cwd, name, rc, rc == 0 ? buf : "");
    if (!ok) fails++;
}

/* paths_parent_failure_logs: a failing ff7_paths_parent says so on stderr once per name (stderr is
 * redirected to a file here and read back), and the pure _from stays silent. */
static void check_failure_logs(void) {
    char buf[8], text[1024] = "", tmpl[] = "/tmp/test_paths_errXXXXXX";
    int fd = mkstemp(tmpl), saved = dup(2);
    fflush(stderr);
    dup2(fd, 2);
    int rc1 = ff7_paths_parent(buf, sizeof buf, "boosters.txt");   /* /test/game: "/test/boosters.txt" does not fit */
    int rc2 = ff7_paths_parent(buf, sizeof buf, "boosters.txt");
    int rc3 = ff7_paths_parent(buf, sizeof buf, "quickboot.txt");
    fflush(stderr);
    dup2(saved, 2); close(saved); close(fd);
    FILE *f = fopen(tmpl, "r");
    size_t n = f ? fread(text, 1, sizeof text - 1, f) : 0; text[n] = 0; if (f) fclose(f);
    remove(tmpl);
    int lines = 0; for (char *p = text; *p; p++) lines += *p == '\n';
    int ok = rc1 == -1 && rc2 == -1 && rc3 == -1 && lines == 2 && strstr(text, "boosters.txt") && strstr(text, "/test/game") && strstr(text, "quickboot.txt");
    printf("%s  paths_parent_failure_logs (%d lines)\n", ok ? "ok  " : "FAIL", lines);
    if (!ok) { fails++; printf("%s", text); }
}


static void ok_if(int ok, const char *what) {
    printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) fails++;
}

/* S1c Task 3: the mapping with the path index on, against the same card */
static void check_index(void) {
    static const char *const guests[] = { "data\\battle\\RTAA.P", "data\\battle\\NOPE.P", "C:\\FF7\\DATA\\x.lgp",
                                          "C:\\Other\\data\\battle\\rtaa.p", "direct\\battle\\rtaa.p", "data/x.lgp/y" };
    enum { N = sizeof guests / sizeof guests[0] };
    char off[N][256], on[N][256];
    int stats_off[N];
    for (int i = 0; i < N; i++) {   /* today's strings (the index off) */
        g_stats = 0;
        hle_host_path(guests[i], off[i], sizeof off[i]);
        stats_off[i] = g_stats;
    }
    ff7_pathindex_init(1, "/test/game", &FAKE);
    ff7_pathindex_add_root("/test/modcache");
    for (int i = 0; i < N; i++) {
        g_stats = 0;
        hle_host_path(guests[i], on[i], sizeof on[i]);
        char what[256];
        snprintf(what, sizeof what, "index on: %s -> %s (as off: %s), %d stats (off: %d)", guests[i], on[i], off[i],
                 g_stats, stats_off[i]);
        ok_if(!strcmp(on[i], off[i]) && g_stats == 0 && stats_off[i] > 0, what);
    }
    ok_if(!strcmp(on[0], "data/battle/RTAA.P"), "index on: data\\battle\\RTAA.P keeps its spelling (exact stat's rule)");
    /* the absent answer, on the mapped path */
    ok_if(ff7_host_path_absent(on[1]) == 1 && ff7_host_path_absent(on[4]) == 1, "absent: a missing file and folder");
    ok_if(ff7_host_path_absent(on[0]) == 0 && ff7_host_path_absent(on[2]) == 0, "absent: files that are there: no");
    ok_if(ff7_host_path_absent(on[5]) == 1, "absent: a file used as a folder");
    ok_if(ff7_host_path_absent("") == 0 && ff7_host_path_absent("/elsewhere/x") == 0, "absent: refused, outside: no");
    /* the guest working directory: a folder that is not there is refused with no stat */
    g_stats = 0;
    ok_if(ff7_set_guest_cwd("data\\nothere") == -1 && g_stats == 0, "cwd: a folder not there: refused, no stat");
    ok_if(ff7_set_guest_cwd("data\\battle") == 0 && g_stats == 1, "cwd: a folder there: one stat (present: the card)");
    ff7_restore_guest_cwd("");
    /* the mod overlay: the mod cache's folder is listed (the extraction's file not in it yet) ... */
    ok_if(ff7_pathindex_list("/test/modcache/m/data/battle") == 1 &&
          ff7_pathindex_lookup("/test/modcache/m/data/battle/modonly.p") == FF7PI_ABSENT, "mods: the cache folder listed");
    g_mods_on = 1;
    char b[256];
    g_redirects = 0;
    const char *h = hle_host_path("data\\battle\\MODONLY.P", b, sizeof b);
    /* ... the card has no data/battle/modonly.p (ABSENT), and the overlay is still asked; its file, extracted on this
     * first use and noted before the redirect returned, is not "absent" */
    ok_if(g_redirects == 1 && !strcmp(h, "/test/modcache/m/data/battle/modonly.p"), "mods: a file only a mod supplies: redirected");
    ok_if(ff7_host_path_absent(h) == 0, "mods: not yet extracted before the mapping, not absent after it");
    /* the control: an extraction that does not notify is answered "absent" (the stale negative the notes prevent) */
    h = hle_host_path("data\\battle\\quiet.p", b, sizeof b);
    ok_if(ff7_host_path_absent(h) == 1, "mods: control: an extraction without the note is absent (stale)");
    g_mods_on = 0;
    ff7_pathindex_init(0, "/test/game", &FAKE);
}

/* S1c Task 11: ff7_paths_source (FFNx nx-0024's kept mod textures) names what a host path opens, split exactly as the
 * mapping splits it (its own getcwd snapshot: /test/game here), and says afterwards whether the open served that. */
static void check_source(void) {
    static const char tex[] = "/TEST/GAME/mods\\Textures\\menu\\usfont_a_h_00.DDS";
    char out[256], b[256];
    g_mods_on = 1;
    ok_if(ff7_paths_source(tex, out, sizeof out) == 1 && !strcmp(out, "mod 0a:textures/menu/usfont_a_h_00.dds"),
          "source: a mod's texture, any case, backslashes: named by its mod file");
    const char *h = hle_host_path(tex, b, sizeof b);
    ok_if(!strcmp(h, "/test/modcache/m/mods/textures/menu/usfont_a_h_00.dds") && ff7_paths_source_opened() == 1,
          "source: its open served the mod's file: opened 1");
    ok_if(ff7_paths_source_opened() == 0, "source: the watch ended after it was read");
    /* the extraction fails: the mapping opens the game folder's file of that name; never kept under the mod's name */
    g_extract_fail = 1;
    ok_if(ff7_paths_source(tex, out, sizeof out) == 1 && !strncmp(out, "mod ", 4), "source: still names the mod (no stat)");
    h = hle_host_path(tex, b, sizeof b);
    ok_if(!strcmp(h, "/test/game/mods/Textures/menu/usfont_a_h_00.DDS") && ff7_paths_source_opened() == -1,
          "source: a failed extraction opened the game folder's file: opened -1 (not kept)");
    g_extract_fail = 0;
    /* the save states' mapping without mods opens the game folder's file too */
    ff7_paths_source(tex, out, sizeof out);
    ff7_host_path_no_mods(tex, b, sizeof b);
    ok_if(ff7_paths_source_opened() == -1, "source: mapped without the mod overlay: opened -1");
    /* a path no mod has: the game folder's own file, and its open served exactly that */
    ok_if(ff7_paths_source("/test/game/data/x.lgp", out, sizeof out) == 1 && !strcmp(out, "game"), "source: no mod: game");
    hle_host_path("/test/game/data/x.lgp", b, sizeof b);
    ok_if(ff7_paths_source_opened() == 1, "source: game, opened from the game folder: 1");
    /* not mapped since, or only another path mapped: 0 */
    ff7_paths_source(tex, out, sizeof out);
    ok_if(ff7_paths_source_opened() == 0, "source: not mapped since: 0");
    ff7_paths_source(tex, out, sizeof out);
    hle_host_path("/test/game/data/x.lgp", b, sizeof b);
    ok_if(ff7_paths_source_opened() == 0, "source: another path mapped: 0");
    /* the last mapping of the path counts (an existence check first, then the open) */
    g_extract_fail = 1;
    ff7_paths_source(tex, out, sizeof out);
    hle_host_path(tex, b, sizeof b);
    g_extract_fail = 0;
    hle_host_path(tex, b, sizeof b);
    ok_if(ff7_paths_source_opened() == 1, "source: the last mapping of the path decides");
    /* outside the mapping's game folder (its root, not anyone else's): not named */
    ok_if(ff7_paths_source("/other/game/mods/textures/menu/usfont_a_h_00.dds", out, sizeof out) == 0 &&
          ff7_paths_source("/test/gamex/mods/textures/menu/usfont_a_h_00.dds", out, sizeof out) == 0 &&
          ff7_paths_source("mods/textures/menu/usfont_a_h_00.dds", out, sizeof out) == 0,
          "source: outside the game folder, a sibling folder, a relative path: not named");
    ok_if(ff7_paths_source(tex, out, 8) == 0 && ff7_paths_source_opened() == 0, "source: out too small: not named");
    g_mods_on = 0;
    ok_if(ff7_paths_source(tex, out, sizeof out) == 1 && !strcmp(out, "game"), "source: mods off: game");
    hle_host_path(tex, b, sizeof b);
    ok_if(ff7_paths_source_opened() == 1, "source: mods off, opened from the game folder: 1");
}

/* 0.2.2: a mod's entry read in place: a read opens the device's path, a write the copy; both from either form of a path */
static void check_write(void) {
    static const char *const forms[] = { "data\\battle\\STORED.p", "/test/game/data/battle/stored.p", "C:\\FF7\\data\\battle\\stored.p" };
    char b[256], c[256];
    g_mods_on = 1;
    ff7_pathindex_init(1, "/test/game", &FAKE);
    ff7_pathindex_add_root("/test/modcache");
    for (int i = 0; i < 3; i++) {
        ok_if(!strcmp(hle_host_path(forms[i], b, sizeof b), "iro:/m/data/battle/Stored.p"), "write: a read gets the device's path");
        ok_if(ff7_host_path_absent(b) == 0, "write: which the path index does not call missing");
        ok_if(!strcmp(hle_host_path(b, c, sizeof c), b), "write: mapped again, it stays as it is");
        ok_if(!strcmp(hle_host_path_write(forms[i], c, sizeof c), "/test/modcache/m/data/battle/stored.p"), "write: a write gets the copy");
        ok_if(!strcmp(hle_host_path(forms[i], b, sizeof b), "iro:/m/data/battle/Stored.p"), "write: only that one mapping");
    }
    ok_if(!strcmp(hle_host_path_write("data\\battle\\rtaa.p", b, sizeof b), "data/battle/rtaa.p"), "write: no mod's: the game's own file");
    g_mods_on = 0;
    ff7_pathindex_init(0, "/test/game", &FAKE);
}

/* A save file: the mod overlay is told which file is the player's own, as this very mapping opens it when the overlay serves
 * none, and whether the open may write */
static void check_save(void) {
    static const struct { const char *guest, *own; } forms[] = {
        { "save\\save00.ff7", "save/save00.ff7" }, { "SAVE\\Save00.FF7", "save/save00.ff7" }, { "C:\\FF7\\save\\save01.ff7", "save/save01.ff7" },
        { "/test/game/save/save00.ff7", "/test/game/save/save00.ff7" }, { "/TEST/Game/save\\save07.ff7", "/test/game/save/save07.ff7" } };
    char b[256];
    card_add("/test/game/save", 1);
    card_add("/test/game/save/save00.ff7", 0);
    ff7_pathindex_init(1, "/test/game", &FAKE);
    g_mods_on = 1;
    for (int i = 0; i < 5; i++)
        for (int w = 0; w < 2; w++) {
            const char *h = w ? hle_host_path_write(forms[i].guest, b, sizeof b) : hle_host_path(forms[i].guest, b, sizeof b);
            printf("      %s -> %s, own %s, write %d\n", forms[i].guest, h, g_own, g_write);
            ok_if(!strcasecmp(g_own, forms[i].own) && g_write == w && !strcmp(h, g_own), "save: its own file is named, and opens");
        }
    ff7_restore_guest_cwd("save");   /* the game's own way: from its save folder */
    ok_if(!strcmp(hle_host_path_write("save03.ff7", b, sizeof b), "save/save03.ff7") && !strcmp(g_own, b) && g_write, "save: from the save folder");
    ff7_restore_guest_cwd("");
    g_own[0] = 0;
    ff7_host_path_no_mods("save\\save00.ff7", b, sizeof b);
    ok_if(!g_own[0] && !strcmp(b, "save/save00.ff7"), "save: mapped without the mod overlay: not asked");
    g_mods_on = 0;
    ff7_pathindex_init(0, "/test/game", &FAKE);
}

int main(void) {
    check_failure_logs();
    expect_parent("/a/b/game", "boosters.txt", 64, 0, "/a/b/boosters.txt");                                  /* paths_parent_basic */
    expect_parent("sdmc:/ff7-recomp-nx/game", "boosters.txt", 64, 0, "sdmc:/ff7-recomp-nx/boosters.txt");   /* paths_parent_sdmc */
    expect_parent("/a/b/game", "boosters.txt", 16, -1, "");                                                 /* paths_parent_too_long */
    expect_parent("game", "x", 64, -1, "");                                                                 /* no parent to name */
    {   /* the wrapper reads the process cwd (the test's stub: /test/game) */
        char buf[64];
        int ok = ff7_paths_parent(buf, sizeof buf, "quickboot.txt") == 0 && !strcmp(buf, "/test/quickboot.txt");
        printf("%s  ff7_paths_parent via getcwd -> %s\n", ok ? "ok  " : "FAIL", buf);
        if (!ok) fails++;
    }
    expect("sdmc:/ff7-recomp-nx/game/data/x.lgp", "sdmc:/ff7-recomp-nx/game/data/x.lgp");
    expect("sdmc:/ff7-recomp-nx/save/save0.ff7", "sdmc:/ff7-recomp-nx/save/save0.ff7");
    /* With a guest working directory set, a relative path joins it; a device path must not. */
    ff7_restore_guest_cwd("data");
    expect("sdmc:/ff7-recomp-nx/game/data/x.lgp", "sdmc:/ff7-recomp-nx/game/data/x.lgp");
    expect("rel.bin", "data/rel.bin");
    ff7_restore_guest_cwd("");
    expect("C:\\FF7\\data\\x.lgp", "data/x.lgp");
    expect("C:/FF7/data/x.lgp", "data/x.lgp");
    expect("C:\\Other\\data\\x.lgp", "data/x.lgp");
    /* M3-R25: a guest path never maps to a device-absolute host path; a ':' inside refuses it ("") */
    expect("C:\\FF7\\sdmc:\\atmosphere\\x", "");
    expect("sdmc:\\atmosphere\\x", "");
    expect("C:/FF7/a/b:c", "");
    expect("C:\\FF7\\data\\x.lgp", "data/x.lgp");   /* still under the root */
    ff7_restore_guest_cwd("sdmc:");                     /* a crafted working directory */
    expect("rel.bin", "");
    ff7_restore_guest_cwd("sdmc:/ff7-recomp-nx/game/data");   /* a host absolute one stays a host path */
    expect("rel.bin", "sdmc:/ff7-recomp-nx/game/data/rel.bin");
    ff7_restore_guest_cwd("");
    check_index();
    check_source();
    check_write();
    check_save();
    if (fails) { printf("test_paths: %d FAILED\n", fails); return 1; }
    printf("test_paths: all passed\n");
    return 0;
}
