/*
 * ff7_files.c - read buffers for the game's read-only files (S1c lever 3; ff7_files.h).
 *
 * A battle entry or a first spell reads hundreds of ~1 KB pieces of the LGPs and the game's files; with stdio's own
 * buffer each one is a card read. A larger buffer turns a run of them into one. Only pure read modes get it: saves are
 * opened rb+ and keep stdio's default. The buffer is stdio's (setvbuf with NULL), so fileno/fstat keep working and
 * fclose frees it.
 *
 * It also gives pcrecomp's file shims the path index (nx-0013): the game's own CreateFileA skips the fopen of a file the
 * index knows is missing, and its writes (and WritePrivateProfileStringA's) are noted, after they complete.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "ff7_files.h"
#include "ff7_path_index.h"
#include "win32hle.h"   /* hle_file_opened (pcrecomp nx-0012), hle_path_absent/hle_path_changed (nx-0013) */

#define READ_BUF_DEFAULT_KB 64
#define READ_BUF_MAX_KB     1024

static long g_buf_bytes = -1;   /* -1: not read yet; constant-initialised (the console exit path) */

/* The knob's value in KB, or -1 if it is not a whole number 0..READ_BUF_MAX_KB. */
static long parse_kb(const char *v) {
    if (!v[0] || strlen(v) > 7) return -1;
    long kb = 0;
    for (const char *p = v; *p; p++) {
        if (*p < '0' || *p > '9') return -1;
        kb = kb * 10 + (*p - '0');
    }
    return kb <= READ_BUF_MAX_KB ? kb : -1;
}

size_t ff7_files_read_buf_bytes(void) {
    long b = __atomic_load_n(&g_buf_bytes, __ATOMIC_ACQUIRE);
    if (b >= 0) return (size_t)b;
    const char *v = getenv("FF7_READ_BUF_KB");
    long kb = v ? parse_kb(v) : READ_BUF_DEFAULT_KB;
    const int ignored = kb < 0;
    if (ignored) kb = READ_BUF_DEFAULT_KB;
    long expect = -1;
    /* Two first callers: one wins and says so; the other takes its value. */
    if (__atomic_compare_exchange_n(&g_buf_bytes, &expect, kb * 1024, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        if (ignored)
            fprintf(stderr, "[ff7] files: FF7_READ_BUF_KB=%s ignored (a whole number of KB, 0..%d): the default, %d KB\n",
                    v, READ_BUF_MAX_KB, READ_BUF_DEFAULT_KB);
        return (size_t)(kb * 1024);
    }
    return (size_t)expect;
}

void ff7_files_reset(void) { __atomic_store_n(&g_buf_bytes, -1, __ATOMIC_RELEASE); }

int ff7_files_read_only_mode(const char *mode) {
    if (!mode || mode[0] != 'r') return 0;
    return strpbrk(mode, "+wa") == NULL;
}

void ff7_files_read_buffer(FILE *f, const char *mode) {
    if (!f || !ff7_files_read_only_mode(mode)) return;
    const size_t n = ff7_files_read_buf_bytes();
    if (!n) return;
    if (setvbuf(f, NULL, _IOFBF, n) != 0) {
        static int said;
        if (!__atomic_exchange_n(&said, 1, __ATOMIC_RELAXED))
            fprintf(stderr, "[ff7] files: setvbuf(%zu) refused (no memory?): such a file keeps stdio's own buffer\n", n);
    }
}

FILE *ff7_files_fdopen(int fd, const char *mode) {
    FILE *f = fdopen(fd, mode);
    ff7_files_read_buffer(f, mode);
    return f;
}

/* stdio's own buffer for a stream after its first read: the size field on newlib and BSD; -1 if this libc hides it. */
static long stdio_buf_size(FILE *f) {
#if defined(__NEWLIB__) || defined(__APPLE__) || defined(__FreeBSD__)
    return (long)f->_bf._size;
#else
    (void)f; return -1;
#endif
}

int ff7_files_path_absent(const char *host) { return host && host[0] && ff7_pathindex_lookup(host) == FF7PI_ABSENT; }
void ff7_files_path_changed(const char *host, int how) {
    ff7_pathindex_note(host, how == 0 ? FF7PI_CREATED_FILE : FF7PI_CHANGED);   /* how 0: a file; else: listed again */
}

void ff7_files_install(void) {
    __atomic_store_n(&hle_file_opened, ff7_files_read_buffer, __ATOMIC_RELEASE);
    __atomic_store_n(&hle_path_absent, ff7_files_path_absent, __ATOMIC_RELEASE);
    __atomic_store_n(&hle_path_changed, ff7_files_path_changed, __ATOMIC_RELEASE);
    const size_t n = ff7_files_read_buf_bytes();
    char own[24] = "?", blk[24] = "?";
    FILE *f = fopen("ff7_en.exe", "rb");   /* the working directory is the game folder; no hook: stdio's own */
    if (f) {
        struct stat st;
        if (fgetc(f) != EOF) {   /* stdio allocates its buffer at the first read */
            const long b = stdio_buf_size(f);
            if (b >= 0) snprintf(own, sizeof own, "%ld", b);
        }
        if (fstat(fileno(f), &st) == 0) snprintf(blk, sizeof blk, "%ld", (long)st.st_blksize);
        fclose(f);
    }
    fprintf(stderr, "[ff7] files: read buffer %zu KB (FF7_READ_BUF_KB); stdio's own %s B, st_blksize %s%s\n", n / 1024,
            own, blk, f ? "" : " (no ff7_en.exe to probe)");
}
