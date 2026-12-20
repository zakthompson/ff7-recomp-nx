/* Host test for src/hle/ff7_files.c (tools/test_paths.sh), against the real libc: the FF7_READ_BUF_KB knob, the
 * read-only mode test, and a buffered stream's bytes and ftell under random seeks and reads (S1c lever 3); and the path
 * index hooks it gives pcrecomp (nx-0013) over a real temp folder. */
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "ff7_files.h"
#include "ff7_path_index.h"

/* pcrecomp's hooks (kernel32_ext.c in the game); ff7_files_install sets them. */
void (*hle_file_opened)(FILE *f, const char *mode);
int (*hle_path_absent)(const char *host);
void (*hle_path_changed)(const char *host, int how);

static int passed, fails;
static void check(int ok, const char *what) {
    printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
    if (ok) passed++; else fails++;
}

/* Runs fn with stderr sent to a temp file; the text it wrote (up to n - 1 bytes) goes to out. */
static void capture_stderr(void (*fn)(void *), void *arg, char *out, size_t n) {
    char tmpl[] = "/tmp/test_files_errXXXXXX";
    int fd = mkstemp(tmpl), saved = dup(2);
    fflush(stderr);
    dup2(fd, 2);
    fn(arg);
    fflush(stderr);
    dup2(saved, 2); close(saved); close(fd);
    FILE *f = fopen(tmpl, "r");
    size_t got = f ? fread(out, 1, n - 1, f) : 0; out[got] = 0; if (f) fclose(f);
    remove(tmpl);
}
static int count_lines(const char *s) { int k = 0; for (; *s; s++) k += *s == '\n'; return k; }

/* ---- test_files_knob ---- */
struct knob_run { size_t first, second; };
static void knob_twice(void *arg) {
    struct knob_run *r = arg;
    r->first = ff7_files_read_buf_bytes();
    setenv("FF7_READ_BUF_KB", "2", 1);            /* read once: a later change is not seen */
    r->second = ff7_files_read_buf_bytes();
}
static void knob_case(const char *value, size_t want, int want_lines, const char *want_text) {
    char text[1024], what[160];
    struct knob_run r;
    ff7_files_reset();
    if (value) setenv("FF7_READ_BUF_KB", value, 1); else unsetenv("FF7_READ_BUF_KB");
    capture_stderr(knob_twice, &r, text, sizeof text);
    const int lines = count_lines(text);
    snprintf(what, sizeof what, "knob %s%s%s -> %zu (second call %zu, %d stderr lines)", value ? "\"" : "",
             value ? value : "unset", value ? "\"" : "", r.first, r.second, lines);
    check(r.first == want && r.second == want && lines == want_lines && (!want_text || strstr(text, want_text)), what);
    if (lines != want_lines) printf("%s", text);
}
static void test_files_knob(void) {
    knob_case(NULL, 65536, 0, NULL);
    knob_case("0", 0, 0, NULL);
    knob_case("64", 65536, 0, NULL);
    knob_case("16", 16384, 0, NULL);   // an explicit value overrides the 64 KB default
    knob_case("1", 1024, 0, NULL);
    knob_case("1024", 1048576, 0, NULL);
    knob_case("4096", 65536, 1, "[ff7] files: FF7_READ_BUF_KB=4096 ignored");
    knob_case("x", 65536, 1, "[ff7] files: FF7_READ_BUF_KB=x ignored");
    knob_case("", 65536, 1, "[ff7] files: FF7_READ_BUF_KB= ignored");
    knob_case("-1", 65536, 1, "FF7_READ_BUF_KB=-1 ignored");
    knob_case("16k", 65536, 1, "FF7_READ_BUF_KB=16k ignored");
}

