/* ff7_path_index.c - an in-memory index of the game folder and the mod cache (ff7_path_index.h, S1c lever 1).
 *
 * Data: one node per folder, reached from its root through its parent's entries (made at the first descent). A node
 * holds its real path, whether it is listed, a generation (bumped by every note that touches it), and its entries in
 * an open-addressed table keyed by the lower-cased name (FNV-1a). A name that differs from another only in case keeps
 * the first one seen and is marked: on a case-sensitive filesystem the mapper picks the exact spelling, so that name
 * is not answered (UNKNOWN). A removed name stays as an ABSENT entry, keeping its folder's node for a later re-create.
 *
 * Listing: with the lock released, into a table built off to the side; installed under the lock only if the node's
 * generation did not move meanwhile, else made again once, then the folder is left unlisted (UNKNOWN). A re-list keeps
 * the child nodes of folders still there (same spelling); the nodes of folders gone are marked dead and emptied.
 * Entries whose type readdir does not give (DT_LNK, DT_UNKNOWN) are typed with stat_is_dir: a symlinked folder is a
 * folder, a dangling link is a file (opening it fails for real).
 */
#if defined(_WIN32)
/* The Windows host tools (tools/hext_manifest.sh, tools/test_mods.sh on Windows) link src/mods, which notes its writes
 * here, but play nothing and have no pthread.h or dirent.h: the index stays off there. */
#include <stdio.h>
#include <string.h>
#include "ff7_path_index.h"
int ff7_pathindex_max_kb_value = -1;
void ff7_pathindex_init(int on, const char *root, const ff7pi_fs *fs) {
    (void)root; (void)fs;
    fprintf(stderr, on ? "[paths] index off: not built for Windows hosts\n" : "[paths] index off (FF7_PATH_INDEX=0)\n");
}
void ff7_pathindex_add_root(const char *dir) { (void)dir; }
int ff7_pathindex_on(void) { return 0; }
int ff7_pathindex_lookup(const char *path) { (void)path; return FF7PI_UNKNOWN; }
int ff7_pathindex_component(const char *dir, const char *name, char *out, size_t n) {
    (void)dir; (void)name; (void)out; (void)n;
    return FF7PI_UNKNOWN;
}
void ff7_pathindex_note(const char *path, int what) { (void)path; (void)what; }
int ff7_pathindex_list(const char *dir) { (void)dir; return 0; }
int ff7_pathindex_list_n(const char *dir, unsigned *files) { (void)dir; if (files) *files = 0; return 0; }
void ff7_pathindex_note_moved(const char *from, const char *to, int from_type) { (void)from; (void)to; (void)from_type; }
void ff7_pathindex_stats(ff7pi_stats *s) { if (s) memset(s, 0, sizeof *s); }
#else
#define _GNU_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include "ff7_path_index.h"

#if defined(__SWITCH__) && defined(__aarch64__)
#include "../host/ff7_perf.h"
static uint64_t pi_ticks(void) { return ff7r_perf_ticks(); }     /* cntpct_el0: ff7r_perf_freq per second */
#else
static uint64_t pi_ticks(void) {                                   /* ns, as ff7r_perf_ticks off the console */
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}
#endif

enum {
    PI_PATH = 1024,    /* a whole path, with its 0 */
    PI_NAME = 256,     /* a component, with its 0 */
    PI_COMPS = 64,     /* components of a path */
    PI_ROOTS = 8,
    PI_DEFAULT_KB = 8192,
};

struct pi_node;
struct pi_entry {
    char *name;              /* the real spelling; NULL = an empty slot */
    uint32_t hash;           /* of the lower-cased name */
    uint8_t type;            /* FF7PI_FILE, FF7PI_DIR, or FF7PI_ABSENT (removed: kept for its child node) */
    uint8_t dup;             /* another name differs from it only in case: not answered */
    uint8_t own;             /* name malloc'd by a note (else in the listing's pool) */
    struct pi_node *child;   /* a folder's node, made at the first descent */
};
struct pi_node {
    char *path;              /* the real path, absolute; set at creation, never changed or freed */
    uint32_t gen;            /* bumped by every note that touches it, and when it is reset */
    uint8_t listed, dead, nonascii;
    uint32_t cap, used;      /* table slots (a power of 2) and slots in use */
    struct pi_entry *tab;
    char *pool;              /* the listing's names */
    size_t pool_bytes, own_bytes;
};
struct pi_root { char path[PI_PATH]; size_t len; struct pi_node *node; };

/* Constant-initialised and trivially destructible (console exit path). The knob is -1 until read. */
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static int g_on;                       /* atomic: release store at init, acquire load */
static int g_ci;                       /* the filesystem matches names case-insensitively */
static ff7pi_fs g_fs;
static struct pi_root g_roots[PI_ROOTS];
static int g_nroots;
static uint64_t g_lists, g_list_ticks, g_absent, g_entries, g_bytes, g_cap_bytes, g_type_stats;
/* The stops it says once (each: 0 not hit, 1 hit and not said yet, 2 said), with the path of the first hit. Set under
 * the lock; written to stderr after it is released (unlock_and_say). */
