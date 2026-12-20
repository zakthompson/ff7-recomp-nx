/* ff7_probe_skip.c - FFNx's probes into folders that are not there (ff7_probe_skip.h). */
#define _GNU_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#include "ff7_probe_skip.h"
#include "ff7_paths.h"
#include "mods.h"

const char *ff7_guest_cwd(void);   /* ff7_paths.c: the guest's working directory relative to the game root */

enum {
    MAX_ROOTS = 16,
    MAX_PARTS = 8,     /* components of a root */
    NAME = 64,         /* a component, with its 0 */
    MAX_KIDS = 512,    /* first-level folders decided (direct/<lgp>, mods/Textures/<kind>, voice/<field> ...) */
};
enum { R_PROBE, R_SKIP, R_ALL };   /* there (its folders decided one by one); not there; written: probe everything */

struct root { char key[40]; char path[MAX_PARTS * NAME]; char parts[MAX_PARTS][NAME]; int nparts, state; };
struct kid { int root, skip; char name[NAME]; };

/* Constant-initialised and trivially destructible (console exit path). The knob is -1 until read. */
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static struct root g_roots[MAX_ROOTS];
static int g_nroots;
static struct kid g_kids[MAX_KIDS];
static int g_nkids, g_kids_full_said;
static int g_ready;                 /* init done with the knob at 1: read with acquire */
int ff7_probe_skip_knob_value = -1; /* FF7_PROBE_SKIP, read once */
static char g_game_root[1024];
static struct ff7_probe_io g_io;    /* test overrides */

int ff7_probe_skip_knob(void) {
    if (ff7_probe_skip_knob_value < 0) {
        const char *e = getenv("FF7_PROBE_SKIP");
        int v = 1;
        if (e && !strcmp(e, "0")) v = 0;
        else if (e && strcmp(e, "1")) fprintf(stderr, "[paths] FF7_PROBE_SKIP=%s ignored (0 or 1): 1\n", e);
        ff7_probe_skip_knob_value = v;
        fprintf(stderr, v ? "[paths] probe skip on (FF7_PROBE_SKIP=1): FFNx's probes into folders neither the card nor a mod has are answered without the card\n"
                          : "[paths] probe skip off (FF7_PROBE_SKIP=0): every probe goes to the card, as before\n");
    }
    return ff7_probe_skip_knob_value;
}

/* A folder at rel under the game root (the working directory), each component matched case-insensitively as the
 * path mapping does (ff7_paths.c match_component): the exact spelling first, then a scan of the folder. */
static int card_dir_present(const char *rel) {
    char cur[1024] = ".", next[1024], tmp[1024];
    snprintf(tmp, sizeof tmp, "%s", rel);
    char *save = NULL;
    for (char *c = strtok_r(tmp, "/", &save); c; c = strtok_r(NULL, "/", &save)) {
        struct stat st;
        snprintf(next, sizeof next, "%s/%s", cur, c);
        if (stat(next, &st) != 0) {
            DIR *d = opendir(cur);
            if (!d) return 0;
            struct dirent *e;
            int found = 0;
            while ((e = readdir(d)) != NULL)
                if (!strcasecmp(e->d_name, c)) { snprintf(next, sizeof next, "%s/%s", cur, e->d_name); found = 1; break; }
            closedir(d);
            if (!found) return 0;
        }
        snprintf(cur, sizeof cur, "%s", next);
    }
    struct stat st;
    return stat(cur, &st) == 0 && S_ISDIR(st.st_mode);
}

static int dir_present(const char *rel) { return g_io.dir_present ? g_io.dir_present(rel) : card_dir_present(rel); }
static int mod_has(const char *rel_prefix) {
    return g_io.mod_has_prefix ? g_io.mod_has_prefix(rel_prefix) : ff7_mods_has_prefix(rel_prefix);
}
static const char *guest_cwd(void) { return g_io.guest_cwd ? g_io.guest_cwd() : ff7_guest_cwd(); }

/* Up to max components of path (relative to the game root) into parts, empty and "." ones dropped; returns how many
 * there are in all (may be more than max). -1: a ".." anywhere (the mapping folds it, so the folder is not the one
 * written) or a component that does not fit, among the first max. */
