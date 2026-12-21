/*
 * ff7_pfile_mem.h - the game's generated .p files kept in memory (FF7_PFILES_RAM; S1c Task 18). Header only; FFNx's
 * open_file and close_file use it (patches/ffnx/nx-0025, src/ff7/file.cpp), tests/nx/test_pfile_mem.c tests it.
 *
 * At every battle's 3D-data init (and once at boot) the game builds its 16 polygon-type .p files (TF2D.P ... SGT3D.P):
 * 0x670DA4 opens each one in CREATE mode ("w+b"), writes it, closes it, then reads it straight back with load_p_file.
 * On Switch 1 that was 32 opens, 32 stats and 16 write+close cycles on the card per battle, about 190-270 ms of a
 * ~480 ms battle-entry frame (docs/NX_NOTES.md, "Loading stops (S1c)", the battle's generated .P files). The files
 * hold nothing the next run needs: the game makes them again before it reads them.
 *
 * Here a create of such a file gets a FILE over a growable memory buffer (newlib's and the BSDs' funopen: devkitA64's
 * newlib and macOS both have it, and it needs no fixed size as fmemopen would); its close keeps the bytes in a table
 * keyed by the file's normalised name, replacing the copy before. A later read of the name gets a FILE over a copy of
 * them. Nothing reaches the card. Which files: FFNx's own cache-file rule (redirect.cpp: a name with ".p" in it),
 * judged on the name under the game folder (ff7_pmem_cache_file: never on the folder's own path), in CREATE mode, with
 * no mod replacing the name; the caller decides that (nx-0025).
 *
 * Exit-path rules: the table's nodes are malloc'd and never freed (a process-lifetime table, nothing to destroy at
 * exit), its lock is a constant-initialised mutex, and nothing here registers an exit handler or makes a thread. A
 * node's copy is freed when the next close of its name replaces it; a reader holds its own copy, so a replacement never
 * frees bytes a reader still reads.
 */
#ifndef FF7_PFILE_MEM_H
#define FF7_PFILE_MEM_H
#include <ctype.h>
#include <errno.h>
#include <pthread.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* funopen: newlib (devkitA64), macOS and the BSDs, Android's bionic. Elsewhere the table is off (the caller says so). */
#if defined(__SWITCH__) || defined(__APPLE__) || defined(__ANDROID__) || defined(__FreeBSD__) || defined(_NEWLIB_VERSION)
#define FF7_PMEM_HAVE 1
#else
#define FF7_PMEM_HAVE 0
#endif

#define FF7_PMEM_KEY 512   /* a normalised name's room, its NUL included; a longer one is not kept */
#define FF7_PMEM_DEFAULT 1 /* FF7_PFILES_RAM unset */

typedef struct ff7_pmem_node {
    struct ff7_pmem_node *next;
    char *data;              /* the last copy closed under this name (malloc'd), NULL when none */
    size_t len;
    int valid;               /* a copy to read: 0 before the first close, or after a write that did not come here */
    unsigned closes;         /* copies closed under this name so far */
    char key[FF7_PMEM_KEY];
} ff7_pmem_node;

/* The table (one per program: only FFNx's file.cpp includes this, and each test). */
static ff7_pmem_node *ff7_pmem_head;
static pthread_mutex_t ff7_pmem_lock = PTHREAD_MUTEX_INITIALIZER;

/* FF7_PFILES_RAM's text: 1 (on) or 0 (off); -1 when not understood (the caller uses the default and says so). Unset or
 * empty: the default. Blanks around it are ignored. */
static inline int ff7_pmem_parse(const char *e)
{
    if (!e) return FF7_PMEM_DEFAULT;
    while (*e == ' ' || *e == '\t') e++;
    if (!*e) return FF7_PMEM_DEFAULT;
    const char c = *e++;
    while (*e == ' ' || *e == '\t' || *e == '\r' || *e == '\n') e++;
    if (*e || (c != '0' && c != '1')) return -1;
    return c - '0';
}

/* The key of a file name: '\\' as '/', empty and "." components taken off, ASCII lower-cased (the card's filesystems and
 * the path mapping match names in any case). 1, or 0 when it does not fit or holds a ".." (not kept then). */
static inline int ff7_pmem_key(const char *name, char *out, size_t n)
{
    if (!name || !*name || !n) return 0;
    size_t len = 0, at = 0;
    const size_t nl = strlen(name);
    if (name[0] == '/' || name[0] == '\\') {
        if (n < 2) return 0;
        out[len++] = '/';
    }
    while (at < nl) {
        while (at < nl && (name[at] == '/' || name[at] == '\\')) at++;
        size_t end = at;
        while (end < nl && name[end] != '/' && name[end] != '\\') end++;
        const size_t cl = end - at;
        if (cl == 1 && name[at] == '.') { at = end; continue; }
        if (cl == 2 && name[at] == '.' && name[at + 1] == '.') return 0;
        if (cl) {
            const int sep = len && out[len - 1] != '/';
            if (len + sep + cl + 1 > n) return 0;
            if (sep) out[len++] = '/';
            for (size_t i = 0; i < cl; i++) out[len++] = (char)tolower((unsigned char)name[at + i]);
        }
        at = end;
    }
    if (!len || (len == 1 && out[0] == '/')) return 0;
    out[len] = 0;
    return 1;
}