enum { SAY_CAP, SAY_NOTE, SAY_GIVEUP, SAY_OOM, SAY_N };
static int g_say[SAY_N];
static char g_say_arg[SAY_N][PI_PATH];
int ff7_pathindex_max_kb_value = -1;   /* FF7_PATH_INDEX_MAX_KB, read at init */

static void say_once(int k, const char *arg) {   /* the lock held */
    if (g_say[k]) return;
    g_say[k] = 1;
    snprintf(g_say_arg[k], sizeof g_say_arg[k], "%s", arg ? arg : "");
}

/* ---- libc ---- */
static void *libc_opendir(const char *p) { return opendir(p); }
static int libc_readdir(void *d, char *name, size_t n, int *type) {
    for (;;) {
        struct dirent *e = readdir((DIR *)d);
        if (!e) return 0;
        if (strlen(e->d_name) >= n) continue;    /* longer than any name a lookup answers (those are UNKNOWN) */
        memcpy(name, e->d_name, strlen(e->d_name) + 1);
        *type = e->d_type == DT_DIR ? FF7PI_DIR : e->d_type == DT_REG ? FF7PI_FILE : FF7PI_UNKNOWN;
        return 1;
    }
}
static void libc_closedir(void *d) { closedir((DIR *)d); }
static int libc_stat_is_dir(const char *p) {
    struct stat st;
    if (stat(p, &st) != 0) return -1;
    return S_ISDIR(st.st_mode) ? 1 : 0;
}

/* ---- names and paths ---- */
static uint32_t name_hash(const char *s) {
    uint32_t h = 2166136261u;
    for (; *s; s++) { h ^= (uint32_t)(unsigned char)tolower((unsigned char)*s); h *= 16777619u; }
    return h;
}
/* a component a lookup can answer: not empty, "." or "..", no slash, ASCII, shorter than PI_NAME */
static int name_ok(const char *s, size_t len) {
    if (!len || len >= PI_NAME) return 0;
    if (s[0] == '.' && (len == 1 || (len == 2 && s[1] == '.'))) return 0;
    for (size_t i = 0; i < len; i++)
        if ((unsigned char)s[i] >= 0x80 || s[i] == '/' || s[i] == '\\') return 0;
    return 1;
}
/* "sdmc:/..." (a device: no '/' before its ':') */
static size_t device_len(const char *s) {
    const char *c = strchr(s, ':');
    if (!c || c == s || c[1] != '/') return 0;
    for (const char *p = s; p < c; p++) if (*p == '/') return 0;
    return (size_t)(c - s) + 1;
}
static int is_absolute(const char *s) { return s[0] == '/' || device_len(s); }
/* a + '/' + b into out: 1, or 0 when it does not fit */
static int join(char *out, size_t n, const char *a, const char *b) {
    size_t l = strlen(a);
    return snprintf(out, n, "%s%s%s", a, l && a[l - 1] == '/' ? "" : "/", b) < (int)n;
}
/* An absolute path made plain: '/' only, no empty or "." component, ".." taken off lexically, no trailing '/'. */
static int normalise(const char *in, char *out, size_t n) {
    char tmp[PI_PATH];
    if (strlen(in) >= sizeof tmp) return 0;
    snprintf(tmp, sizeof tmp, "%s", in);
    for (char *p = tmp; *p; p++) if (*p == '\\') *p = '/';
    size_t lead = device_len(tmp);
    if (!lead && tmp[0] != '/') return 0;
    char *comps[PI_COMPS];
    int nc = 0;
    char *save = NULL;
    for (char *c = strtok_r(tmp + lead, "/", &save); c; c = strtok_r(NULL, "/", &save)) {
        if (!strcmp(c, ".")) continue;
        if (!strcmp(c, "..")) { if (nc) nc--; continue; }
        if (nc == PI_COMPS) return 0;
        comps[nc++] = c;
    }
    size_t len = (size_t)snprintf(out, n, "%.*s/", (int)lead, in);
    for (int i = 0; i < nc && len < n; i++) len += (size_t)snprintf(out + len, n - len, "%s%s", i ? "/" : "", comps[i]);
    return len < n;
}