static int split(const char *path, char parts[][NAME], int max) {
    int n = 0;
    for (const char *s = path; *s;) {
        while (*s == '/') s++;
        if (!*s) break;
        const char *e = s;
        while (*e && *e != '/') e++;
        const size_t len = (size_t)(e - s);
        if (len == 2 && s[0] == '.' && s[1] == '.') return -1;
        if (!(len == 1 && s[0] == '.')) {
            if (n < max) {
                if (len >= NAME) return -1;
                memcpy(parts[n], s, len);
                parts[n][len] = 0;
            }
            n++;
        }
        s = e;
    }
    return n;
}

/* path as FFNx passes it -> relative to the game root, '/' separators. 0: not under the game root as the mapping sees
 * it (another device or folder, a drive letter, or relative while the guest has a working directory of its own). */
static int rel_of(const char *path, char *out, size_t n) {
    char buf[1024];
    snprintf(buf, sizeof buf, "%s", path);
    for (char *p = buf; *p; p++) if (*p == '\\') *p = '/';
    const char *s = buf;
    if (s[0] == '/' || ff7_paths_device_prefix(s)) {
        const size_t gl = strlen(g_game_root);
        if (!gl || strncasecmp(s, g_game_root, gl) || s[gl] != '/') return 0;
        s += gl + 1;
    } else if (isalpha((unsigned char)s[0]) && s[1] == ':') {
        return 0;
    } else {
        const char *cwd = guest_cwd();
        if (cwd && cwd[0]) return 0;
    }
    snprintf(out, n, "%s", s);
    return 1;
}

/* The root path is under, -1 if none (roots do not nest: the longest match wins if they do). */
static int root_of(char parts[][NAME], int np) {
    int best = -1;
    for (int i = 0; i < g_nroots; i++) {
        const struct root *r = &g_roots[i];
        if (np < r->nparts || (best >= 0 && g_roots[best].nparts >= r->nparts)) continue;
        int k = 0;
        while (k < r->nparts && !strcasecmp(parts[k], r->parts[k])) k++;
        if (k == r->nparts) best = i;
    }
    return best;
}

/* Decide (once) whether root ri's first-level folder `name` is skipped. Under g_lock. */
static int kid_skip(int ri, const char *name) {
    for (int i = 0; i < g_nkids; i++)
        if (g_kids[i].root == ri && !strcasecmp(g_kids[i].name, name)) return g_kids[i].skip;
    if (g_nkids == MAX_KIDS) {
        if (!g_kids_full_said) {
            g_kids_full_said = 1;
            fprintf(stderr, "[paths] probe skip: %d folders decided, the most it keeps: further folders are probed as before\n", MAX_KIDS);
        }
        return 0;
    }
    const struct root *r = &g_roots[ri];
    char dir[MAX_PARTS * NAME + NAME + 2], prefix[sizeof dir + 1];
    snprintf(dir, sizeof dir, "%s/%s", r->path, name);
    snprintf(prefix, sizeof prefix, "%s/", dir);
    const int skip = !dir_present(dir) && !mod_has(prefix);
    struct kid *k = &g_kids[g_nkids++];
    k->root = ri;
    k->skip = skip;
    snprintf(k->name, sizeof k->name, "%s", name);
    if (skip) fprintf(stderr, "[paths] probe skipped: %s/%s (%s not present)\n", r->key, name, dir);
    return skip;
}

