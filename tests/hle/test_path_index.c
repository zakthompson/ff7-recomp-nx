/* Host test for src/hle/ff7_path_index.c (tools/test_paths.sh): the in-memory index of the game folder and the mod cache
 * (S1c Task 2). Most cases run on a fake filesystem passed through the ops table, with call counters; the symlink, the
 * basic and the threads cases run on real temp folders (libc). Built with -fsanitize=thread when the host clang has it,
 * else -fsanitize=address. */
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#include "ff7_path_index.h"

/* The index's allocations (tools/test_paths.sh compiles ff7_path_index.c with -Dcalloc=pi_test_calloc ...): fail
 * while g_oom is set, to see the "no memory" stop said. */
static int g_oom;
void *pi_test_malloc(size_t n) { return g_oom ? NULL : malloc(n); }
void *pi_test_calloc(size_t a, size_t b) { return g_oom ? NULL : calloc(a, b); }
void *pi_test_realloc(void *p, size_t n) { return g_oom ? NULL : realloc(p, n); }
char *pi_test_strdup(const char *s) { return g_oom ? NULL : strdup(s); }

static int passed, fails;
static void check(int ok, const char *what) {
    printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
    if (ok) passed++; else fails++;
}

/* ---- stderr capture (the index's log lines) ---- */
static char g_cap_name[64];
static int g_cap_saved = -1;
static char g_log[16384];
static void cap_begin(void) {
    snprintf(g_cap_name, sizeof g_cap_name, "/tmp/test_path_indexXXXXXX");
    int fd = mkstemp(g_cap_name);
    fflush(stderr);
    g_cap_saved = dup(2);
    dup2(fd, 2);
    close(fd);
}
static void cap_end(void) {
    fflush(stderr);
    dup2(g_cap_saved, 2); close(g_cap_saved); g_cap_saved = -1;
    FILE *f = fopen(g_cap_name, "r");
    size_t got = f ? fread(g_log, 1, sizeof g_log - 1, f) : 0;
    g_log[got] = 0;
    if (f) fclose(f);
    remove(g_cap_name);
}
static int count_in_log(const char *needle) {
    int n = 0;
    for (const char *p = g_log; (p = strstr(p, needle)) != NULL; p += strlen(needle)) n++;
    return n;
}

/* ---- the fake filesystem: absolute paths with a type, case-insensitive or not; every call counted ---- */
enum { F_FILE = 1, F_DIR = 2 };
struct fnode { char path[256]; int type, live; };
static struct fnode g_fs[1024];
static int g_nfs, g_ci;
static int g_untyped;   /* readdir gives no type (DT_UNKNOWN: a filesystem without d_type) */
static int c_opendir, c_stat;
static char c_last_listed[256];
static int c_lists_of_save;
/* called by readdir after the first entry of a folder: a writer acting while the index lists with its lock released */
static void (*g_mid_list)(const char *dir);

static int pcmp(const char *a, const char *b) { return g_ci ? strcasecmp(a, b) : strcmp(a, b); }
static void fs_reset(int ci) { g_nfs = 0; g_ci = ci; g_untyped = 0; g_mid_list = NULL; c_opendir = c_stat = 0; c_lists_of_save = 0; }
static struct fnode *fs_find(const char *p) {
    for (int i = 0; i < g_nfs; i++) if (g_fs[i].live && !pcmp(g_fs[i].path, p)) return &g_fs[i];
    return NULL;
}
static void fs_add(const char *p, int type) {
    struct fnode *n = fs_find(p);
    if (!n) n = &g_fs[g_nfs++];
    snprintf(n->path, sizeof n->path, "%s", p);
    n->type = type; n->live = 1;
}
static void fs_del(const char *p) { struct fnode *n = fs_find(p); if (n) n->live = 0; }

struct fdir { int n, pos; char names[256][128]; int types[256]; char path[256]; };
static void *fake_opendir(const char *p) {
    c_opendir++;
    snprintf(c_last_listed, sizeof c_last_listed, "%s", p);
    struct fnode *d = fs_find(p);
    if (!d || d->type != F_DIR) return NULL;
    if (strstr(p, "/save") && !strstr(p, "/save/")) c_lists_of_save++;
    struct fdir *h = calloc(1, sizeof *h);
    snprintf(h->path, sizeof h->path, "%s", d->path);
    size_t pl = strlen(h->path);
    for (int i = 0; i < g_nfs && h->n < 256; i++) {          /* a snapshot: what a write adds later is not seen */
        if (!g_fs[i].live) continue;
        const char *q = g_fs[i].path;
        if (strncmp(q, h->path, pl) || q[pl] != '/' || strchr(q + pl + 1, '/')) continue;
        snprintf(h->names[h->n], sizeof h->names[0], "%s", q + pl + 1);
        h->types[h->n++] = g_untyped ? FF7PI_UNKNOWN : g_fs[i].type == F_DIR ? FF7PI_DIR : FF7PI_FILE;
    }
    return h;
}
static int fake_readdir(void *d, char *name, size_t n, int *type) {
    struct fdir *h = d;
    if (h->pos == 1 && g_mid_list) g_mid_list(h->path);
    if (h->pos >= h->n) return 0;
    snprintf(name, n, "%s", h->names[h->pos]);
    *type = h->types[h->pos++];
    return 1;
}
static void fake_closedir(void *d) { free(d); }
static int fake_stat_is_dir(const char *p) {
    c_stat++;
    struct fnode *n = fs_find(p);
    return !n ? -1 : n->type == F_DIR;
}
static const ff7pi_fs FAKE = {fake_opendir, fake_readdir, fake_closedir, fake_stat_is_dir};

/* the fake game folder: /g/game with data/, data/field/flevel.lgp, save/save01.ff7, ff7_en.exe */
static void fake_game(int ci) {
    fs_reset(ci);
    fs_add("/g", F_DIR);
    fs_add("/g/game", F_DIR);
    fs_add("/g/game/ff7_en.exe", F_FILE);
    fs_add("/g/game/data", F_DIR);
    fs_add("/g/game/data/field", F_DIR);
    fs_add("/g/game/data/field/Flevel.lgp", F_FILE);
    fs_add("/g/game/save", F_DIR);
    fs_add("/g/game/save/save01.ff7", F_FILE);
}
static void init_fake(int ci) {
    fake_game(ci);
    unsetenv("FF7_PATH_INDEX_MAX_KB");
    cap_begin();
    ff7_pathindex_init(1, "/g/game", &FAKE);
    cap_end();
    c_opendir = c_stat = 0;
}

/* ---- the cases ---- */

