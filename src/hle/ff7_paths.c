/*
 * ff7_paths.c - guest Win32 paths -> host paths for FF7 (strong hle_host_path).
 *
 * The host runs with its working directory at the game root (the folder holding
 * ff7_en.exe and data/). FF7 opens paths such as "data\\field\\flevel.lgp",
 * ".\\data\\movies\\...", or absolute ones built from its install path
 * ("C:\\Program Files\\...\\data\\..."). Mapping:
 *
 *   0. a path with a device prefix ("sdmc:/": two or more characters, then ":/") or a leading
 *      "/" is already a host path and is used as is (mods apply under the game root);
 *   1. backslashes become slashes;
 *   2. a drive letter ("C:") is dropped, and an absolute path is re-rooted at the game
 *      root from its first component that exists there case-insensitively ("data", a
 *      save folder, ...), so the install path the game was told does not matter;
 *   3. each component is matched case-insensitively against the directory, because
 *      Windows is case-insensitive and Android's filesystems are not. A component that
 *      does not exist is kept as written (the game may be creating it).
 *
 * FF7_PATH_TRACE=1 logs every mapping.
 *
 * With the path index on (ff7_path_index.h, FF7_PATH_INDEX), a component is matched from the index's memory of the
 * folder (no stat, no scan) whenever it can answer; else as above. The strings are the same: a name the folder holds
 * keeps its spelling on a case-insensitive filesystem (as the exact stat), else gets the real one (as the scan).
 */
#define _GNU_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#include "../host/ff7_perf.h"
#include "win32hle.h"
#include "mods.h"
#include "ff7_paths.h"
#include "ff7_path_index.h"

static int path_trace = -1;

/* Find `name` in directory `dir` ignoring case; copy the real spelling into out. */
static int match_component(const char *dir, const char *name, char *out, size_t n) {
    switch (ff7_pathindex_component(dir, name, out, n)) {   /* the index: from memory, when it knows the folder */
    case FF7PI_FILE: case FF7PI_DIR: return 1;
    case FF7PI_ABSENT: return 0;
    default: break;                                         /* UNKNOWN (off, not placed, a duplicate name): look */
    }
    char probe[1024];
    snprintf(probe, sizeof probe, "%s/%s", dir, name);
    struct stat st;
    if (stat(probe, &st) == 0) {                       /* exact spelling exists: fast path */
        snprintf(out, n, "%s", name);
        return 1;
    }
    FF7R_PERF_T0(scan_t0);   /* FF7_PERF: the directory scan a miss pays */
    DIR *d = opendir(dir[0] ? dir : ".");
    if (!d) {
        FF7R_PERF(ff7r_perf_scan(scan_t0, 0, dir, name));
        return 0;
    }
    struct dirent *e;
    int found = 0;
    while ((e = readdir(d)) != NULL) {
        if (!strcasecmp(e->d_name, name)) {
            snprintf(out, n, "%s", e->d_name);
            found = 1;
            break;
        }
    }
    closedir(d);
    FF7R_PERF(ff7r_perf_scan(scan_t0, found, dir, name));
    return found;
}

/* The guest working directory relative to the game root ("" = root). Written only by the
 * game thread's SetCurrentDirectoryA; read by any thread's path mapping. */
static char g_cwd[512];

const char *ff7_guest_cwd(void) { return g_cwd; }
/* Save states: put back a value ff7_guest_cwd returned (no path resolution). */
void ff7_restore_guest_cwd(const char *cwd) { snprintf(g_cwd, sizeof g_cwd, "%s", cwd ? cwd : ""); }

const char *hle_host_path(const char *guest, char *buf, unsigned n);

int ff7_set_guest_cwd(const char *guest_path) {
    if (!guest_path) return -1;
    char host[1024];
    char saved[512];
    snprintf(saved, sizeof saved, "%s", g_cwd);
    hle_host_path(guest_path, host, sizeof host);   /* relative to the current cwd, as Windows */
    struct stat st;
    if (ff7_host_path_absent(host) || stat(host, &st) != 0 || !S_ISDIR(st.st_mode)) {   /* not there: no stat */
        snprintf(g_cwd, sizeof g_cwd, "%s", saved);
        return -1;
    }
    snprintf(g_cwd, sizeof g_cwd, "%s", strcmp(host, ".") ? host : "");
    if (path_trace > 0) fprintf(stderr, "[path] cwd %s -> %s\n", guest_path, g_cwd[0] ? g_cwd : ".");
    return 0;
}