/* ---- test_files_read_only_mode ---- */
static void test_files_read_only_mode(void) {
    static const char *const yes[] = {"r", "rb", "rt"};
    static const char *const no[] = {"rb+", "r+b", "r+", "wb", "w+b", "wb+", "w", "a", "ab+", "", NULL};
    int ok = 1;
    for (size_t i = 0; i < sizeof yes / sizeof *yes; i++)
        if (ff7_files_read_only_mode(yes[i]) != 1) { ok = 0; printf("  %s: not read-only\n", yes[i]); }
    for (size_t i = 0; i < sizeof no / sizeof *no; i++)
        if (ff7_files_read_only_mode(no[i]) != 0) { ok = 0; printf("  %s: read-only\n", no[i] ? no[i] : "(null)"); }
    check(ok, "read_only_mode: r rb rt -> 1; rb+ r+b r+ wb w+b wb+ w a ab+ \"\" NULL -> 0");
}

/* ---- test_files_random_access ---- */
#define FILE_SIZE (1u << 20)
static unsigned char *g_data;
static char g_path[64];

static uint64_t rng_state;
static uint32_t rng(void) {   /* xorshift64*: the same sequence on every host */
    rng_state ^= rng_state >> 12; rng_state ^= rng_state << 25; rng_state ^= rng_state >> 27;
    return (uint32_t)((rng_state * 0x2545F4914F6CDD1DULL) >> 32);
}

static int make_file(void) {
    g_data = malloc(FILE_SIZE);
    if (!g_data) return 0;
    rng_state = 0x9E3779B97F4A7C15ULL;
    for (uint32_t i = 0; i < FILE_SIZE; i++) g_data[i] = (unsigned char)rng();
    snprintf(g_path, sizeof g_path, "/tmp/test_files_dataXXXXXX");
    int fd = mkstemp(g_path);
    if (fd < 0) return 0;
    FILE *f = fdopen(fd, "wb");
    int ok = f && fwrite(g_data, 1, FILE_SIZE, f) == FILE_SIZE;
    if (f) fclose(f);
    return ok;
}

/* The stdio buffer a stream got (after its first read): the size field on newlib and BSD; 0 if unknown. */
static long stream_buf_size(FILE *f) {
#if defined(__NEWLIB__) || defined(__APPLE__) || defined(__FreeBSD__)
    return (long)f->_bf._size;
#else
    (void)f; return 0;
#endif
}
/* Bytes left in the stream's buffer (newlib, BSD); -1 where the FILE is opaque. */
static long stream_buffered(FILE *f) {
#if defined(__NEWLIB__) || defined(__APPLE__) || defined(__FreeBSD__)
    return (long)f->_r;
#else
    (void)f; return -1;
#endif
}