/* FFNx's cache-file rule (redirect.cpp: ".p" in the name, any case) on the part of key under root, both keys
 * (ff7_pmem_key): 1 when that part has ".p" in it, 0 when it has not, -1 when key is not under root (or either is
 * missing). The game folder's own path is never judged: a folder such as ".../ff7.pc" must not make every file under
 * it a cache file. */
static inline int ff7_pmem_cache_file(const char *key, const char *root)
{
    if (!key || !root || !*root) return -1;
    const size_t rl = strlen(root);
    const int slash = root[rl - 1] == '/';   /* "/" as the root */
    if (strncmp(key, root, rl) || (!slash && key[rl] != '/')) return -1;
    const char *rel = key + rl + (slash ? 0 : 1);
    if (!*rel) return -1;
    return strstr(rel, ".p") != NULL;
}

/* the node of key (the lock held), made when make is set; NULL when there is none (or no memory to make it) */
static inline ff7_pmem_node *ff7_pmem_node_of(const char *key, int make)
{
    for (ff7_pmem_node *p = ff7_pmem_head; p; p = p->next)
        if (!strcmp(p->key, key)) return p;
    if (!make) return NULL;
    ff7_pmem_node *p = (ff7_pmem_node *)malloc(sizeof *p);   /* never freed: the table lives as long as the program */
    if (!p) return NULL;
    memset(p, 0, sizeof *p);
    snprintf(p->key, sizeof p->key, "%s", key);
    p->next = ff7_pmem_head;
    ff7_pmem_head = p;
    return p;
}

#if FF7_PMEM_HAVE
/* funopen's callback types: newlib's sizes are _READ_WRITE_BUFSIZE_TYPE (size_t on devkitPro), its offsets _fpos64_t
 * with __LARGE64_FILES; the BSDs' and macOS's are int and fpos_t */
#ifdef _READ_WRITE_BUFSIZE_TYPE
typedef _READ_WRITE_BUFSIZE_TYPE ff7_pmem_size_t;
#else
typedef int ff7_pmem_size_t;
#endif
#if defined(_NEWLIB_VERSION) && defined(__LARGE64_FILES)
typedef _fpos64_t ff7_pmem_pos_t;
#else
typedef fpos_t ff7_pmem_pos_t;
#endif

/* one open file: a writer's growing buffer (committed under key at its close), or a reader's own copy */
typedef struct {
    char *buf;
    size_t len, cap, pos;
    ff7_pmem_node *node;     /* a writer's node (made at its create, so its close cannot fail) */
} ff7_pmem_file;

static inline int ff7_pmem_read_cb(void *c, char *b, ff7_pmem_size_t n)
{
    ff7_pmem_file *f = (ff7_pmem_file *)c;
    if ((long long)n < 0) { errno = EINVAL; return -1; }
    size_t k = f->pos < f->len ? f->len - f->pos : 0;
    if (k > (size_t)n) k = (size_t)n;
    if (k > 0x7fffffff) k = 0x7fffffff;
    if (k) memcpy(b, f->buf + f->pos, k);
    f->pos += k;
    return (int)k;
}

static inline int ff7_pmem_write_cb(void *c, const char *b, ff7_pmem_size_t n)
{
    ff7_pmem_file *f = (ff7_pmem_file *)c;
    if (!f->node) { errno = EBADF; return -1; }   /* a reader's copy */
    if ((long long)n < 0) { errno = EINVAL; return -1; }
    size_t k = (size_t)n;
    if (k > 0x7fffffff) k = 0x7fffffff;
    const size_t end = f->pos + k;
    if (end < f->pos) { errno = EFBIG; return -1; }
    if (end > f->cap) {
        size_t cap = f->cap ? f->cap : 4096;
        while (cap < end) {
            if (cap > ((size_t)-1) / 2) { errno = EFBIG; return -1; }
            cap *= 2;
        }
        char *nb = (char *)realloc(f->buf, cap);
        if (!nb) { errno = ENOMEM; return -1; }
        f->buf = nb;
        f->cap = cap;
    }
    if (f->pos > f->len) memset(f->buf + f->len, 0, f->pos - f->len);   /* a seek past the end, then a write */
    memcpy(f->buf + f->pos, b, k);
    f->pos = end;
    if (end > f->len) f->len = end;
    return (int)k;
}

static inline ff7_pmem_pos_t ff7_pmem_seek_cb(void *c, ff7_pmem_pos_t off, int whence)
{
    ff7_pmem_file *f = (ff7_pmem_file *)c;
    long long base = whence == SEEK_SET ? 0 : whence == SEEK_CUR ? (long long)f->pos : whence == SEEK_END ? (long long)f->len
                                                                                                         : -1;
    if (base < 0) { errno = EINVAL; return -1; }
    const long long to = base + (long long)off;
    if (to < 0) { errno = EINVAL; return -1; }
    f->pos = (size_t)to;
    return (ff7_pmem_pos_t)to;
}