int ff7_host_path_absent(const char *host) {
    return host && host[0] && ff7_pathindex_lookup(host) == FF7PI_ABSENT;
}

/* <parent of the process's working directory (the game folder)>/<name>. */
int ff7_paths_parent(char *out, size_t n, const char *name) {
    char cwd[1024];
    int rc = -1;
    if (getcwd(cwd, sizeof cwd)) rc = ff7_paths_parent_from(cwd, out, n, name);
    else { cwd[0] = 0; if (out && n) out[0] = 0; }
    if (rc != 0) {
        /* the features that read files beside game/ turn off on this: say so, once per name */
        enum { SEEN_MAX = 16 };
        static char seen[SEEN_MAX][48];
        static int nseen;
        int k = 0;
        while (k < nseen && strncmp(seen[k], name ? name : "", sizeof seen[k] - 1)) k++;
        if (k == nseen && nseen < SEEN_MAX) {
            snprintf(seen[nseen++], sizeof seen[0], "%s", name ? name : "");
            fprintf(stderr, "[paths] cannot place \"%s\" beside the game folder (cwd \"%s\"%s): the feature that reads it is off\n",
                    name ? name : "(null)", cwd, cwd[0] ? "" : ", getcwd failed");
        }
    }
    return rc;
}

/* see ff7_paths.h: "sdmc:/..." is device-absolute, "C:/" a drive letter */
static int has_device_prefix(const char *s) { return ff7_paths_device_prefix(s); }

static __thread int g_no_mods;   /* ff7_host_path_no_mods: this thread's mapping skips the mod overlay */
static __thread int g_for_write; /* hle_host_path_write: a mod's file is one on the card */

/* The file a mod puts in rel's place (under the game folder), or NULL: own, the game folder's file, opens. For a save file
 * that is so whenever own is there, and at every write (mods.h ff7_mods_redirect_own). */
static const char *mod_file(const char *rel, const char *own, char *buf, unsigned n) {
    if (g_no_mods) return NULL;
    return ff7_mods_redirect_own(rel, own, g_for_write, buf, n);
}

#ifdef FF7_PERF_PROBES
static __thread int t_map_flags;   /* FF7_PERF: this thread's mapping in progress (ff7_perf.h FF7R_PERF_OPEN_*) */
#define MAP_FLAG(f) (FF7R_PERF_ON() ? (void)(t_map_flags |= (f)) : (void)0)   /* FF7_PERF off: one load, no write */
#else
#define MAP_FLAG(f) ((void)0)
#endif

/* The game folder as the mapping knows it: the working directory at the first host absolute path mapped (FFNx's
 * basedir comes from the same getcwd). Tried again while getcwd fails. ff7_paths_source splits against it too. */
static const char *game_root_get(void) {
    static char game_root[1024];
    if (!game_root[0] && !getcwd(game_root, sizeof game_root)) game_root[0] = 0;
    return game_root;
}

/* ff7_paths_source's watch on this thread: the path under the game folder (ff7_paths_hash, folded; 0: none), what it
 * said opens it (the mod file name's ff7_paths_hash, 0: the game folder's own), and since then (0 not mapped, 1 that
 * source opened, -1 another). */
static __thread uint64_t t_src_rel, t_src_said;
static __thread int t_src_seen;

/* A mapping of rel (under the game folder) done: by_mod, a mod's file was served (mods.cpp names it). */
static void source_note(const char *rel, int by_mod) {
    if (!t_src_rel || ff7_paths_hash(rel, 1) != t_src_rel) return;
    const uint64_t got = by_mod ? ff7_mods_served_hash() : 0;
    t_src_seen = got == t_src_said ? 1 : -1;
}