/* ---- nodes and entries (the lock held) ---- */
static uint64_t table_bytes(uint32_t cap) { return (uint64_t)cap * sizeof(struct pi_entry); }
static struct pi_entry *find(struct pi_node *n, const char *name) {
    if (!n->tab) return NULL;
    uint32_t h = name_hash(name), m = n->cap - 1;
    for (uint32_t i = h & m;; i = (i + 1) & m) {
        struct pi_entry *e = &n->tab[i];
        if (!e->name) return NULL;
        if (e->hash == h && !strcasecmp(e->name, name)) return e;
    }
}
static struct pi_entry *slot_for(struct pi_entry *tab, uint32_t cap, uint32_t h) {
    for (uint32_t i = h & (cap - 1);; i = (i + 1) & (cap - 1)) if (!tab[i].name) return &tab[i];
}
static struct pi_node *node_new(const char *path) {
    struct pi_node *n = calloc(1, sizeof *n);
    char *p = n ? strdup(path) : NULL;
    if (!p) { free(n); return NULL; }
    n->path = p;
    g_bytes += sizeof *n + strlen(p) + 1;
    return n;
}
/* the node's table, pool and own names freed (the node itself stays) */
static void drop_table(struct pi_node *n) {
    if (!n->tab) return;
    for (uint32_t i = 0; i < n->cap; i++) if (n->tab[i].name && n->tab[i].own) free(n->tab[i].name);
    g_bytes -= table_bytes(n->cap) + n->pool_bytes + n->own_bytes;
    g_entries -= n->used;
    free(n->tab); free(n->pool);
    n->tab = NULL; n->pool = NULL; n->cap = n->used = 0; n->pool_bytes = n->own_bytes = 0;
}
/* not listed any more, it and every folder below it (the table is kept to hand child nodes to the next listing) */
static void unlist_tree(struct pi_node *n) {
    n->listed = 0; n->gen++;
    for (uint32_t i = 0; i < n->cap; i++) if (n->tab[i].name && n->tab[i].child) unlist_tree(n->tab[i].child);
}
/* gone (its folder vanished from a re-listing): a lister holding it discards its listing */
static void kill_tree(struct pi_node *n) {
    n->dead = 1; n->listed = 0; n->gen++;
    for (uint32_t i = 0; i < n->cap; i++) if (n->tab[i].name && n->tab[i].child) kill_tree(n->tab[i].child);
    drop_table(n);
}
static struct pi_node *child_of(struct pi_node *n, struct pi_entry *e) {
    if (!e->child) {
        char p[PI_PATH];
        if (join(p, sizeof p, n->path, e->name) && !(e->child = node_new(p))) say_once(SAY_OOM, p);   /* too long: UNKNOWN */
    }
    return e->child;
}
/* a name a note adds to a listed folder (the table grows at 3/4) */
static struct pi_entry *add_entry(struct pi_node *n, const char *name, int type) {
    if ((n->used + 1) * 4 > n->cap * 3) {
        uint32_t cap = n->cap ? n->cap * 2 : 8;
        struct pi_entry *t = calloc(cap, sizeof *t);
        if (!t) return NULL;
        for (uint32_t i = 0; i < n->cap; i++) if (n->tab[i].name) *slot_for(t, cap, n->tab[i].hash) = n->tab[i];
        g_bytes += table_bytes(cap) - table_bytes(n->cap);
        free(n->tab);
        n->tab = t; n->cap = cap;
    }
    char *s = strdup(name);
    if (!s) return NULL;
    struct pi_entry *e = slot_for(n->tab, n->cap, name_hash(name));
    e->name = s; e->hash = name_hash(name); e->type = (uint8_t)type; e->own = 1; e->dup = 0; e->child = NULL;
    n->used++; g_entries++;
    n->own_bytes += strlen(s) + 1; g_bytes += strlen(s) + 1;
    return e;
}
static int rename_entry(struct pi_node *n, struct pi_entry *e, const char *name) {
    char *s = strdup(name);
    if (!s) return 0;
    if (e->own) { n->own_bytes -= strlen(e->name) + 1; g_bytes -= strlen(e->name) + 1; free(e->name); }
    e->name = s; e->own = 1;
    n->own_bytes += strlen(s) + 1; g_bytes += strlen(s) + 1;
    if (e->child) { kill_tree(e->child); e->child = NULL; }   /* its node has the old spelling's path */
    return 1;
}

/* ---- listing ---- */
struct pi_listing {
    struct pi_entry *tab; uint32_t cap, used; char *pool; size_t pool_bytes; int nonascii;
    uint32_t typed;   /* entries typed with a stat (readdir gave no type) */
};
static void listing_free(struct pi_listing *L) { free(L->tab); free(L->pool); memset(L, 0, sizeof *L); }
static uint64_t listing_bytes(const struct pi_listing *L) { return table_bytes(L->cap) + L->pool_bytes; }