static void test_index_absent_from_memory(void) {
    init_fake(1);
    check(count_in_log("[paths] index on: /g/game (case-insensitive), cap 8192 KB") == 1, "absent: the on line");
    int all = 1;
    for (int i = 0; i < 1000; i++) all &= ff7_pathindex_lookup("/g/game/direct/char/x.hrc") == FF7PI_ABSENT;
    check(all, "absent: direct/ missing at the root -> 1000 lookups ABSENT");
    check(c_opendir == 1, "absent: one root listing in total");
    check(c_stat == 0, "absent: no stat");
    check(ff7_pathindex_lookup("direct/char/x.hrc") == FF7PI_ABSENT, "absent: relative to the game folder");
    check(ff7_pathindex_lookup("direct\\char\\x.hrc") == FF7PI_ABSENT, "absent: backslashes");
    check(ff7_pathindex_lookup("/G/GAME/direct/x") == FF7PI_ABSENT, "absent: the root in another case (case-insensitive fs)");
    check(c_opendir == 1, "absent: still one listing");
    check(ff7_pathindex_lookup("ff7_en.exe") == FF7PI_FILE, "absent: a file at the root is FILE");
    check(ff7_pathindex_lookup("ff7_en.exe/x") == FF7PI_ABSENT, "absent: a file used as a folder is ABSENT");
    check(ff7_pathindex_lookup("/g/game") == FF7PI_DIR, "absent: the root itself is DIR");
    check(ff7_pathindex_lookup("DATA/FIELD") == FF7PI_DIR && c_opendir == 2, "absent: DATA/FIELD is DIR (data listed once)");
    check(ff7_pathindex_lookup("data/field/flevel.lgp") == FF7PI_FILE && c_opendir == 3, "absent: a file two down (field listed)");
    check(ff7_pathindex_lookup("data/field/nope.lgp") == FF7PI_ABSENT && c_opendir == 3, "absent: a miss in a listed folder");
    ff7pi_stats s;
    ff7_pathindex_stats(&s);
    check(s.lists == 3 && s.absent == 1005 && s.entries == 5 && s.bytes > 0, "absent: the stats (3 listings, 1005 absences, 5 entries)");
}

static void test_index_component_spelling(void) {
    for (int ci = 1; ci >= 0; ci--) {
        init_fake(ci);
        char what[160], out[64];
        snprintf(what, sizeof what, "spelling (%s): the on line says so", ci ? "ci" : "cs");
        check(count_in_log(ci ? "(case-insensitive)" : "(case-sensitive)") == 1, what);
        int r = ff7_pathindex_component(".", "DATA", out, sizeof out);
        snprintf(what, sizeof what, "spelling (%s): component(\".\", \"DATA\") -> DIR \"%s\"", ci ? "ci" : "cs", out);
        check(r == FF7PI_DIR && !strcmp(out, ci ? "DATA" : "data"), what);
        r = ff7_pathindex_component("", "data", out, sizeof out);
        check(r == FF7PI_DIR && !strcmp(out, "data"), ci ? "spelling (ci): exact match as written" : "spelling (cs): exact match as written");
        r = ff7_pathindex_component("data/field", "flevel.lgp", out, sizeof out);
        snprintf(what, sizeof what, "spelling (%s): data/field + flevel.lgp -> FILE \"%s\"", ci ? "ci" : "cs", out);
        check(r == FF7PI_FILE && !strcmp(out, ci ? "flevel.lgp" : "Flevel.lgp"), what);
        r = ff7_pathindex_component("data/field", "Flevel.lgp", out, sizeof out);
        check(r == FF7PI_FILE && !strcmp(out, "Flevel.lgp"), ci ? "spelling (ci): Flevel.lgp exact" : "spelling (cs): Flevel.lgp exact");
        r = ff7_pathindex_component("/g/game/Data", "FIELD", out, sizeof out);
        check(r == FF7PI_DIR && !strcmp(out, ci ? "FIELD" : "field"), ci ? "spelling (ci): an absolute dir" : "spelling (cs): an absolute dir");
        r = ff7_pathindex_component(".", "nope", out, sizeof out);
        check(r == FF7PI_ABSENT, ci ? "spelling (ci): a missing name is ABSENT" : "spelling (cs): a missing name is ABSENT");
        r = ff7_pathindex_component("nope", "x", out, sizeof out);
        check(r == FF7PI_ABSENT, ci ? "spelling (ci): in a missing folder: ABSENT" : "spelling (cs): in a missing folder: ABSENT");
        r = ff7_pathindex_component("ff7_en.exe", "x", out, sizeof out);
        check(r == FF7PI_ABSENT, ci ? "spelling (ci): in a file: ABSENT" : "spelling (cs): in a file: ABSENT");
    }
    /* case-sensitive with two spellings of one name: the mapper picks the exact one, so the index does not answer */
    fake_game(0);
    fs_add("/g/game/Movies", F_DIR);
    fs_add("/g/game/movies", F_DIR);
    cap_begin(); ff7_pathindex_init(1, "/g/game", &FAKE); cap_end();
    char out[64];
    check(ff7_pathindex_component(".", "movies", out, sizeof out) == FF7PI_UNKNOWN, "spelling (cs): two spellings of a name: UNKNOWN");
    check(ff7_pathindex_lookup("MOVIES/x") == FF7PI_UNKNOWN, "spelling (cs): two spellings: lookup UNKNOWN");
    check(ff7_pathindex_component(".", "DATA", out, sizeof out) == FF7PI_DIR && !strcmp(out, "data"), "spelling (cs): others still answered");
    check(ff7_pathindex_component(".", "DATA", out, 3) == FF7PI_UNKNOWN, "spelling: out too small: UNKNOWN");
}