static const char *host_path(const char *guest, char *buf, unsigned n) {
    if (path_trace < 0) path_trace = getenv("FF7_PATH_TRACE") != NULL;
    if (!guest || !n) return guest;
    /* A host absolute path (FFNx builds some from its base directory): already real. The
     * game's own rooted paths use backslashes or a drive letter. */
    if (guest[0] == '/' || has_device_prefix(guest)) {
        /* FFNx appends Windows-style parts to its base directory ("<base>/data\lang-en"). */
        snprintf(buf, n, "%s", guest);
        for (char *p = buf; *p; p++) if (*p == '\\') *p = '/';
        /* Under the game folder (FFNx's <basedir>/data/lang-en/... paths): mods apply too. */
        const char *game_root = game_root_get();
        size_t gl = strlen(game_root);
        /* Any case: FFNx lower-cases some paths it built from basedir (open_file after its
         * override/ redirection: ".../android/data/com.ff7recomp/..."). */
        /* Put the real spelling of the game root's folders back (the longest prefix shared,
         * folder by folder, so the mods folder beside it too): on an SD card the volume folder
         * is the card's serial ("/storage/4A98-1CE6") and /storage is case-sensitive, so the
         * lower-cased path does not exist (GitHub #13). */
        {
            size_t k = 0, keep = 0;
            while (k < gl && buf[k] && tolower((unsigned char)buf[k]) == tolower((unsigned char)game_root[k])) {
                k++;
                if (game_root[k] == '/' || k == gl) { if (buf[k] == '/' || buf[k] == 0) keep = k; }
            }
            memcpy(buf, game_root, keep);
        }
        if (gl && !strncasecmp(buf, game_root, gl) && buf[gl] == '/') {
            char rel[1024], mod[1024];
            snprintf(rel, sizeof rel, "%s", buf + gl + 1);
            if (mod_file(rel, buf, mod, sizeof mod)) {
                MAP_FLAG(FF7R_PERF_OPEN_MOD);
                if (path_trace) fprintf(stderr, "[path] %s -> %s (mod)\n", guest, mod);
                source_note(rel, 1);
                snprintf(buf, n, "%s", mod);
                return buf;
            }
            source_note(rel, 0);
        }
        if (path_trace) fprintf(stderr, "[path] %s -> %s (host)\n", guest, buf);
        return buf;
    }

    MAP_FLAG(FF7R_PERF_OPEN_REL);
    char tmp[1024];
    snprintf(tmp, sizeof tmp, "%s", guest);
    for (char *p = tmp; *p; p++) if (*p == '\\') *p = '/';

    char *s = tmp;
    int absolute = 0, rooted = 0;
    /* Under the guest install path (C:\FF7): the rest is relative to the game root. */
    static const char root[] = "C:/FF7";
    size_t rl = sizeof root - 1;
    if (!strncasecmp(s, root, rl) && (s[rl] == '/' || s[rl] == 0)) { s += rl; rooted = 1; }
    else if (isalpha((unsigned char)s[0]) && s[1] == ':') { s += 2; absolute = 1; }
    else if (*s == '/') absolute = 1;
    while (*s == '/') s++;

    /* A relative path resolves against the guest working directory (already host-relative
     * to the game root, so it is not re-rooted). */
    char joined[1024];
    if (!absolute && !rooted && g_cwd[0]) {
        snprintf(joined, sizeof joined, "%s/%s", g_cwd, s);
        /* a working directory that is a host absolute path (one set from FFNx's base directory):
         * the joined path is one too, mapped as such (M3-R25: not split into a "sdmc:" part) */
        if (g_cwd[0] == '/' || has_device_prefix(g_cwd)) return host_path(joined, buf, n);
        s = joined;
    }

    /* Split into components. */
    char *parts[128];
    int np = 0;
    char *save = NULL;   /* strtok_r: FFNx opens files from several threads */
    for (char *tok = strtok_r(s, "/", &save); tok && np < 128; tok = strtok_r(NULL, "/", &save)) {
        if (!strcmp(tok, ".")) continue;
        if (!strcmp(tok, "..")) { if (np) np--; continue; }
        parts[np++] = tok;
    }

    /* M3-R25: a guest path never becomes a device-absolute host path. A component holding ':'
     * (the drive letter is gone by now) would, joined, read as a device ("C:\FF7\sdmc:\x" ->
     * "sdmc:/x" on Horizon), so the path is refused: "" opens nothing. Said once. */
    for (int i = 0; i < np; i++) {
        if (!strchr(parts[i], ':')) continue;
        static int said;
        if (!said) { said = 1; fprintf(stderr, "[path] refused: \"%s\" has a ':' inside (a device): it opens nothing\n", guest); }
        if (n) buf[0] = 0;
        return buf;
    }

    /* An absolute path is re-rooted at its first component found in the game root. */
    int start = 0;
    if (absolute) {
        char real[256];
        start = np;   /* nothing matched: keep the whole tail relative to the root */
        for (int i = 0; i < np; i++) {
            if (match_component(".", parts[i], real, sizeof real)) { start = i; break; }
        }
        if (start == np) start = np ? np - 1 : 0;
    }

    char out[1024] = "";
    size_t len = 0;
    int missing = 0;
    for (int i = start; i < np; i++) {
        char real[256];
        const char *dir = len ? out : ".";
        const char *use = parts[i];
        if (!missing && match_component(dir, parts[i], real, sizeof real)) use = real;
        else missing = 1;
        len += (size_t)snprintf(out + len, sizeof out - len, "%s%s", len ? "/" : "", use);
        if (len >= sizeof out) break;
    }
    /* 7th Heaven mods (src/mods/mods.h): a replaced game file opens its replacement. */
    if (len && mod_file(out, out, buf, n)) {
        MAP_FLAG(FF7R_PERF_OPEN_MOD);
        if (path_trace) fprintf(stderr, "[path] %s -> %s (mod)\n", guest, buf);
        return buf;
    }
    if (missing) MAP_FLAG(FF7R_PERF_OPEN_MISSING);
    snprintf(buf, n, "%s", len ? out : ".");
    if (path_trace) fprintf(stderr, "[path] %s -> %s%s\n", guest, buf, missing ? " (new)" : "");
    return buf;
}