/* The folder at path read into L (no lock held: it calls the filesystem). 1 read, 0 not (opendir failed), -1 no memory. */
static int read_listing(const char *path, struct pi_listing *L) {
    memset(L, 0, sizeof *L);
    void *d = g_fs.opendir(path);
    if (!d) return 0;
    size_t pcap = 0, plen = 0, ncap = 0, n = 0;
    char *pool = NULL;
    size_t *offs = NULL;
    uint8_t *types = NULL;
    char name[PI_NAME];
    int type, ok = 1;
    while (ok && g_fs.readdir(d, name, sizeof name, &type) == 1) {
        if (!strcmp(name, ".") || !strcmp(name, "..")) continue;
        size_t l = strlen(name);
        if (type != FF7PI_FILE && type != FF7PI_DIR) {   /* a symlink, or a filesystem without d_type */
            char p[PI_PATH];
            type = join(p, sizeof p, path, name) && g_fs.stat_is_dir(p) == 1 ? FF7PI_DIR : FF7PI_FILE;
            L->typed++;   /* FF7_PERF: on a card whose readdir gives no d_type, every entry costs this stat */
        }
        for (size_t i = 0; i < l; i++) if ((unsigned char)name[i] >= 0x80) L->nonascii = 1;
        if (plen + l + 1 > pcap) {
            size_t c = pcap ? pcap * 2 : 1024;
            while (c < plen + l + 1) c *= 2;
            char *np = realloc(pool, c);
            if (!np) { ok = 0; break; }
            pool = np; pcap = c;
        }
        if (n == ncap) {
            size_t c = ncap ? ncap * 2 : 64;
            size_t *no = realloc(offs, c * sizeof *no);
            if (no) offs = no;
            uint8_t *nt = no ? realloc(types, c) : NULL;
            if (nt) types = nt;
            if (!no || !nt) { ok = 0; break; }
            ncap = c;
        }
        memcpy(pool + plen, name, l + 1);
        offs[n] = plen; types[n] = (uint8_t)type; n++;
        plen += l + 1;
    }
    g_fs.closedir(d);
    uint32_t cap = 8;
    while (ok && cap * 3 < n * 4 + 4) cap *= 2;
    struct pi_entry *tab = ok ? calloc(cap, sizeof *tab) : NULL;
    if (!tab) { free(pool); free(offs); free(types); return -1; }
    uint32_t used = 0;
    for (size_t i = 0; i < n; i++) {
        char *s = pool + offs[i];
        uint32_t h = name_hash(s);
        struct pi_entry *e = NULL;
        for (uint32_t j = h & (cap - 1); tab[j].name; j = (j + 1) & (cap - 1))
            if (tab[j].hash == h && !strcasecmp(tab[j].name, s)) { e = &tab[j]; break; }
        if (e) { e->dup = 1; continue; }   /* the first spelling seen stays, marked */
        e = slot_for(tab, cap, h);
        e->name = s; e->hash = h; e->type = types[i];
        used++;
    }
    free(offs); free(types);
    L->tab = tab; L->cap = cap; L->used = used; L->pool = pool; L->pool_bytes = pcap;
    return 1;
}

/* L becomes n's table: child nodes of folders still there (same spelling) move over, the others die */
static void install(struct pi_node *n, struct pi_listing *L) {
    for (uint32_t i = 0; i < n->cap; i++) {
        struct pi_entry *o = &n->tab[i];
        if (!o->name || !o->child) continue;
        struct pi_entry *e = NULL;
        uint32_t h = o->hash;
        for (uint32_t j = h & (L->cap - 1); L->tab[j].name; j = (j + 1) & (L->cap - 1))
            if (L->tab[j].hash == h && !strcasecmp(L->tab[j].name, o->name)) { e = &L->tab[j]; break; }
        if (e && e->type == FF7PI_DIR && !strcmp(e->name, o->name)) e->child = o->child;
        else kill_tree(o->child);
        o->child = NULL;
    }
    drop_table(n);
    n->tab = L->tab; n->cap = L->cap; n->used = L->used; n->pool = L->pool; n->pool_bytes = L->pool_bytes;
    n->nonascii = (uint8_t)L->nonascii;
    g_bytes += listing_bytes(L);
    g_entries += L->used;
    n->listed = 1;
    memset(L, 0, sizeof *L);
}

/* n listed, made now if not: 1 listed, 0 not (UNKNOWN). Called and returns with the lock held; releases it to list. */
static int ensure_listed(struct pi_node *n) {
    for (int attempt = 0; attempt < 2; attempt++) {
        if (n->dead) return 0;
        if (n->listed) return 1;
        if (g_bytes >= g_cap_bytes) { say_once(SAY_CAP, NULL); return 0; }
        uint32_t gen0 = n->gen;
        struct pi_listing L;
        pthread_mutex_unlock(&g_lock);
        uint64_t t0 = pi_ticks();
        int ok = read_listing(n->path, &L);   /* n->path never changes; -1: no memory */
        uint64_t dt = pi_ticks() - t0;
        pthread_mutex_lock(&g_lock);
        g_lists++; g_list_ticks += dt; g_type_stats += L.typed;
        if (ok < 0) say_once(SAY_OOM, n->path);
        if (ok <= 0) return 0;
        if (n->listed) { listing_free(&L); return 1; }   /* another thread's, made meanwhile */
        if (n->gen != gen0 || n->dead) { listing_free(&L); continue; }   /* a note landed: made again once */
        uint64_t old = n->tab ? table_bytes(n->cap) + n->pool_bytes + n->own_bytes : 0;
        if (g_bytes - old + listing_bytes(&L) > g_cap_bytes) {
            listing_free(&L);
            say_once(SAY_CAP, NULL);
            return 0;
        }
        install(n, &L);
        return 1;
    }
    say_once(SAY_GIVEUP, n->path);   /* both listings had a note land on them */
    return 0;
}