static void test_index_unknown(void) {
    init_fake(1);
    char out[64];
    check(ff7_pathindex_lookup("/other/x") == FF7PI_UNKNOWN, "unknown: outside the roots");
    check(ff7_pathindex_lookup("/g/gamex/data") == FF7PI_UNKNOWN, "unknown: a sibling with the root as a prefix");
    check(ff7_pathindex_lookup("sdmc:/x") == FF7PI_UNKNOWN, "unknown: another device");
    check(ff7_pathindex_lookup("data/caf\xc3\xa9.lgp") == FF7PI_UNKNOWN, "unknown: a byte >= 0x80");
    check(ff7_pathindex_lookup("data/../x") == FF7PI_UNKNOWN, "unknown: ..");
    check(ff7_pathindex_lookup("./data") == FF7PI_UNKNOWN, "unknown: .");
    check(ff7_pathindex_lookup("") == FF7PI_UNKNOWN && ff7_pathindex_lookup(NULL) == FF7PI_UNKNOWN, "unknown: empty or NULL");
    check(ff7_pathindex_component(".", "a/b", out, sizeof out) == FF7PI_UNKNOWN, "unknown: component with a slash");
    check(ff7_pathindex_component(".", "..", out, sizeof out) == FF7PI_UNKNOWN, "unknown: component ..");
    check(ff7_pathindex_component(".", "caf\xc3\xa9", out, sizeof out) == FF7PI_UNKNOWN, "unknown: component >= 0x80");
    /* a folder holding a non-ASCII name: a filesystem that folds more than ASCII might match it, so a miss is not sure */
    fs_add("/g/game/movies", F_DIR);
    fs_add("/g/game/movies/\xe2\x84\xaa.avi", F_FILE);
    check(ff7_pathindex_lookup("movies/k.avi") == FF7PI_UNKNOWN, "unknown: a miss in a folder with a non-ASCII name");
    check(ff7_pathindex_lookup("movies") == FF7PI_DIR, "unknown: that folder itself is still DIR");
    /* an empty component (S1c Task 18): collapsed as normalise does, so "data//x" is "data/x" (after the cases above,
     * which need the root not yet listed; test_index_double_slash has the rest) */
    check(ff7_pathindex_lookup("data//x") == FF7PI_ABSENT, "unknown: an empty component is collapsed (data//x = data/x)");
    check(ff7_pathindex_lookup("data/") == FF7PI_DIR, "unknown: a trailing slash is collapsed (data/ = data)");
    check(ff7_pathindex_lookup("data//../x") == FF7PI_UNKNOWN, "unknown: .. after an empty component");
    check(ff7_pathindex_lookup(".//data") == FF7PI_UNKNOWN, "unknown: . before an empty component");

    /* off */
    fake_game(1);
    cap_begin(); ff7_pathindex_init(0, "/g/game", &FAKE); cap_end();
    check(count_in_log("[paths] index off (FF7_PATH_INDEX=0)") == 1, "unknown: the off line");
    check(!ff7_pathindex_on(), "unknown: off");
    check(ff7_pathindex_lookup("/g/game/direct/x") == FF7PI_UNKNOWN, "unknown: off: lookup");
    check(ff7_pathindex_component(".", "data", out, sizeof out) == FF7PI_UNKNOWN, "unknown: off: component");
    check(ff7_pathindex_list("data") == 0, "unknown: off: list");
    ff7_pathindex_note("save/x", FF7PI_CREATED_FILE);
    check(c_opendir == 0 && c_stat == 0, "unknown: off: no filesystem call");

    /* a game folder that is not absolute: off, said */
    fake_game(1);
    cap_begin(); ff7_pathindex_init(1, "game", &FAKE); cap_end();
    check(!ff7_pathindex_on() && count_in_log("[paths] index off") == 1, "unknown: a relative game folder: off, said once");

    /* over the cap (test_index_cap has the rest) */
    fake_game(1);
    for (int i = 0; i < 200; i++) {
        char p[128];
        snprintf(p, sizeof p, "/g/game/data/a_rather_long_file_name_number_%03d.bin", i);
        fs_add(p, F_FILE);
    }
    setenv("FF7_PATH_INDEX_MAX_KB", "1", 1);
    cap_begin(); ff7_pathindex_init(1, "/g/game", &FAKE); check(ff7_pathindex_lookup("data/x") == FF7PI_UNKNOWN, "unknown: over the cap"); cap_end();
    unsetenv("FF7_PATH_INDEX_MAX_KB");
}

static void test_index_notify_created(void) {
    init_fake(1);
    check(ff7_pathindex_lookup("save/save00.ff7") == FF7PI_ABSENT, "created: save00.ff7 not there yet: ABSENT");
    int lists = c_opendir;
    fs_add("/g/game/save/save00.ff7", F_FILE);
    ff7_pathindex_note("save/save00.ff7", FF7PI_CREATED_FILE);
    check(ff7_pathindex_lookup("save/save00.ff7") == FF7PI_FILE, "created: after CREATED_FILE: FILE");
    check(ff7_pathindex_lookup("/g/game/SAVE/SAVE00.FF7") == FF7PI_FILE, "created: any case, absolute");
    check(c_opendir == lists, "created: no new listing");
    fs_add("/g/game/save/save02.ff7", F_FILE);
    ff7_pathindex_note("/g/game/save\\save02.ff7", FF7PI_CREATED_FILE);
    check(ff7_pathindex_lookup("save/save02.ff7") == FF7PI_FILE && c_opendir == lists, "created: an absolute note with a backslash");

    fs_add("/g/game/save/sub", F_DIR);
    ff7_pathindex_note("save/sub", FF7PI_CREATED_DIR);
    check(ff7_pathindex_lookup("save/sub") == FF7PI_DIR && c_opendir == lists, "created: CREATED_DIR: DIR without a listing");
    check(ff7_pathindex_lookup("save/sub/x") == FF7PI_ABSENT && c_opendir == lists + 1, "created: a lookup under it lists the new folder");
    fs_add("/g/game/save/sub/x", F_FILE);
    ff7_pathindex_note("save/sub/x", FF7PI_CREATED_FILE);
    check(ff7_pathindex_lookup("save/sub/x") == FF7PI_FILE && c_opendir == lists + 1, "created: a file in the new folder");

    /* a note on a folder not listed yet: nothing to change, the listing sees the file */
    fs_add("/g/game/data/new.bin", F_FILE);
    ff7_pathindex_note("data/new.bin", FF7PI_CREATED_FILE);
    check(ff7_pathindex_lookup("data/new.bin") == FF7PI_FILE, "created: in a folder listed later");
    /* a file under a folder the index thought missing (made by a writer that did not say): the parent is listed again */
    fs_add("/g/game/save/quiet", F_DIR);
    fs_add("/g/game/save/quiet/y", F_FILE);
    check(ff7_pathindex_lookup("save/quiet") == FF7PI_ABSENT, "created: a folder made quietly: ABSENT (stale until told)");
    ff7_pathindex_note("save/quiet/y", FF7PI_CREATED_FILE);
    check(ff7_pathindex_lookup("save/quiet/y") == FF7PI_FILE, "created: a note under it re-lists: FILE");
    /* a note under a folder whose parent is waiting to be listed again: the child's listing, handed over at the
     * re-list, has the note */
    check(ff7_pathindex_lookup("save/save01.ff7") == FF7PI_FILE, "created: save/ listed");
    ff7_pathindex_note("quiet2/z", FF7PI_CREATED_FILE);   /* quiet2/ is not in the root's listing: root re-listed */
    fs_add("/g/game/save/save03.ff7", F_FILE);
    ff7_pathindex_note("save/save03.ff7", FF7PI_CREATED_FILE);
    check(ff7_pathindex_lookup("save/save03.ff7") == FF7PI_FILE, "created: under an unlisted parent: not lost");
    /* a trailing slash, "." and "//" in a write's path: the same folder, placed exactly (no re-list) */
    lists = c_opendir;
    fs_add("/g/game/save/sub2", F_DIR);
    cap_begin();
    ff7_pathindex_note("./save//sub2/", FF7PI_CREATED_DIR);
    cap_end();
    check(ff7_pathindex_lookup("save/sub2") == FF7PI_DIR && c_opendir == lists && !g_log[0], "created: \"./save//sub2/\" placed exactly");
    /* ".." in a write's path: not placed, so the root is listed again (said once) */
    cap_begin();
    ff7_pathindex_note("save/../save/save04.ff7", FF7PI_CREATED_FILE);
    ff7_pathindex_note("save/../save/save04.ff7", FF7PI_CREATED_FILE);
    cap_end();
    fs_add("/g/game/save/save04.ff7", F_FILE);
    check(count_in_log("[paths] index: a write it cannot place (save/../save/save04.ff7): every root is listed again") == 1,
          "created: a \"..\" write: said once");
    check(ff7_pathindex_lookup("save/save04.ff7") == FF7PI_FILE && c_opendir > lists, "created: a \"..\" write: listed again");
    /* outside the roots: ignored */
    lists = c_opendir;
    ff7_pathindex_note("/elsewhere/x", FF7PI_CREATED_FILE);
    check(c_opendir == lists && ff7_pathindex_lookup("/elsewhere/x") == FF7PI_UNKNOWN, "created: outside the roots: ignored");
}