/* see ff7_paths.h. The split is host_path's for a host absolute path (above): slashes, then the game root at any case. */
int ff7_paths_source(const char *host, char *out, unsigned n) {
    t_src_rel = 0;
    t_src_seen = 0;
    if (!host || !out || !n) return 0;
    char p[1024];
    if (snprintf(p, sizeof p, "%s", host) >= (int)sizeof p) return 0;
    for (char *c = p; *c; c++) if (*c == '\\') *c = '/';
    const char *game_root = game_root_get();
    const size_t gl = strlen(game_root);
    if (!gl || strncasecmp(p, game_root, gl) || p[gl] != '/') return 0;
    const char *rel = p + gl + 1;
    char name[600];
    const int r = ff7_mods_source(rel, name, sizeof name);
    if (r < 0) return 0;
    const int w = r ? snprintf(out, n, "mod %s", name) : snprintf(out, n, "game");
    if (w <= 0 || (unsigned)w >= n) return 0;
    t_src_rel = ff7_paths_hash(rel, 1);
    t_src_said = r ? ff7_paths_hash(name, 0) : 0;
    return 1;
}

int ff7_paths_source_opened(void) {
    const int seen = t_src_seen;
    t_src_rel = 0;
    t_src_seen = 0;
    return seen;
}

/* The mapping (host_path above), timed for FF7_PERF: every guest open on the game thread, with the directory scans
 * and the mod overlay's work (its stat and a first use's extraction, counted on their own too) inside it. */
const char *hle_host_path(const char *guest, char *buf, unsigned n) {
    FF7R_PERF_T0(t0);
#ifdef FF7_PERF_PROBES
    if (FF7R_PERF_ON()) t_map_flags = 0;
#endif
    const char *r = host_path(guest, buf, n);
    FF7R_PERF(ff7r_perf_open(t0, r, t_map_flags));
    return r;
}

const char *hle_host_path_write(const char *guest, char *buf, unsigned n) {
    g_for_write = 1;
    const char *r = hle_host_path(guest, buf, n);
    g_for_write = 0;
    return r;
}

/* The mapping above without the mod overlay (save states, M3-R25): a path it puts under the game
 * folder opens there or in the file a mod puts in its place, which the installed mods choose. */
const char *ff7_host_path_no_mods(const char *guest, char *buf, unsigned n) {
    g_no_mods = 1;
    const char *r = hle_host_path(guest, buf, n);
    g_no_mods = 0;
    return r;
}

/* Referenced from ff7_hle_register so the linker takes this object out of the archive:
 * otherwise win32hle's weak hle_host_path (slashes only) is the one linked. */
void ff7_paths_link(void) {}