/* ---- paths to nodes (the lock held) ---- */
/* a (al bytes) is the root r or under it, in the filesystem's case rule */
static int under_root(const char *a, size_t al, const char *r, size_t rl) {
    if (al < rl || (g_ci ? strncasecmp(a, r, rl) : strncmp(a, r, rl)) != 0) return 0;
    return al == rl || a[rl] == '/' || r[rl - 1] == '/';
}
/* path -> its root and components (in buf). 1 resolved; 0 UNKNOWN (outside the roots, a component not answered).
 * Empty components are collapsed, as normalise does ("a//b" and "a/b/" are "a/b" and "a"): FFNx's fourth direct-mode
 * form spells "<game>/direct/char//AACD.P" when lgp_current_dir is empty (S1c Task 18). "." and ".." stay refused. */
static int resolve(const char *path, char *buf, size_t bn, int *ri, char **comps, int *nc) {
    if (!path || !*path || strlen(path) >= bn || !g_nroots) return 0;
    snprintf(buf, bn, "%s", path);
    for (char *p = buf; *p; p++) if (*p == '\\') *p = '/';
    char *rel = buf;
    *ri = 0;
    if (is_absolute(buf)) {
        int best = -1;
        for (int i = 0; i < g_nroots; i++) {
            const struct pi_root *r = &g_roots[i];
            if (!under_root(buf, strlen(buf), r->path, r->len)) continue;
            if (best < 0 || r->len > g_roots[best].len) best = i;
        }
        if (best < 0) return 0;
        *ri = best;
        rel = buf + g_roots[best].len;
        if (*rel == '/') rel++;
    }
    *nc = 0;
    if (!*rel) return 1;
    for (char *c = rel;;) {
        char *s = strchr(c, '/');
        size_t l = s ? (size_t)(s - c) : strlen(c);
        if (!l) {                    /* an empty component: collapsed */
            if (!s) break;
            c = s + 1;
            continue;
        }
        if (!name_ok(c, l) || *nc == PI_COMPS) return 0;
        comps[(*nc)++] = c;
        if (!s) break;
        *s = 0;
        c = s + 1;
    }
    return 1;
}
/* The type at comps[0..nc) under root ri; *dir_out = its node when it is a folder. */
static int walk(int ri, char **comps, int nc, struct pi_node **dir_out) {
    struct pi_node *n = g_roots[ri].node;
    if (!nc) {
        if (!ensure_listed(n)) return FF7PI_UNKNOWN;
        if (dir_out) *dir_out = n;
        return FF7PI_DIR;
    }
    for (int i = 0; i < nc; i++) {
        if (!ensure_listed(n)) return FF7PI_UNKNOWN;
        struct pi_entry *e = find(n, comps[i]);
        if (!e || e->type == FF7PI_ABSENT) return n->nonascii ? FF7PI_UNKNOWN : FF7PI_ABSENT;
        if (e->dup) return FF7PI_UNKNOWN;
        if (i == nc - 1) {
            if (e->type == FF7PI_DIR && dir_out && !(*dir_out = child_of(n, e))) return FF7PI_UNKNOWN;
            return e->type;
        }
        if (e->type != FF7PI_DIR) return FF7PI_ABSENT;   /* a file used as a folder */
        if (!(n = child_of(n, e))) return FF7PI_UNKNOWN;
    }
    return FF7PI_UNKNOWN;
}
/* the slow path: copies what is due (its buffers stay off the common path's stack), releases the lock, writes it */
__attribute__((noinline)) static void unlock_and_say_due(void) {
    int due[SAY_N] = {0};
    char arg[SAY_N][PI_PATH];
    for (int k = 0; k < SAY_N; k++)
        if (g_say[k] == 1) { g_say[k] = 2; due[k] = 1; memcpy(arg[k], g_say_arg[k], sizeof arg[k]); }
    uint64_t kb = g_cap_bytes / 1024;
    pthread_mutex_unlock(&g_lock);
    if (due[SAY_CAP])
        fprintf(stderr, "[paths] index cap reached (FF7_PATH_INDEX_MAX_KB=%llu): folders not listed yet are looked up on "
                        "the card\n", (unsigned long long)kb);
    if (due[SAY_NOTE])
        fprintf(stderr, "[paths] index: a write it cannot place (%s): every root is listed again (said once)\n", arg[SAY_NOTE]);
    if (due[SAY_GIVEUP])
        fprintf(stderr, "[paths] index: a listing given up after writes landed on it twice (%s): looked up on the card "
                        "until a later listing holds (said once)\n", arg[SAY_GIVEUP]);
    if (due[SAY_OOM])
        fprintf(stderr, "[paths] index: no memory (%s): that folder is looked up on the card until it can be listed "
                        "(said once)\n", arg[SAY_OOM]);
}
/* releases the lock, then says what is pending (the cap, a write not placed, a listing given up, no memory) */
static void unlock_and_say(void) {
    for (int k = 0; k < SAY_N; k++)
        if (g_say[k] == 1) { unlock_and_say_due(); return; }
    pthread_mutex_unlock(&g_lock);
}