static void test_index_notify_removed_and_changed(void) {
    init_fake(1);
    check(ff7_pathindex_lookup("save/save01.ff7") == FF7PI_FILE, "removed: save01.ff7 is FILE");
    int lists = c_opendir;
    fs_del("/g/game/save/save01.ff7");
    ff7_pathindex_note("save/save01.ff7", FF7PI_REMOVED);
    check(ff7_pathindex_lookup("save/save01.ff7") == FF7PI_ABSENT && c_opendir == lists, "removed: ABSENT without a listing");
    fs_add("/g/game/save/save01.ff7", F_FILE);
    ff7_pathindex_note("save/save01.ff7", FF7PI_CREATED_FILE);
    check(ff7_pathindex_lookup("save/save01.ff7") == FF7PI_FILE && c_opendir == lists, "removed: created again: FILE");

    /* a folder removed and made again: its old listing is forgotten */
    fs_add("/g/game/save/sub", F_DIR);
    fs_add("/g/game/save/sub/a", F_FILE);
    ff7_pathindex_note("save/sub", FF7PI_CREATED_DIR);
    check(ff7_pathindex_lookup("save/sub/a") == FF7PI_FILE, "removed: save/sub/a is FILE");
    fs_del("/g/game/save/sub/a"); fs_del("/g/game/save/sub");
    ff7_pathindex_note("save/sub", FF7PI_REMOVED);
    check(ff7_pathindex_lookup("save/sub/a") == FF7PI_ABSENT, "removed: a removed folder's file is ABSENT");
    fs_add("/g/game/save/sub", F_DIR);
    ff7_pathindex_note("save/sub", FF7PI_CREATED_DIR);
    lists = c_opendir;
    check(ff7_pathindex_lookup("save/sub/a") == FF7PI_ABSENT && c_opendir == lists + 1, "removed: made again: listed afresh, a is gone");

    /* CHANGED: the parent is listed again once, on the next lookup */
    fs_add("/g/game/save/save05.ff7", F_FILE);   /* written by someone who did not say what */
    check(ff7_pathindex_lookup("save/save05.ff7") == FF7PI_ABSENT, "changed: before the note: the index has not seen it");
    lists = c_opendir;
    ff7_pathindex_note("save/save05.ff7", FF7PI_CHANGED);
    check(c_opendir == lists, "changed: the note itself lists nothing");
    check(ff7_pathindex_lookup("save/save05.ff7") == FF7PI_FILE && c_opendir == lists + 1, "changed: the next lookup re-lists the parent once");
    check(ff7_pathindex_lookup("save/save05.ff7") == FF7PI_FILE && ff7_pathindex_lookup("save/sub") == FF7PI_DIR && c_opendir == lists + 1,
          "changed: then from memory again (sub kept)");
    check(ff7_pathindex_lookup("save/sub/a") == FF7PI_ABSENT && c_opendir == lists + 1, "changed: a child folder's listing survives the re-list");
}

/* a writer that creates save09.ff7 and says so while the index lists save/ with its lock released */
static int g_race_every;
static void race_writer(const char *dir) {
    static int n;
    if (strcmp(dir, "/g/game/save")) return;
    if (!g_race_every && n) return;
    char p[64], rel[64];
    snprintf(p, sizeof p, "/g/game/save/save%02d.ff7", 9 + n);
    snprintf(rel, sizeof rel, "save/save%02d.ff7", 9 + n);
    n++;
    fs_add(p, F_FILE);
    ff7_pathindex_note(rel, FF7PI_CREATED_FILE);
}
static void test_index_race(void) {
    init_fake(1);
    check(ff7_pathindex_lookup("data") == FF7PI_DIR, "race: the root listed");
    g_mid_list = race_writer; g_race_every = 0;
    c_lists_of_save = 0;
    int r = ff7_pathindex_lookup("save/save09.ff7");
    check(r == FF7PI_FILE, "race: a note during the listing is not lost (FILE)");
    check(c_lists_of_save == 2, "race: the first listing was discarded and retried");
    g_mid_list = NULL;
    check(ff7_pathindex_lookup("save/save09.ff7") == FF7PI_FILE && c_lists_of_save == 2, "race: then from memory");

    /* notes during every listing: one retry, then the folder stays unlisted (UNKNOWN) */
    ff7_pathindex_note("save", FF7PI_CHANGED);
    g_mid_list = race_writer; g_race_every = 1; c_lists_of_save = 0;
    cap_begin();
    int r1 = ff7_pathindex_lookup("save/zzz"), r2 = ff7_pathindex_lookup("save/zzz");
    cap_end();
    check(r1 == FF7PI_UNKNOWN && r2 == FF7PI_UNKNOWN, "race: notes in every listing: UNKNOWN");
    check(c_lists_of_save == 4, "race: two listings per lookup, no more");
    check(count_in_log("[paths] index: a listing given up after writes landed on it twice (/g/game/save)") == 1,
          "race: the give-up is said, once");
    g_mid_list = NULL; g_race_every = 0;
    check(ff7_pathindex_lookup("save/zzz") == FF7PI_ABSENT, "race: quiet again: listed, ABSENT");
    check(ff7_pathindex_lookup("save/save10.ff7") == FF7PI_FILE, "race: a file noted in a discarded listing is there");
}