static inline int ff7_pmem_close_cb(void *c)
{
    ff7_pmem_file *f = (ff7_pmem_file *)c;
    if (f->node) {   /* a writer: its bytes become the name's copy, the one before freed */
        pthread_mutex_lock(&ff7_pmem_lock);
        char *old = f->node->data;
        f->node->data = f->buf;
        f->node->len = f->len;
        f->node->valid = 1;
        f->node->closes++;
        pthread_mutex_unlock(&ff7_pmem_lock);
        free(old);
    } else {
        free(f->buf);
    }
    free(f);
    return 0;
}

/* A create of key: an empty file in memory (read, write and seek, as "w+b"), kept under key when it is closed. NULL
 * when there is no memory for it (errno ENOMEM; the caller opens the card's file as before and says so). */
static inline FILE *ff7_pmem_create(const char *key)
{
    ff7_pmem_file *f = (ff7_pmem_file *)calloc(1, sizeof *f);
    if (!f) { errno = ENOMEM; return NULL; }
    pthread_mutex_lock(&ff7_pmem_lock);
    f->node = ff7_pmem_node_of(key, 1);
    pthread_mutex_unlock(&ff7_pmem_lock);
    FILE *fp = f->node ? funopen(f, ff7_pmem_read_cb, ff7_pmem_write_cb, ff7_pmem_seek_cb, ff7_pmem_close_cb) : NULL;
    if (!fp) { free(f); errno = ENOMEM; return NULL; }
    return fp;
}

/* A read of key: a FILE over a copy of the last copy closed under it (read and seek; a write fails). NULL with *have 0
 * when no copy is kept (none made this run, or dropped: the caller reads the card's file as before); NULL with *have 1
 * when there is no memory for the copy (errno ENOMEM). */
static inline FILE *ff7_pmem_open_read(const char *key, int *have)
{
    *have = 0;
    pthread_mutex_lock(&ff7_pmem_lock);
    ff7_pmem_node *p = ff7_pmem_node_of(key, 0);
    if (!p || !p->valid) { pthread_mutex_unlock(&ff7_pmem_lock); return NULL; }
    *have = 1;
    ff7_pmem_file *f = (ff7_pmem_file *)calloc(1, sizeof *f);
    char *copy = f ? (char *)malloc(p->len ? p->len : 1) : NULL;
    if (copy && p->len) memcpy(copy, p->data, p->len);
    const size_t len = p->len;
    pthread_mutex_unlock(&ff7_pmem_lock);
    FILE *fp = copy ? funopen(f, ff7_pmem_read_cb, NULL, ff7_pmem_seek_cb, ff7_pmem_close_cb) : NULL;
    if (!fp) { free(copy); free(f); errno = ENOMEM; return NULL; }
    f->buf = copy;
    f->len = f->cap = len;
    return fp;
}
#endif /* FF7_PMEM_HAVE */

/* A write of key that did not come here (another open mode, or the copy could not be made): the kept copy is stale, so
 * later reads go to the card. 1 if there was one to drop. */
static inline int ff7_pmem_drop(const char *key)
{
    pthread_mutex_lock(&ff7_pmem_lock);
    ff7_pmem_node *p = ff7_pmem_node_of(key, 0);
    const int had = p && p->valid;
    char *old = NULL;
    if (p) {
        old = p->data;
        p->data = NULL;
        p->len = 0;
        p->valid = 0;
    }
    pthread_mutex_unlock(&ff7_pmem_lock);
    free(old);
    return had;
}

/* The copies kept: their number and bytes, and their names (comma-separated into names, n bytes; "..." when cut),
 * each without strip when it starts with it (the game folder's key; NULL or "": as kept). */
static inline void ff7_pmem_totals(unsigned *files, size_t *bytes, char *names, size_t n, const char *strip)
{
    const size_t sl = strip ? strlen(strip) : 0;
    unsigned k = 0;
    size_t b = 0, at = 0;
    if (names && n) names[0] = 0;
    pthread_mutex_lock(&ff7_pmem_lock);
    for (ff7_pmem_node *p = ff7_pmem_head; p; p = p->next) {
        if (!p->valid) continue;
        k++;
        b += p->len;
        if (names && n && at < n) {
            const char *shown = sl && !strncmp(p->key, strip, sl) && p->key[sl] ? p->key + sl : p->key;
            const int w = snprintf(names + at, n - at, "%s%s", at ? ", " : "", shown);
            if (w < 0 || (size_t)w >= n - at) {
                if (n >= 4) memcpy(names + n - 4, "...", 4);
                at = n;
            } else {
                at += (size_t)w;
            }
        }
    }
    pthread_mutex_unlock(&ff7_pmem_lock);
    if (files) *files = k;
    if (bytes) *bytes = b;
}

#endif