/* ---- the interface ---- */
int ff7_pathindex_on(void) { return __atomic_load_n(&g_on, __ATOMIC_ACQUIRE); }

void ff7_pathindex_init(int on, const char *root, const ff7pi_fs *fs) {
    pthread_mutex_lock(&g_lock);
    __atomic_store_n(&g_on, 0, __ATOMIC_RELEASE);
    g_nroots = 0;   /* a second init (tests only) leaves the old nodes behind: never freed */
    g_lists = g_list_ticks = g_absent = g_entries = g_bytes = g_type_stats = 0;
    for (int k = 0; k < SAY_N; k++) g_say[k] = 0;
    pthread_mutex_unlock(&g_lock);

    const char *e = getenv("FF7_PATH_INDEX_MAX_KB");
    long kb = PI_DEFAULT_KB;
    if (e) {
        char *end = NULL;
        long v = strtol(e, &end, 10);
        if (end && end != e && !*end && v >= 1 && v <= (1L << 22)) kb = v;
        else fprintf(stderr, "[paths] FF7_PATH_INDEX_MAX_KB=%s ignored (a whole number of KB, 1 to 4194304): %d\n", e,
                     PI_DEFAULT_KB);
    }
    ff7_pathindex_max_kb_value = (int)kb;
    if (!on) { fprintf(stderr, "[paths] index off (FF7_PATH_INDEX=0)\n"); return; }
    char r[PI_PATH];
    if (!root || !is_absolute(root) || !normalise(root, r, sizeof r)) {
        fprintf(stderr, "[paths] index off: the game folder \"%s\" is not an absolute path\n", root ? root : "(null)");
        return;
    }
    ff7pi_fs ops = {libc_opendir, libc_readdir, libc_closedir, libc_stat_is_dir};
    if (fs) {
        if (fs->opendir) ops.opendir = fs->opendir;
        if (fs->readdir) ops.readdir = fs->readdir;
        if (fs->closedir) ops.closedir = fs->closedir;
        if (fs->stat_is_dir) ops.stat_is_dir = fs->stat_is_dir;
    }
    /* the case probe: the root with its last component that has a letter in another case */
    char probe[PI_PATH];
    snprintf(probe, sizeof probe, "%s", r);
    int ci = 0, probed = 0;
    for (char *end = probe + strlen(probe); end > probe && !probed;) {
        char *start = end;
        while (start > probe && start[-1] != '/') start--;
        int changed = 0;
        for (char *p = start; p < end; p++) if (islower((unsigned char)*p)) { *p = (char)toupper((unsigned char)*p); changed = 1; }
        if (!changed)
            for (char *p = start; p < end; p++) if (isupper((unsigned char)*p)) { *p = (char)tolower((unsigned char)*p); changed = 1; }
        if (changed) { ci = ops.stat_is_dir(probe) == 1; probed = 1; break; }
        end = start > probe ? start - 1 : probe;
    }
    pthread_mutex_lock(&g_lock);
    g_fs = ops;
    g_ci = ci;
    g_cap_bytes = (uint64_t)kb * 1024;
    snprintf(g_roots[0].path, sizeof g_roots[0].path, "%s", r);
    g_roots[0].len = strlen(r);
    g_roots[0].node = node_new(r);
    int ok = g_roots[0].node != NULL;
    if (ok) g_nroots = 1;
    pthread_mutex_unlock(&g_lock);
    if (!ok) { fprintf(stderr, "[paths] index off: no memory\n"); return; }
    __atomic_store_n(&g_on, 1, __ATOMIC_RELEASE);
    fprintf(stderr, "[paths] index on: %s (%s%s), cap %ld KB\n", r, ci ? "case-insensitive" : "case-sensitive",
            probed ? "" : ": no letter in the path to probe", kb);
}