/* ---- real temp folders ---- */
static char g_tmp[PATH_MAX];
static void mk_tmp(void) {
    char t[] = "/tmp/test_path_index_dXXXXXX";
    if (!mkdtemp(t)) { perror("mkdtemp"); exit(2); }
    if (!realpath(t, g_tmp)) { perror("realpath"); exit(2); }
}
static void mk_file(const char *rel) {
    char p[PATH_MAX];
    snprintf(p, sizeof p, "%s/%s", g_tmp, rel);
    FILE *f = fopen(p, "w");
    if (f) fclose(f);
}
static void mk_dir(const char *rel) {
    char p[PATH_MAX];
    snprintf(p, sizeof p, "%s/%s", g_tmp, rel);
    mkdir(p, 0755);
}
static void rm_tree(void) {
    char cmd[PATH_MAX + 16];
    snprintf(cmd, sizeof cmd, "rm -rf '%s'", g_tmp);
    if (system(cmd) != 0) fprintf(stderr, "could not remove %s\n", g_tmp);
}
static void init_real(void) {
    unsetenv("FF7_PATH_INDEX_MAX_KB");
    cap_begin();
    ff7_pathindex_init(1, g_tmp, NULL);
    cap_end();
}

static void test_index_real_basic(void) {
    mk_tmp();
    mk_dir("data"); mk_dir("data/field"); mk_file("data/field/Flevel.lgp"); mk_dir("save");
    init_real();
    /* what this filesystem really does with another case */
    char up[PATH_MAX];
    snprintf(up, sizeof up, "%s/DATA", g_tmp);
    struct stat st;
    int ci = stat(up, &st) == 0;
    check(count_in_log(ci ? "(case-insensitive)" : "(case-sensitive)") == 1, ci ? "real: the probe says case-insensitive, as the fs is"
                                                                                : "real: the probe says case-sensitive, as the fs is");
    check(ff7_pathindex_lookup("direct/char/x") == FF7PI_ABSENT, "real: direct/ missing: ABSENT");
    check(ff7_pathindex_lookup("data/FIELD/flevel.LGP") == FF7PI_FILE, "real: any case: FILE");
    char out[64];
    check(ff7_pathindex_component("data/field", "FLEVEL.LGP", out, sizeof out) == FF7PI_FILE &&
          !strcmp(out, ci ? "FLEVEL.LGP" : "Flevel.lgp"), "real: the spelling the mapper uses");
    check(ff7_pathindex_lookup("save/save00.ff7") == FF7PI_ABSENT, "real: save/ listed, save00.ff7 not there");
    mk_file("save/save00.ff7");
    check(ff7_pathindex_lookup("save/save00.ff7") == FF7PI_ABSENT, "real: written without a note: stale");
    ff7_pathindex_note("save/save00.ff7", FF7PI_CREATED_FILE);
    check(ff7_pathindex_lookup("save/save00.ff7") == FF7PI_FILE, "real: noted: FILE");
    check(ff7_pathindex_list("data") == 1 && ff7_pathindex_list("nope") == 0, "real: list");
    rm_tree();
}

static void test_index_symlink_dir(void) {
    mk_tmp();
    mk_dir("real"); mk_file("real/a.txt");
    char p[PATH_MAX];
    snprintf(p, sizeof p, "%s/link", g_tmp);
    int ok = symlink("real", p) == 0;
    snprintf(p, sizeof p, "%s/dangle", g_tmp);
    ok &= symlink("nowhere", p) == 0;
    check(ok, "symlink: made");
    init_real();
    snprintf(p, sizeof p, "%s/link", g_tmp);
    check(ff7_pathindex_lookup(p) == FF7PI_DIR, "symlink: a symlinked folder is DIR");
    check(ff7_pathindex_lookup("link/a.txt") == FF7PI_FILE, "symlink: its file is found");
    check(ff7_pathindex_lookup("link/b.txt") == FF7PI_ABSENT, "symlink: a missing file in it is ABSENT");
    check(ff7_pathindex_lookup("dangle/x") == FF7PI_ABSENT, "symlink: under a dangling link: ABSENT");
    rm_tree();
}

/* 8 threads x 10,000 lookups and notes on one real folder: fixed files are always there, a thread's own files are
 * what it last did to them (FILE after create, ABSENT after remove; UNKNOWN allowed when a listing gave up). */
enum { THREADS = 8, OPS = 10000, FIXED = 40, OWN = 4 };
static int g_thread_bad, g_thread_unknown;
static pthread_mutex_t g_count = PTHREAD_MUTEX_INITIALIZER;
static void *thread_body(void *arg) {
    int t = (int)(intptr_t)arg, bad = 0, unknown = 0, have[OWN] = {0};
    unsigned rng = 12345u + (unsigned)t * 7919u;
    for (int i = 0; i < OPS; i++) {
        rng = rng * 1103515245u + 12345u;
        unsigned r = (rng >> 8) % 100;
        char rel[64];
        int k = (int)((rng >> 20) % OWN), got;
        if (r < 50) {
            snprintf(rel, sizeof rel, "shared/f%02u.bin", (rng >> 16) % FIXED);
            got = ff7_pathindex_lookup(rel);
            if (got == FF7PI_UNKNOWN) unknown++; else if (got != FF7PI_FILE) bad++;
        } else if (r < 65) {
            snprintf(rel, sizeof rel, "shared/missing_%u", (rng >> 16) % 50);
            got = ff7_pathindex_lookup(rel);
            if (got == FF7PI_UNKNOWN) unknown++; else if (got != FF7PI_ABSENT) bad++;
        } else if (r < 85) {
            char p[PATH_MAX];
            snprintf(rel, sizeof rel, "shared/t%d_%d", t, k);
            snprintf(p, sizeof p, "%s/%s", g_tmp, rel);
            if (have[k]) { unlink(p); ff7_pathindex_note(rel, FF7PI_REMOVED); }
            else { int fd = open(p, O_CREAT | O_WRONLY, 0644); if (fd >= 0) close(fd); ff7_pathindex_note(rel, FF7PI_CREATED_FILE); }
            have[k] = !have[k];
            got = ff7_pathindex_lookup(rel);
            if (got == FF7PI_UNKNOWN) unknown++; else if (got != (have[k] ? FF7PI_FILE : FF7PI_ABSENT)) bad++;
        } else if (r < 98) {
            snprintf(rel, sizeof rel, "shared/t%d_%d", t, k);
            got = ff7_pathindex_lookup(rel);
            if (got == FF7PI_UNKNOWN) unknown++; else if (got != (have[k] ? FF7PI_FILE : FF7PI_ABSENT)) bad++;
        } else {
            ff7_pathindex_note(r & 1 ? "shared" : "shared/f00.bin", FF7PI_CHANGED);   /* re-lists under the others */
        }
    }
    pthread_mutex_lock(&g_count);
    g_thread_bad += bad; g_thread_unknown += unknown;
    pthread_mutex_unlock(&g_count);
    return NULL;
}
static void test_index_threads(void) {
    mk_tmp();
    mk_dir("shared");
    for (int i = 0; i < FIXED; i++) { char rel[64]; snprintf(rel, sizeof rel, "shared/f%02d.bin", i); mk_file(rel); }
    init_real();
    pthread_t th[THREADS];
    for (int t = 0; t < THREADS; t++) pthread_create(&th[t], NULL, thread_body, (void *)(intptr_t)t);
    for (int t = 0; t < THREADS; t++) pthread_join(th[t], NULL);
    char what[128];
    snprintf(what, sizeof what, "threads: %d x %d mixed lookups and notes consistent (%d wrong, %d UNKNOWN)", THREADS, OPS,
             g_thread_bad, g_thread_unknown);
    check(g_thread_bad == 0, what);
    ff7pi_stats s;
    ff7_pathindex_stats(&s);
    snprintf(what, sizeof what, "threads: listings made: %llu", (unsigned long long)s.lists);
    check(s.lists >= 2, what);
    rm_tree();
}