/* One stream at FF7_READ_BUF_KB=kb, ops seeded seeks/reads/tells against the in-memory model. 1 if all matched. */
static int random_access(const char *kb, int ops, uint64_t seed, char *detail, size_t dn) {
    ff7_files_reset();
    setenv("FF7_READ_BUF_KB", kb, 1);
    const long want_buf = atol(kb) * 1024;
    FILE *f = fopen(g_path, "rb");
    if (!f) { snprintf(detail, dn, "fopen: %s", strerror(errno)); return 0; }
    ff7_files_read_buffer(f, "rb");
    static unsigned char buf[96 * 1024 + 16];
    rng_state = seed;
    long pos = 0;
    int reads = 0, past_eof = 0, edge = 0, tells = 0, sizes = 0, same = 0, kept = 0, ok = 1;
    for (int i = 0; i < ops && ok; i++) {
        const uint32_t op = rng() % 20;
        /* what a skipped seek must keep: the buffer, when the stream is not at EOF */
        const long before = feof(f) ? -1 : stream_buffered(f);
        if (op >= 15 && op < 18) {   /* ff7_files_seek_set (the .iro reader's seek): often to where it already is */
            long target = rng() % 2 ? pos : (rng() % 8 == 0 ? FILE_SIZE + (long)(rng() % 70000) : (long)(rng() % FILE_SIZE));
            if (ff7_files_seek_set(f, (off_t)target) != 0) {
                snprintf(detail, dn, "op %d: ff7_files_seek_set(%ld) failed", i, target); ok = 0; break;
            }
            if (target == pos) {
                same++;
                if (before > 0) { kept++; if (stream_buffered(f) != before) {
                    snprintf(detail, dn, "op %d: a seek to where it was dropped the buffer (%ld -> %ld)", i, before,
                             stream_buffered(f)); ok = 0; break; } }
            }
            pos = target;
        } else if (op >= 18) {   /* GetFileSize without a seek (kernel32_ext.c, read-only): fstat's size */
            struct stat st;
            const int r = fstat(fileno(f), &st);
            sizes++;
            if (r != 0 || st.st_size != (off_t)FILE_SIZE || ftell(f) != pos) {
                snprintf(detail, dn, "op %d: fstat size %lld at %ld (want %u at %ld)", i, r ? -1LL : (long long)st.st_size,
                         ftell(f), FILE_SIZE, pos); ok = 0; break;
            }
            if (before > 0) { kept++; if (stream_buffered(f) != before) {
                snprintf(detail, dn, "op %d: fstat dropped the buffer", i); ok = 0; break; } }
        } else if (op < 5) {   /* fseek: SET / CUR / END, sometimes past EOF */
            const int w = (int)(rng() % 3);
            long target;
            if (rng() % 8 == 0) target = FILE_SIZE + (long)(rng() % 70000);        /* past EOF */
            else if (rng() % 4 == 0 && want_buf > 0)                               /* near a buffer edge */
                target = (long)(rng() % (FILE_SIZE / (unsigned long)want_buf + 1)) * want_buf + (long)(rng() % 9) - 4;
            else target = (long)(rng() % FILE_SIZE);
            if (target < 0) target = 0;
            const long off = w == 0 ? target : w == 1 ? target - pos : target - (long)FILE_SIZE;
            if (fseek(f, off, w == 0 ? SEEK_SET : w == 1 ? SEEK_CUR : SEEK_END) != 0) {
                snprintf(detail, dn, "op %d: fseek(%ld, %d) failed", i, off, w); ok = 0; break;
            }
            pos = target;
        } else if (op < 12) {   /* fread of 1 B .. 96 KB, from wherever the last op left the stream */
            uint32_t n;
            switch (rng() % 4) {
                case 0: n = 1 + rng() % 16; break;
                case 1: n = 1 + rng() % 1024; break;
                case 2: n = 1 + rng() % 20000; break;
                default: n = 1 + rng() % (96 * 1024); break;
            }
            const size_t want = pos >= (long)FILE_SIZE ? 0 : (size_t)((long)FILE_SIZE - pos < (long)n ? (long)FILE_SIZE - pos : (long)n);
            if (want_buf > 0 && pos / want_buf != (pos + (long)want - 1) / want_buf) edge++;
            if (want < n) past_eof++;
            const size_t got = fread(buf, 1, n, f);
            reads++;
            if (got != want || (got && memcmp(buf, g_data + pos, got) != 0)) {
                snprintf(detail, dn, "op %d: fread(%u) at %ld got %zu, want %zu%s", i, n, pos, got, want,
                         got == want ? " (bytes differ)" : ""); ok = 0; break;
            }
            pos += (long)got;
            if (reads == 1 && want_buf > 0 && stream_buf_size(f) && stream_buf_size(f) != want_buf) {
                snprintf(detail, dn, "the stream's buffer is %ld B, want %ld", stream_buf_size(f), want_buf); ok = 0; break;
            }
        } else if (op < 14) {   /* ftell */
            const long t = ftell(f);
            tells++;
            if (t != pos) { snprintf(detail, dn, "op %d: ftell %ld, want %ld", i, t, pos); ok = 0; break; }
        } else {   /* GetFileSize (kernel32_ext.c): ftell, fseek(0, END), ftell, fseek(back) */
            const long cur = ftell(f);
            fseek(f, 0, SEEK_END);
            const long end = ftell(f);
            const int back = fseek(f, cur, SEEK_SET);
            sizes++;
            if (cur != pos || end != (long)FILE_SIZE || back != 0) {
                snprintf(detail, dn, "op %d: GetFileSize cur %ld (want %ld) end %ld back %d", i, cur, pos, end, back);
                ok = 0; break;
            }
        }
    }
    if (ok) snprintf(detail, dn, "%d reads (%d past EOF, %d across a buffer edge), %d tells, %d sizes, %d same-place "
                     "seeks, %d buffer-kept checks", reads, past_eof, edge, tells, sizes, same, kept);
#if defined(__NEWLIB__) || defined(__APPLE__) || defined(__FreeBSD__)
    if (ok && want_buf > 0 && kept < 100) { snprintf(detail, dn, "only %d buffer-kept checks ran", kept); ok = 0; }
#endif
    fclose(f);
    return ok;
}