void ff7_probe_skip_init(const struct ff7_probe_root *roots, int n) {
    if (!ff7_probe_skip_knob()) return;
    if (g_io.game_root) snprintf(g_game_root, sizeof g_game_root, "%s", g_io.game_root);
    else if (!getcwd(g_game_root, sizeof g_game_root)) g_game_root[0] = 0;
    pthread_mutex_lock(&g_lock);
    int skipped = 0;
    for (int i = 0; i < n && roots; i++) {
        const char *key = roots[i].key ? roots[i].key : "?", *p = roots[i].path;
        if (!p || !p[0]) continue;   /* not set in FFNx.toml: nothing probed there */
        char norm[1024];
        snprintf(norm, sizeof norm, "%s", p);
        for (char *c = norm; *c; c++) if (*c == '\\') *c = '/';
        struct root r;
        memset(&r, 0, sizeof r);
        const int np = split(norm, r.parts, MAX_PARTS);
        if (norm[0] == '/' || ff7_paths_device_prefix(norm) || (isalpha((unsigned char)norm[0]) && norm[1] == ':') ||
            np <= 0 || np > MAX_PARTS) {
            fprintf(stderr, "[paths] probe family %s (\"%s\"): not a folder under the game folder, probed as before\n", key, p);
            continue;
        }
        r.nparts = np;
        size_t len = 0;
        for (int k = 0; k < np; k++) len += (size_t)snprintf(r.path + len, sizeof r.path - len, "%s%s", k ? "/" : "", r.parts[k]);
        int dup = 0;
        for (int k = 0; k < g_nroots; k++) if (!strcasecmp(g_roots[k].path, r.path)) dup = 1;
        if (dup) continue;   /* override_mod_path = mod_path, ...: decided once */
        if (g_nroots == MAX_ROOTS) {
            fprintf(stderr, "[paths] probe family %s (%s): more than %d families, probed as before\n", key, r.path, MAX_ROOTS);
            continue;
        }
        snprintf(r.key, sizeof r.key, "%s", key);
        char prefix[sizeof r.path + 1];
        snprintf(prefix, sizeof prefix, "%s/", r.path);
        r.state = !dir_present(r.path) && !mod_has(prefix) ? R_SKIP : R_PROBE;
        if (r.state == R_SKIP) {
            skipped++;
            fprintf(stderr, "[paths] probe skipped: %s (%s not present)\n", r.key, r.path);
        }
        g_roots[g_nroots++] = r;
    }
    fprintf(stderr, "[paths] probe skip: %d of %d families skipped; folders inside the others are decided at their first probe\n",
            skipped, g_nroots);
    pthread_mutex_unlock(&g_lock);
    __atomic_store_n(&g_ready, 1, __ATOMIC_RELEASE);
}

int ff7_probe_skip(const char *path) {
    if (!path || !__atomic_load_n(&g_ready, __ATOMIC_ACQUIRE)) return 0;
    char rel[1024];
    if (!rel_of(path, rel, sizeof rel)) return 0;
    char parts[MAX_PARTS + 2][NAME];
    const int np = split(rel, parts, MAX_PARTS + 2);
    if (np <= 0) return 0;
    int skip = 0;
    pthread_mutex_lock(&g_lock);
    const int ri = root_of(parts, np < MAX_PARTS + 2 ? np : MAX_PARTS + 2);
    if (ri >= 0) {
        const struct root *r = &g_roots[ri];
        if (r->state == R_SKIP) skip = 1;
        /* a folder inside a family that is there: <root>/<name>/... (a file right in the root is always probed) */
        else if (r->state == R_PROBE && np >= r->nparts + 2) skip = kid_skip(ri, parts[r->nparts]);
    }
    pthread_mutex_unlock(&g_lock);
    return skip;
}

void ff7_probe_skip_written(const char *path) {
    if (!path || !__atomic_load_n(&g_ready, __ATOMIC_ACQUIRE)) return;
    char rel[1024];
    if (!rel_of(path, rel, sizeof rel)) return;
    char parts[MAX_PARTS + 2][NAME];
    const int np = split(rel, parts, MAX_PARTS + 2);
    if (np <= 0) return;
    pthread_mutex_lock(&g_lock);
    const int ri = root_of(parts, np < MAX_PARTS + 2 ? np : MAX_PARTS + 2);
    if (ri >= 0 && g_roots[ri].state != R_ALL) {
        g_roots[ri].state = R_ALL;
        fprintf(stderr, "[paths] probe skip off for %s: %s is being written\n", g_roots[ri].key, rel);
    }
    pthread_mutex_unlock(&g_lock);
}

void ff7_probe_skip_test_reset(const struct ff7_probe_io *io) {
    pthread_mutex_lock(&g_lock);
    __atomic_store_n(&g_ready, 0, __ATOMIC_RELEASE);
    g_nroots = g_nkids = g_kids_full_said = 0;
    memset(&g_io, 0, sizeof g_io);
    if (io) g_io = *io;
    g_game_root[0] = 0;
    ff7_probe_skip_knob_value = -1;
    pthread_mutex_unlock(&g_lock);
}