static void test_index_cap(void) {
    fake_game(1);
    for (int i = 0; i < 200; i++) {
        char p[128];
        snprintf(p, sizeof p, "/g/game/data/a_rather_long_file_name_number_%03d.bin", i);
        fs_add(p, F_FILE);
    }
    fs_add("/g/game/data2", F_DIR);
    for (int i = 0; i < 200; i++) {
        char p[128];
        snprintf(p, sizeof p, "/g/game/data2/another_rather_long_file_name_%03d.bin", i);
        fs_add(p, F_FILE);
    }
    setenv("FF7_PATH_INDEX_MAX_KB", "1", 1);
    cap_begin();
    ff7_pathindex_init(1, "/g/game", &FAKE);
    int a = ff7_pathindex_lookup("data/x"), b = ff7_pathindex_lookup("data/y"), c = ff7_pathindex_lookup("data2/x");
    int l = ff7_pathindex_list("data2");
    cap_end();
    check(count_in_log("cap 1 KB") == 1, "cap: the on line gives the cap");
    check(a == FF7PI_UNKNOWN && b == FF7PI_UNKNOWN && c == FF7PI_UNKNOWN, "cap: new folders over the cap are UNKNOWN");
    check(l == 0, "cap: list says not listed");
    check(count_in_log("[paths] index cap reached") == 1, "cap: one log line");
    ff7pi_stats s;
    ff7_pathindex_stats(&s);
    check(s.bytes <= 1024, "cap: bytes held within the cap");

    setenv("FF7_PATH_INDEX_MAX_KB", "lots", 1);
    cap_begin(); ff7_pathindex_init(1, "/g/game", &FAKE); a = ff7_pathindex_lookup("data/x"); cap_end();
    check(count_in_log("FF7_PATH_INDEX_MAX_KB=lots ignored") == 1 && count_in_log("cap 8192 KB") == 1, "cap: a bad value is said and ignored");
    check(a == FF7PI_ABSENT, "cap: the default cap lists them");
    unsetenv("FF7_PATH_INDEX_MAX_KB");
}

static void test_index_mod_root(void) {
    fake_game(1);
    fs_add("/g/modcache", F_DIR);
    fs_add("/g/modcache/Echo", F_DIR);
    fs_add("/g/modcache/Echo/sfx", F_DIR);
    cap_begin();
    ff7_pathindex_init(1, "/g/game", &FAKE);
    ff7_pathindex_add_root("../modcache");
    cap_end();
    check(ff7_pathindex_lookup("/g/modcache/echo/sfx") == FF7PI_DIR, "mod root: a second root (relative to the game folder)");
    check(ff7_pathindex_lookup("/g/modcache/echo/voice/x") == FF7PI_ABSENT, "mod root: a miss in it");
    check(ff7_pathindex_list("/g/modcache/Echo/sfx") == 1, "mod root: list (the pre-list)");
    int lists = c_opendir;
    check(ff7_pathindex_lookup("/g/modcache/Echo/sfx/a.ogg") == FF7PI_ABSENT && c_opendir == lists, "mod root: after the pre-list, from memory");
    check(ff7_pathindex_lookup("/g/other") == FF7PI_UNKNOWN, "mod root: beside it: still outside");
}


/* the console's paths: a device root ("sdmc:/..."), notes and lookups with absolute paths */
static void test_index_device_root(void) {
    fs_reset(1);
    fs_add("sdmc:/g", F_DIR);
    fs_add("sdmc:/g/game", F_DIR);
    fs_add("sdmc:/g/game/save", F_DIR);
    fs_add("sdmc:/g/game/save/save01.ff7", F_FILE);
    fs_add("sdmc:/g/modcache", F_DIR);
    fs_add("sdmc:/g/modcache/Echo", F_DIR);
    unsetenv("FF7_PATH_INDEX_MAX_KB");
    cap_begin();
    ff7_pathindex_init(1, "sdmc:/g/game", &FAKE);
    ff7_pathindex_add_root("sdmc:/g/modcache");
    cap_end();
    check(count_in_log("[paths] index on: sdmc:/g/game (case-insensitive)") == 1, "device: the on line");
    check(ff7_pathindex_lookup("save/save00.ff7") == FF7PI_ABSENT, "device: save/ listed, save00.ff7 not there");
    int lists = c_opendir;
    fs_add("sdmc:/g/game/save/save00.ff7", F_FILE);
    cap_begin();
    ff7_pathindex_note("sdmc:/g/game/save/save00.ff7", FF7PI_CREATED_FILE);
    cap_end();
    check(ff7_pathindex_lookup("save/save00.ff7") == FF7PI_FILE, "device: an absolute CREATED_FILE note: FILE (relative lookup)");
    check(ff7_pathindex_lookup("sdmc:/g/game/save/save00.ff7") == FF7PI_FILE, "device: ... and absolute lookup");
    check(c_opendir == lists && !g_log[0], "device: placed exactly (no re-list, no line)");
    fs_del("sdmc:/g/game/save/save01.ff7");
    ff7_pathindex_note("sdmc:/g/game/save\\save01.ff7", FF7PI_REMOVED);
    check(ff7_pathindex_lookup("sdmc:/g/game/save/save01.ff7") == FF7PI_ABSENT && c_opendir == lists, "device: an absolute REMOVED note: ABSENT");
    check(ff7_pathindex_lookup("sdmc:/g/modcache/echo/a.ogg") == FF7PI_ABSENT, "device: the mod cache root: listed");
    lists = c_opendir;
    fs_add("sdmc:/g/modcache/Echo/a.ogg", F_FILE);
    ff7_pathindex_note("sdmc:/g/modcache/Echo/a.ogg", FF7PI_CREATED_FILE);
    check(ff7_pathindex_lookup("sdmc:/g/modcache/Echo/a.ogg") == FF7PI_FILE && c_opendir == lists, "device: a note in the mod cache root");
    check(ff7_pathindex_lookup("sdmc:/other/x") == FF7PI_UNKNOWN, "device: outside the roots");
}