/* The GetFileSize sequence on its own, in the middle of a buffered sequential read. */
static int get_file_size_sequence(char *detail, size_t dn) {
    ff7_files_reset();
    setenv("FF7_READ_BUF_KB", "16", 1);
    FILE *f = fopen(g_path, "rb");
    if (!f) { snprintf(detail, dn, "fopen failed"); return 0; }
    ff7_files_read_buffer(f, "rb");
    unsigned char b[3000];
    int ok = fread(b, 1, 1000, f) == 1000 && !memcmp(b, g_data, 1000);
    const long cur = ftell(f);
    fseek(f, 0, SEEK_END);
    const long end = ftell(f);
    ok = ok && cur == 1000 && end == (long)FILE_SIZE && fseek(f, cur, SEEK_SET) == 0;
    ok = ok && fread(b, 1, 3000, f) == 3000 && !memcmp(b, g_data + 1000, 3000) && ftell(f) == 4000;
    snprintf(detail, dn, "cur %ld end %ld then 3000 B at 1000", cur, end);
    fclose(f);
    return ok;
}

static void test_files_random_access(void) {
    char detail[256], what[400];
    if (!make_file()) { check(0, "random_access: cannot make the 1 MB temp file"); return; }
    static const char *const sizes[] = {"0", "1", "16", "64"};
    for (size_t i = 0; i < sizeof sizes / sizeof *sizes; i++) {
        const int ok = random_access(sizes[i], 10000, 0xF17E5ULL + i, detail, sizeof detail);
        snprintf(what, sizeof what, "random_access %s KB: %s", sizes[i], detail);
        check(ok, what);
    }
    const int ok = get_file_size_sequence(detail, sizeof detail);
    snprintf(what, sizeof what, "random_access get_file_size: %s", detail);
    check(ok, what);
    remove(g_path);
    free(g_data);
}

/* ---- read_buffer leaves write modes and size 0 alone ---- */
static void test_files_write_mode_untouched(void) {
    ff7_files_reset();
    setenv("FF7_READ_BUF_KB", "64", 1);
    char p[] = "/tmp/test_files_wXXXXXX";
    int fd = mkstemp(p);
    if (fd >= 0) close(fd);
    FILE *f = fopen(p, "rb+");
    int ok = f != NULL;
    if (f) {
        ff7_files_read_buffer(f, "rb+");
        ok = fwrite("abc", 1, 3, f) == 3 && fseek(f, 0, SEEK_SET) == 0;
        char b[4] = {0};
        ok = ok && fread(b, 1, 3, f) == 3 && !strcmp(b, "abc");
        const long s = stream_buf_size(f);
        ok = ok && s != 65536;
        fclose(f);
    }
    ff7_files_read_buffer(NULL, "rb");   /* a failed open: no-op */
    remove(p);
    check(ok, "read_buffer: an rb+ stream keeps stdio's own buffer; NULL is a no-op");
}