void ff7_pathindex_add_root(const char *dir) {
    if (!ff7_pathindex_on() || !dir || !*dir) return;
    char abs[PI_PATH], r[PI_PATH];
    pthread_mutex_lock(&g_lock);
    int fits = is_absolute(dir) ? snprintf(abs, sizeof abs, "%s", dir) < (int)sizeof abs
                                : join(abs, sizeof abs, g_roots[0].path, dir);
    pthread_mutex_unlock(&g_lock);
    if (!fits || !normalise(abs, r, sizeof r)) { fprintf(stderr, "[paths] index root \"%s\" not added: too long\n", dir); return; }
    int there = g_fs.stat_is_dir(r) == 1;
    const char *why = NULL;
    pthread_mutex_lock(&g_lock);
    size_t l = strlen(r);
    for (int i = 0; i < g_nroots && !why; i++) {
        const struct pi_root *o = &g_roots[i];
        if (under_root(r, l, o->path, o->len) || under_root(o->path, o->len, r, l))
            why = l == o->len ? "already a root" : "inside or around another root";
    }
    if (!why && g_nroots == PI_ROOTS) why = "too many roots";
    struct pi_node *n = why ? NULL : node_new(r);
    if (!why && !n) why = "no memory";
    if (n) {
        snprintf(g_roots[g_nroots].path, sizeof g_roots[0].path, "%s", r);
        g_roots[g_nroots].len = l;
        g_roots[g_nroots].node = n;
        g_nroots++;
    }
    pthread_mutex_unlock(&g_lock);
    if (why) fprintf(stderr, "[paths] index root %s not added: %s\n", r, why);
    else fprintf(stderr, "[paths] index root added: %s%s\n", r, there ? "" : " (not there yet: listed when it is)");
}

int ff7_pathindex_lookup(const char *path) {
    if (!ff7_pathindex_on()) return FF7PI_UNKNOWN;
    char buf[PI_PATH], *comps[PI_COMPS];
    int ri, nc, r = FF7PI_UNKNOWN;
    pthread_mutex_lock(&g_lock);
    if (resolve(path, buf, sizeof buf, &ri, comps, &nc)) r = walk(ri, comps, nc, NULL);
    if (r == FF7PI_ABSENT) g_absent++;
    unlock_and_say();
    return r;
}

int ff7_pathindex_component(const char *dir, const char *name, char *out, size_t n) {
    if (!ff7_pathindex_on() || !name || !name_ok(name, strlen(name)) || !out || strlen(name) >= n) return FF7PI_UNKNOWN;
    char buf[PI_PATH], *comps[PI_COMPS];
    int ri = 0, nc = 0, r = FF7PI_UNKNOWN;
    struct pi_node *d = NULL;
    pthread_mutex_lock(&g_lock);
    int ok = !dir || !*dir || !strcmp(dir, ".") ? g_nroots > 0 : resolve(dir, buf, sizeof buf, &ri, comps, &nc);
    int t = ok ? walk(ri, comps, nc, &d) : FF7PI_UNKNOWN;
    if (t == FF7PI_FILE || t == FF7PI_ABSENT) r = FF7PI_ABSENT;   /* in a file, or in a folder not there */
    else if (t == FF7PI_DIR && ensure_listed(d)) {
        struct pi_entry *e = find(d, name);
        if (!e || e->type == FF7PI_ABSENT) r = d->nonascii ? FF7PI_UNKNOWN : FF7PI_ABSENT;
        else if (!e->dup) {
            /* the spelling the mapper's match_component gives: as written where its exact stat finds the file (a
             * case-insensitive filesystem), else the real one from its scan */
            const char *s = g_ci ? name : e->name;
            if (strlen(s) < n) { memcpy(out, s, strlen(s) + 1); r = e->type; }
        }
    }
    if (r == FF7PI_ABSENT) { memcpy(out, name, strlen(name) + 1); g_absent++; }
    unlock_and_say();
    return r;
}

/* the note's work (the lock held). An unlisted folder still hands its child nodes to its next listing (install), so
 * the walk goes on through any entry that has a node, listed or not, and only stops where nothing below is known. */
static void note_locked(int ri, char **comps, int nc, int what) {
    struct pi_node *n = g_roots[ri].node;
    if (!nc) { unlist_tree(n); return; }   /* the root itself: everything listed again */
    for (int i = 0; i < nc - 1; i++) {
        struct pi_entry *e = find(n, comps[i]);
        int odd = !e || e->type != FF7PI_DIR || e->dup;   /* the index has no such folder: made quietly */
        if (odd) { n->listed = 0; n->gen++; }
        if (!e || !e->child) {
            if (!odd) n->gen++;   /* a listing running here is made again */
            return;               /* no node below: nothing known there */
        }
        n = e->child;
    }
    n->gen++;
    const char *name = comps[nc - 1];
    struct pi_entry *e = find(n, name);
    if (!n->listed) {   /* the next listing decides; what was known below this name is listed again too */
        if (e && e->child && what != FF7PI_CREATED_FILE) unlist_tree(e->child);
        return;
    }
    int other_spelling = e && strcmp(e->name, name) && !g_ci;   /* another file, on a case-sensitive filesystem */
    if (e && e->dup) { n->listed = 0; return; }
    switch (what) {
    case FF7PI_CREATED_FILE:
    case FF7PI_CREATED_DIR: {
        int type = what == FF7PI_CREATED_FILE ? FF7PI_FILE : FF7PI_DIR;
        if (!e) {
            if (!add_entry(n, name, type)) { n->listed = 0; say_once(SAY_OOM, n->path); }   /* listed again */
            return;
        }
        if (e->type == FF7PI_ABSENT && other_spelling) {   /* removed, made again in another spelling */
            if (!rename_entry(n, e, name)) { n->listed = 0; say_once(SAY_OOM, n->path); return; }
        } else if (other_spelling) {                       /* another file beside it */
            e->dup = 1;
            return;
        }
        if (type == FF7PI_FILE && e->child) { kill_tree(e->child); e->child = NULL; }
        if (type == FF7PI_DIR && e->child) unlist_tree(e->child);   /* what is in it now: listed at the next lookup */
        e->type = (uint8_t)type;
        return;
    }
    case FF7PI_REMOVED:
        if (!e) return;
        if (other_spelling) { n->listed = 0; return; }
        e->type = FF7PI_ABSENT;
        if (e->child) unlist_tree(e->child);
        return;
    default:   /* FF7PI_CHANGED: the folder holding it listed again, and the path's own listing if it is a folder */
        n->listed = 0;
        if (e && e->child) unlist_tree(e->child);
        return;
    }
}