/* a write's path with ".." that lands in the second root: that root's listing must not stay stale */
static void test_index_note_dotdot_second_root(void) {
    fake_game(1);
    fs_add("/g/modcache", F_DIR);
    fs_add("/g/modcache/Echo", F_DIR);
    unsetenv("FF7_PATH_INDEX_MAX_KB");
    cap_begin();
    ff7_pathindex_init(1, "/g/game", &FAKE);
    ff7_pathindex_add_root("../modcache");
    cap_end();
    check(ff7_pathindex_lookup("/g/modcache/Echo/b.ogg") == FF7PI_ABSENT, "dotdot: Echo/ listed, b.ogg not there");
    fs_add("/g/modcache/Echo/b.ogg", F_FILE);
    cap_begin();
    ff7_pathindex_note("../modcache/Echo/b.ogg", FF7PI_CREATED_FILE);
    cap_end();
    check(ff7_pathindex_lookup("/g/modcache/Echo/b.ogg") == FF7PI_FILE, "dotdot: a relative \"..\" note into the mod cache: not lost");
    check(count_in_log("every root is listed again") == 1, "dotdot: said");
    check(ff7_pathindex_lookup("/g/modcache/Echo/c.ogg") == FF7PI_ABSENT, "dotdot: c.ogg not there");
    fs_add("/g/modcache/Echo/c.ogg", F_FILE);
    ff7_pathindex_note("/g/game/../modcache/Echo/c.ogg", FF7PI_CREATED_FILE);
    check(ff7_pathindex_lookup("/g/modcache/Echo/c.ogg") == FF7PI_FILE, "dotdot: an absolute \"..\" note into the mod cache: not lost");
    /* a write's path too long to place: not cut short and placed, but every root listed again */
    char longp[1200];
    memset(longp, 'a', sizeof longp - 1); longp[sizeof longp - 1] = 0;
    memcpy(longp, "save/", 5);
    check(ff7_pathindex_lookup("save/save01.ff7") == FF7PI_FILE, "long: save01.ff7 is FILE");
    int lists = c_opendir;
    ff7_pathindex_note(longp, FF7PI_REMOVED);
    check(ff7_pathindex_lookup("save/save01.ff7") == FF7PI_FILE && c_opendir > lists, "long: a too-long REMOVED note: listed again, nothing marked");
}

/* out of memory: UNKNOWN, said once, and nothing lost */
static void test_index_no_memory(void) {
    init_fake(1);
    check(ff7_pathindex_lookup("save/save01.ff7") == FF7PI_FILE, "oom: save/ listed");
    cap_begin();
    g_oom = 1;
    int a = ff7_pathindex_lookup("data/field/x"), b = ff7_pathindex_lookup("data/x");
    fs_add("/g/game/save/save07.ff7", F_FILE);
    ff7_pathindex_note("save/save07.ff7", FF7PI_CREATED_FILE);
    g_oom = 0;
    cap_end();
    check(a == FF7PI_UNKNOWN && b == FF7PI_UNKNOWN, "oom: a listing without memory: UNKNOWN");
    check(count_in_log("[paths] index: no memory") == 1, "oom: said once");
    check(ff7_pathindex_lookup("save/save07.ff7") == FF7PI_FILE, "oom: a note without memory is not lost (re-listed)");
    check(ff7_pathindex_lookup("data/field/flevel.lgp") == FF7PI_FILE, "oom: memory back: listed");
}

/* case-sensitive: a name removed, then made again in another spelling: the new spelling is served, the old is not */
static void test_index_recreated_other_spelling(void) {
    init_fake(0);
    fs_add("/g/game/save/sub", F_DIR);
    char out[64];
    check(ff7_pathindex_lookup("save/save01.ff7") == FF7PI_FILE && ff7_pathindex_lookup("save/sub") == FF7PI_DIR,
          "respell: save01.ff7 and sub/ listed");
    check(ff7_pathindex_lookup("save/sub/x") == FF7PI_ABSENT, "respell: sub/ listed too");
    fs_del("/g/game/save/save01.ff7"); fs_del("/g/game/save/sub");
    ff7_pathindex_note("save/save01.ff7", FF7PI_REMOVED);
    ff7_pathindex_note("save/sub", FF7PI_REMOVED);
    int lists = c_opendir;
    fs_add("/g/game/save/SAVE01.FF7", F_FILE);
    fs_add("/g/game/save/SUB", F_DIR);
    fs_add("/g/game/save/SUB/y", F_FILE);
    ff7_pathindex_note("save/SAVE01.FF7", FF7PI_CREATED_FILE);
    ff7_pathindex_note("save/SUB", FF7PI_CREATED_DIR);
    check(ff7_pathindex_lookup("save/SAVE01.FF7") == FF7PI_FILE && c_opendir == lists, "respell: the new file's spelling: FILE");
    check(ff7_pathindex_lookup("save/SUB") == FF7PI_DIR && c_opendir == lists, "respell: the new folder's spelling: DIR");
    int r = ff7_pathindex_component("save", "save01.ff7", out, sizeof out);
    check(r == FF7PI_FILE && !strcmp(out, "SAVE01.FF7"), "respell: the old spelling maps to the new real one");
    r = ff7_pathindex_component("save", "SUB", out, sizeof out);
    check(r == FF7PI_DIR && !strcmp(out, "SUB"), "respell: the folder's spelling is the new one");
    check(ff7_pathindex_lookup("save/SUB/y") == FF7PI_FILE && !strcmp(c_last_listed, "/g/game/save/SUB"),
          "respell: the new folder is listed by its new spelling");
}