/* ---- ff7_files_install: the hook and the boot line ---- */
static void do_install(void *arg) { (void)arg; ff7_files_install(); }
static void test_files_install(void) {
    char dir[] = "/tmp/test_files_dirXXXXXX", old[1024], text[1024], exe[1100];
    if (!mkdtemp(dir) || !getcwd(old, sizeof old)) { check(0, "install: temp dir"); return; }
    snprintf(exe, sizeof exe, "%s/ff7_en.exe", dir);
    FILE *f = fopen(exe, "wb");
    if (f) { for (int i = 0; i < 70000; i++) fputc(i & 0xFF, f); fclose(f); }
    ff7_files_reset();
    unsetenv("FF7_READ_BUF_KB");
    hle_file_opened = NULL; hle_path_absent = NULL; hle_path_changed = NULL;
    if (chdir(dir) != 0) { check(0, "install: chdir"); return; }
    capture_stderr(do_install, NULL, text, sizeof text);
    if (chdir(old) != 0) { check(0, "install: chdir back"); return; }
    remove(exe); rmdir(dir);
    const int ok = hle_file_opened == ff7_files_read_buffer && hle_path_absent == ff7_files_path_absent &&
                   hle_path_changed == ff7_files_path_changed && count_lines(text) == 1 &&
                   strstr(text, "[ff7] files: read buffer 64 KB (FF7_READ_BUF_KB); stdio's own ") &&
                   strstr(text, " B, st_blksize ");
#if defined(__APPLE__)
    const int probed = strstr(text, "stdio's own ? B") == NULL && strstr(text, "st_blksize ?") == NULL;
#else
    const int probed = 1;
#endif
    check(ok && probed, "install: hle_file_opened, hle_path_absent and hle_path_changed set, one boot line");
    printf("      %s", text);
}

/* ---- the path index hooks (pcrecomp nx-0013): the game's CreateFileA asks, its writes note ---- */
static void touch(const char *p) { FILE *f = fopen(p, "wb"); if (f) fclose(f); }
static void quiet_init(void *root) { ff7_pathindex_init(1, (const char *)root, NULL); }
static void quiet_off(void *arg) { (void)arg; ff7_pathindex_init(0, NULL, NULL); }
static void test_files_index_hooks(void) {
    char dir[] = "/tmp/test_files_ixXXXXXX", save[300], s0[320], s1[320], s2[320], text[512];
    if (!mkdtemp(dir)) { check(0, "index hooks: temp dir"); return; }
    snprintf(save, sizeof save, "%s/save", dir);
    snprintf(s0, sizeof s0, "%s/save00.ff7", save);
    snprintf(s1, sizeof s1, "%s/SAVE01.FF7", save);
    snprintf(s2, sizeof s2, "%s/save02.ff7", save);
    mkdir(save, 0755);
    touch(s0);
    capture_stderr(quiet_init, dir, text, sizeof text);
    /* save/ is listed at the first lookup: save00 there, save01 not */
    check(!ff7_files_path_absent(s0) && ff7_files_path_absent(s1) && ff7_pathindex_lookup(s1) == FF7PI_ABSENT,
          "index hooks: a file there is not absent; one not there is");
    /* the game makes save01 (CreateFileA CREATE_ALWAYS), then notes it: present from then on */
    touch(s1);
    ff7_files_path_changed(s1, 0);
    check(!ff7_files_path_absent(s1) && ff7_pathindex_lookup(s1) == FF7PI_FILE,
          "index hooks: a file made then noted (how 0) is present at once");
    /* the control: one made without a note stays absent (the stale negative the note prevents) */
    touch(s2);
    check(ff7_files_path_absent(s2), "index hooks: a file made without a note is still answered absent (control)");
    /* how other than 0: the folder is listed again, so the unnoted save02 is found too */
    ff7_files_path_changed(s1, 1);
    check(!ff7_files_path_absent(s2) && ff7_pathindex_lookup(s2) == FF7PI_FILE,
          "index hooks: how != 0 lists the folder again");
    check(!ff7_files_path_absent(NULL) && !ff7_files_path_absent(""), "index hooks: NULL and \"\" are not absent");
    /* off: never absent, and a note does nothing */
    capture_stderr(quiet_off, NULL, text, sizeof text);
    char s3[320];
    snprintf(s3, sizeof s3, "%s/save03.ff7", save);
    ff7_files_path_changed(s3, 0);
    check(!ff7_files_path_absent(s3) && ff7_pathindex_lookup(s3) == FF7PI_UNKNOWN,
          "index hooks: with the index off, nothing is absent");
    remove(s0); remove(s1); remove(s2); rmdir(save); rmdir(dir);
}

int main(void) {
    test_files_knob();
    test_files_read_only_mode();
    test_files_random_access();
    test_files_write_mode_untouched();
    test_files_install();
    test_files_index_hooks();
    printf("test_files: %d passed, %d failed\n", passed, fails);
    return fails ? 1 : 0;
}