/* A write's path with its empty and "." components taken off (the same file: "save/sub/", "./save//x"), into out.
 * 0 when it cannot be placed: a ".." (a symlink makes ".." more than text), or too long. */
static int tidy(const char *in, char *out, size_t n) {
    char tmp[PI_PATH];
    if (strlen(in) >= sizeof tmp) return 0;
    snprintf(tmp, sizeof tmp, "%s", in);
    for (char *p = tmp; *p; p++) if (*p == '\\') *p = '/';
    size_t lead = device_len(tmp);           /* "sdmc:" */
    if (lead) lead++;                        /* and its '/' */
    else if (tmp[0] == '/') lead = 1;
    size_t len = (size_t)snprintf(out, n, "%.*s", (int)lead, tmp);
    char *save = NULL;
    for (char *c = strtok_r(tmp + lead, "/", &save); c; c = strtok_r(NULL, "/", &save)) {
        if (!strcmp(c, ".")) continue;
        if (!strcmp(c, "..")) return 0;
        if (len >= n) return 0;
        len += (size_t)snprintf(out + len, n - len, "%s%s", len > lead ? "/" : "", c);
    }
    return len < n;
}

void ff7_pathindex_note(const char *path, int what) {
    if (!ff7_pathindex_on() || !path || !*path) return;
    char buf[PI_PATH], *comps[PI_COMPS], tidied[PI_PATH];
    int ri, nc;
    int tidy_ok = tidy(path, tidied, sizeof tidied);
    pthread_mutex_lock(&g_lock);
    if (tidy_ok && resolve(tidied, buf, sizeof buf, &ri, comps, &nc)) note_locked(ri, comps, nc, what);
    else {
        /* Outside every root (absolute, no ".."): ignored. Anything else it cannot place (a "..", which may lead into
         * any root, a non-ASCII name, too long): every root is listed again, all of it. Rare, and always sound. */
        int outside = tidy_ok && is_absolute(tidied);
        for (int i = 0; outside && i < g_nroots; i++)
            if (under_root(tidied, strlen(tidied), g_roots[i].path, g_roots[i].len)) outside = 0;
        if (!outside && g_nroots) {
            for (int i = 0; i < g_nroots; i++) unlist_tree(g_roots[i].node);
            say_once(SAY_NOTE, path);
        }
    }
    unlock_and_say();
}

void ff7_pathindex_note_moved(const char *from, const char *to, int from_type) {
    ff7_pathindex_note(from, FF7PI_REMOVED);
    ff7_pathindex_note(to, from_type == FF7PI_FILE ? FF7PI_CREATED_FILE : from_type == FF7PI_DIR ? FF7PI_CREATED_DIR
                                                                                                 : FF7PI_CHANGED);
}

int ff7_pathindex_list_n(const char *dir, unsigned *files) {
    if (files) *files = 0;
    if (!ff7_pathindex_on()) return 0;
    char buf[PI_PATH], *comps[PI_COMPS];
    int ri = 0, nc = 0, r = 0;
    struct pi_node *d = NULL;
    pthread_mutex_lock(&g_lock);
    int ok = !dir || !*dir || !strcmp(dir, ".") ? g_nroots > 0 : resolve(dir, buf, sizeof buf, &ri, comps, &nc);
    if (ok && walk(ri, comps, nc, &d) == FF7PI_DIR) r = ensure_listed(d);
    if (r && files)
        for (uint32_t i = 0; i < d->cap; i++) if (d->tab[i].name && d->tab[i].type == FF7PI_FILE) (*files)++;
    unlock_and_say();
    return r;
}
int ff7_pathindex_list(const char *dir) { return ff7_pathindex_list_n(dir, NULL); }

void ff7_pathindex_stats(ff7pi_stats *s) {
    if (!s) return;
    pthread_mutex_lock(&g_lock);
    s->lists = g_lists; s->list_ticks = g_list_ticks; s->absent = g_absent; s->entries = g_entries; s->bytes = g_bytes;
    s->type_stats = g_type_stats;
    pthread_mutex_unlock(&g_lock);
}
#endif /* !_WIN32 */