/* S1c Task 3: entries readdir does not type (DT_UNKNOWN) cost a stat each, counted in the stats (FF7_PERF's hitch line
 * shows them beside the listings) */
static void test_index_type_stats(void) {
    init_fake(1);
    ff7pi_stats s;
    check(ff7_pathindex_lookup("data/field/flevel.lgp") == FF7PI_FILE, "typed: a typed listing");
    ff7_pathindex_stats(&s);
    check(s.type_stats == 0 && c_stat == 0, "typed: readdir's types: no stat");
    init_fake(1);
    g_untyped = 1;
    check(ff7_pathindex_lookup("data/field/flevel.lgp") == FF7PI_FILE, "typed: found with DT_UNKNOWN entries");
    check(ff7_pathindex_lookup("data/field/x") == FF7PI_ABSENT, "typed: a miss with DT_UNKNOWN entries");
    ff7_pathindex_stats(&s);
    check(s.lists == 3 && s.type_stats == 5 && c_stat == 5, "typed: one stat per entry (3 at the root, 1, 1), counted");
}

/* S1c Task 3: a rename's notes (MoveFileA, MoveFileExA) */
static void test_index_note_moved(void) {
    init_fake(1);
    check(ff7_pathindex_lookup("save/save01.ff7") == FF7PI_FILE, "moved: save/ listed");
    int t = ff7_pathindex_lookup("save/save01.ff7");
    fs_del("/g/game/save/save01.ff7");
    fs_add("/g/game/save/save02.ff7", F_FILE);
    int lists = c_opendir;
    ff7_pathindex_note_moved("save/save01.ff7", "save/save02.ff7", t);
    check(ff7_pathindex_lookup("save/save01.ff7") == FF7PI_ABSENT, "moved: a file: from is ABSENT");
    check(ff7_pathindex_lookup("save/save02.ff7") == FF7PI_FILE && c_opendir == lists, "moved: to is FILE, no listing");
    check(ff7_pathindex_lookup("data/field/flevel.lgp") == FF7PI_FILE, "moved: data/field listed");
    t = ff7_pathindex_lookup("data/field");
    fs_del("/g/game/data/field/Flevel.lgp");
    fs_del("/g/game/data/field");
    fs_add("/g/game/data/field2", F_DIR);
    fs_add("/g/game/data/field2/Flevel.lgp", F_FILE);
    ff7_pathindex_note_moved("data/field", "data/field2", t);
    check(t == FF7PI_DIR && ff7_pathindex_lookup("data/field2/flevel.lgp") == FF7PI_FILE, "moved: a folder: its file found");
    check(ff7_pathindex_lookup("data/field/flevel.lgp") == FF7PI_ABSENT, "moved: a folder: the old one's file ABSENT");
    /* from outside the roots (not known): the target's folder is listed again */
    fs_add("/g/game/save/save03.ff7", F_FILE);
    lists = c_opendir;
    ff7_pathindex_note_moved("/elsewhere/x", "save/save03.ff7", FF7PI_UNKNOWN);
    check(ff7_pathindex_lookup("save/save03.ff7") == FF7PI_FILE && c_opendir == lists + 1, "moved: not known: listed again");
}

/* S1c Task 18: FFNx's fourth direct-mode form, "%s/%s/%s/%s/%s%s" with lgp_current_dir empty, spells
 * "<game>/direct/char//AACD.P". The empty component is collapsed (as normalise does), so the probe is answered from
 * memory like "direct/char/AACD.P"; ".." and the other invalid names are still refused. */
static void test_index_double_slash(void) {
    init_fake(1);
    /* absent: direct/ is not at the root */
    check(ff7_pathindex_lookup("/g/game/direct/char//AACD.P") == FF7PI_ABSENT, "//: an absent a//b is ABSENT (absolute)");
    check(ff7_pathindex_lookup("direct/char//AACD.P") == FF7PI_ABSENT, "//: an absent a//b is ABSENT (relative)");
    check(ff7_pathindex_lookup("/g/game//direct///char//AACD.P") == FF7PI_ABSENT, "//: several empty components");
    check(c_opendir == 1 && c_stat == 0, "//: one root listing, no stat");
    /* the folder known, the name not in it */
    check(ff7_pathindex_lookup("/g/game/data/field//nope.lgp") == FF7PI_ABSENT, "//: absent in a listed folder");
    /* present: the same answer as the single-slash path */
    check(ff7_pathindex_lookup("/g/game/data/field//flevel.lgp") == FF7PI_FILE &&
          ff7_pathindex_lookup("/g/game/data/field/flevel.lgp") == FF7PI_FILE, "//: a present a//b is FILE, as a/b");
    check(ff7_pathindex_lookup("data//field") == FF7PI_DIR, "//: a present folder");
    char out[64];
    check(ff7_pathindex_component("/g/game/data//field", "FLEVEL.LGP", out, sizeof out) == FF7PI_FILE &&
          !strcmp(out, "FLEVEL.LGP"), "//: component under a dir with an empty component");
    check(ff7_pathindex_component("data//", "field", out, sizeof out) == FF7PI_DIR, "//: component under \"data//\"");
    /* still refused */
    check(ff7_pathindex_lookup("/g/game/data//../x") == FF7PI_UNKNOWN, "//: .. still refused");
    check(ff7_pathindex_lookup("/g/game/data/.//x") == FF7PI_UNKNOWN, "//: . still refused");
    check(ff7_pathindex_lookup("/g/game/data//caf\xc3\xa9") == FF7PI_UNKNOWN, "//: a byte >= 0x80 still refused");
    check(ff7_pathindex_component(".", "", out, sizeof out) == FF7PI_UNKNOWN, "//: an empty component name refused");
    check(ff7_pathindex_lookup("//") == FF7PI_UNKNOWN, "//: outside the roots (no root at /)");
    ff7pi_stats s;
    ff7_pathindex_stats(&s);
    check(s.absent == 4, "//: the absent answers counted (4)");
}

int main(void) {
    test_index_absent_from_memory();
    test_index_component_spelling();
    test_index_unknown();
    test_index_double_slash();
    test_index_notify_created();
    test_index_notify_removed_and_changed();
    test_index_race();
    test_index_real_basic();
    test_index_symlink_dir();
    test_index_threads();
    test_index_cap();
    test_index_mod_root();
    test_index_device_root();
    test_index_note_dotdot_second_root();
    test_index_no_memory();
    test_index_recreated_other_spelling();
    test_index_type_stats();
    test_index_note_moved();
    printf("test_path_index: %d passed, %d failed\n", passed, fails);
    return fails ? 1 : 0;
}
