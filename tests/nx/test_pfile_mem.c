/* test_pfile_mem.c: src/host/ff7_pfile_mem.h (FF7_PFILES_RAM: the game's generated .p files kept in memory, S1c Task
 * 18). Built by tools/test_nx_pure.sh (and, with -fsanitize=thread, by the task's TSan run).
 *
 * The battle's pattern as 0x670DA4 makes it through FFNx (patches/ffnx/nx-0025): for each of 16 names, a create
 * ("w+b"), about ten writes, a close, then a read of the whole file by load_p_file; again at the next battle, which
 * replaces each copy. Also: the knob's text, the keys, a read with no copy, a reader that outlives a replacement, a
 * dropped copy, a seek past the end, and threads (the table's lock). */
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ff7_pfile_mem.h"

static int fails, checks;
#define CHECK(c) do { checks++; if (!(c)) { fails++; printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

static const char *const names[16] = { "TF2D.P", "TF3D.P", "TG2D.P", "TG3D.P", "TGT2D.P", "TGT3D.P", "SF2D.P", "SF3D.P",
                                       "SG2D.P", "SG3D.P", "SGT2D.P", "SGT3D.P", "TF2DA.P", "TF3DA.P", "SF2DA.P", "SF3DA.P" };

/* the bytes of file i at battle b: a header, then ten blocks (the game writes about ten times) */
static size_t make_bytes(int i, int b, unsigned char *out, size_t n)
{
    size_t len = 0x40 + (size_t)i * 211 + (size_t)b * 17;
    if (len > n) len = n;
    for (size_t k = 0; k < len; k++) out[k] = (unsigned char)(k * 31 + (size_t)i * 7 + (size_t)b * 13);
    return len;
}

/* one name's create, writes and close, as the game does it through FFNx (CREATE: "w+b") */
static int write_file(const char *name, const unsigned char *bytes, size_t len)
{
    char key[FF7_PMEM_KEY];
    if (!ff7_pmem_key(name, key, sizeof key)) return 0;
    FILE *f = ff7_pmem_create(key);
    if (!f) return 0;
    size_t at = 0;
    for (int w = 0; w < 10 && at < len; w++) {
        size_t k = w == 9 ? len - at : len / 10;
        if (k > len - at) k = len - at;
        if (fwrite(bytes + at, 1, k, f) != k) { fclose(f); return 0; }
        at += k;
    }
    if (at < len && fwrite(bytes + at, 1, len - at, f) != len - at) { fclose(f); return 0; }
    return fclose(f) == 0;
}

/* load_p_file's read: the whole file; 1 when it is exactly bytes */
static int read_matches(const char *name, const unsigned char *bytes, size_t len)
{
    char key[FF7_PMEM_KEY];
    int have = -1;
    if (!ff7_pmem_key(name, key, sizeof key)) return 0;
    FILE *f = ff7_pmem_open_read(key, &have);
    if (!f || have != 1) return 0;
    unsigned char *got = malloc(1 << 16);   /* per call: the threads' case reads at once */
    const size_t n = got ? fread(got, 1, 1 << 16, f) : 0;
    const int eof = feof(f) != 0;
    fclose(f);
    const int same = got && eof && n == len && !memcmp(got, bytes, len);
    free(got);
    return same;
}

static void test_parse_and_keys(void)
{
    CHECK(ff7_pmem_parse(NULL) == 1 && ff7_pmem_parse("") == 1 && ff7_pmem_parse("  ") == 1);
    CHECK(ff7_pmem_parse("0") == 0 && ff7_pmem_parse("1") == 1 && ff7_pmem_parse(" 1\r\n") == 1 && ff7_pmem_parse("\t0 ") == 0);
    CHECK(ff7_pmem_parse("2") == -1 && ff7_pmem_parse("yes") == -1 && ff7_pmem_parse("10") == -1 && ff7_pmem_parse("-1") == -1);
    char k[FF7_PMEM_KEY];
    CHECK(ff7_pmem_key("TF2D.P", k, sizeof k) && !strcmp(k, "tf2d.p"));
    CHECK(ff7_pmem_key("C:\\FF7\\TF2D.P", k, sizeof k) && !strcmp(k, "c:/ff7/tf2d.p"));
    CHECK(ff7_pmem_key("./data//battle/./Rtaa.P", k, sizeof k) && !strcmp(k, "data/battle/rtaa.p"));
    CHECK(ff7_pmem_key("/g/game//TF2D.P", k, sizeof k) && !strcmp(k, "/g/game/tf2d.p"));
    CHECK(ff7_pmem_key("sdmc:/ff7-recomp-nx/game/TF2D.P", k, sizeof k) && !strcmp(k, "sdmc:/ff7-recomp-nx/game/tf2d.p"));
    CHECK(!ff7_pmem_key("a/../TF2D.P", k, sizeof k));   /* a ".." is not kept */
    CHECK(!ff7_pmem_key("", k, sizeof k) && !ff7_pmem_key(NULL, k, sizeof k) && !ff7_pmem_key("/", k, sizeof k));
    CHECK(!ff7_pmem_key("./", k, sizeof k));
    CHECK(!ff7_pmem_key("TF2D.P", k, 6) && ff7_pmem_key("TF2D.P", k, 7) && !strcmp(k, "tf2d.p"));   /* room for the NUL */
    char longname[FF7_PMEM_KEY + 8];
    memset(longname, 'a', sizeof longname - 1);
    longname[sizeof longname - 1] = 0;
    CHECK(!ff7_pmem_key(longname, k, sizeof k));
}

/* the cache-file rule judges the name under the game folder, never the folder's own path (a Mac install in ".../ff7.pc") */
static void test_cache_rule(void)
{
    char root[FF7_PMEM_KEY], k[FF7_PMEM_KEY];
    CHECK(ff7_pmem_key("/opt/games/FF7.pc", root, sizeof root));
    CHECK(ff7_pmem_key("/opt/games/FF7.pc/save/x.ff7", k, sizeof k) && ff7_pmem_cache_file(k, root) == 0);
    CHECK(ff7_pmem_key("/opt/games/FF7.pc/ff7input.cfg", k, sizeof k) && ff7_pmem_cache_file(k, root) == 0);
    CHECK(ff7_pmem_key("/opt/games/FF7.pc/TF2D.P", k, sizeof k) && ff7_pmem_cache_file(k, root) == 1);
    CHECK(ff7_pmem_key("/opt/games/FF7.pc//direct/char/AACD.P", k, sizeof k) && ff7_pmem_cache_file(k, root) == 1);
    CHECK(ff7_pmem_key("/opt/games/FF7.pcx/TF2D.P", k, sizeof k) && ff7_pmem_cache_file(k, root) == -1);   /* not under it */
    CHECK(ff7_pmem_key("/other/TF2D.P", k, sizeof k) && ff7_pmem_cache_file(k, root) == -1);
    CHECK(ff7_pmem_cache_file(root, root) == -1);                              /* the folder itself */
    CHECK(ff7_pmem_key("sdmc:/ff7-recomp-nx/game", root, sizeof root));
    CHECK(ff7_pmem_key("sdmc:/ff7-recomp-nx/game/SG3D.P", k, sizeof k) && ff7_pmem_cache_file(k, root) == 1);
    CHECK(ff7_pmem_key("sdmc:/ff7-recomp-nx/game/save/save00.ff7", k, sizeof k) && ff7_pmem_cache_file(k, root) == 0);
    CHECK(ff7_pmem_key("/TF2D.P", k, sizeof k) && ff7_pmem_cache_file(k, "/") == 1);   /* the root folder "/" */
    CHECK(ff7_pmem_cache_file(k, "") == -1 && ff7_pmem_cache_file(NULL, "/") == -1 && ff7_pmem_cache_file(k, NULL) == -1);
}

static void test_battles(void)
{
    static unsigned char bytes[16][1 << 14];
    size_t len[16];
    int have = -1;
    CHECK(ff7_pmem_open_read("tf2d.p", &have) == NULL && have == 0);   /* not made yet: the card, as before */
    for (int b = 0; b < 3; b++) {   /* the boot, then two battles: each makes all 16 again, then reads them back */
        for (int i = 0; i < 16; i++) {
            len[i] = make_bytes(i, b, bytes[i], sizeof bytes[i]);
            CHECK(write_file(names[i], bytes[i], len[i]));
            CHECK(read_matches(names[i], bytes[i], len[i]));
        }
    }
    /* the same file under another spelling of its name: the same key */
    CHECK(read_matches("./tf2d.p", bytes[0], len[0]) && read_matches("TF2D.p", bytes[0], len[0]));
    unsigned files = 0;
    size_t total = 0, want = 0;
    char list[4096];
    ff7_pmem_totals(&files, &total, list, sizeof list, NULL);
    for (int i = 0; i < 16; i++) want += len[i];
    CHECK(files == 16 && total == want);
    CHECK(strstr(list, "tf2d.p") && strstr(list, "sf3da.p") && !strstr(list, "..."));
    char small[24];
    ff7_pmem_totals(&files, &total, small, sizeof small, NULL);
    CHECK(files == 16 && strlen(small) == sizeof small - 1 && !strcmp(small + sizeof small - 4, "..."));
    /* each name was made three times, one node each */
    int nodes = 0;
    for (ff7_pmem_node *p = ff7_pmem_head; p; p = p->next) { nodes++; CHECK(p->closes == 3 && p->valid); }
    CHECK(nodes == 16);
    /* the game folder taken off the names shown (FFNx keys the absolute path) */
    CHECK(write_file("/g/Game/TF2D.P", bytes[0], len[0]));
    ff7_pmem_totals(&files, &total, list, sizeof list, "/g/game/");
    CHECK(files == 17 && strstr(list, "tf2d.p, ") == list && !strstr(list, "/g/game"));
    CHECK(read_matches("/G/GAME//tf2d.p", bytes[0], len[0]));
    CHECK(ff7_pmem_drop("/g/game/tf2d.p") == 1);
}

static void test_create_semantics(void)
{
    /* "w+b": write, seek back, read through the same handle; a seek past the end then a write fills with zeros */
    FILE *f = ff7_pmem_create("x/w.p");
    CHECK(f != NULL);
    CHECK(fwrite("abcdef", 1, 6, f) == 6);
    CHECK(fseek(f, 0, SEEK_SET) == 0);
    char got[32] = { 0 };
    CHECK(fread(got, 1, 3, f) == 3 && !memcmp(got, "abc", 3));
    CHECK(fseek(f, 10, SEEK_SET) == 0 && fwrite("Z", 1, 1, f) == 1);
    CHECK(fseek(f, 0, SEEK_END) == 0 && ftell(f) == 11);
    int have = -1;
    CHECK(ff7_pmem_open_read("x/w.p", &have) == NULL && have == 0);   /* nothing kept before its close */
    CHECK(fclose(f) == 0);
    FILE *r = ff7_pmem_open_read("x/w.p", &have);
    CHECK(r && have == 1);
    memset(got, 0x55, sizeof got);
    CHECK(fread(got, 1, sizeof got, r) == 11 && !memcmp(got, "abcdef\0\0\0\0Z", 11));
    /* a reader: seek, tell, and a write that fails */
    CHECK(fseek(r, 0, SEEK_END) == 0 && ftell(r) == 11 && fseek(r, 2, SEEK_SET) == 0 && fgetc(r) == 'c');
    CHECK(fwrite("q", 1, 1, r) != 1 || fflush(r) != 0);
    fclose(r);
    /* an empty file: created and closed with no write, read back empty */
    f = ff7_pmem_create("x/empty.p");
    CHECK(f && fclose(f) == 0);
    r = ff7_pmem_open_read("x/empty.p", &have);
    CHECK(r && have == 1 && fgetc(r) == EOF && feof(r));
    if (r) fclose(r);
}

static void test_reader_outlives_replacement(void)
{
    CHECK(write_file("R.P", (const unsigned char *)"first copy", 10));
    int have = 0;
    FILE *r = ff7_pmem_open_read("r.p", &have);
    CHECK(r != NULL);
    CHECK(write_file("R.P", (const unsigned char *)"second", 6));   /* replaces the copy, frees the first */
    char got[16] = { 0 };
    CHECK(r && fread(got, 1, sizeof got, r) == 10 && !memcmp(got, "first copy", 10));   /* its own copy */
    if (r) fclose(r);
    CHECK(read_matches("r.p", (const unsigned char *)"second", 6));
}

static void test_drop(void)
{
    CHECK(write_file("D.P", (const unsigned char *)"kept", 4));
    CHECK(ff7_pmem_drop("d.p") == 1);
    int have = -1;
    CHECK(ff7_pmem_open_read("d.p", &have) == NULL && have == 0);   /* the card's file from now on */
    CHECK(ff7_pmem_drop("d.p") == 0 && ff7_pmem_drop("never.p") == 0);
    CHECK(write_file("D.P", (const unsigned char *)"again", 5));   /* a create through memory keeps it again */
    CHECK(read_matches("d.p", (const unsigned char *)"again", 5));
}

/* threads: each makes and reads its own names while all of them replace and read one shared name */
static void *worker(void *arg)
{
    const int id = (int)(size_t)arg;
    unsigned char mine[300], shared[64];
    char name[32];
    for (int round = 0; round < 200; round++) {
        snprintf(name, sizeof name, "T%d_%d.P", id, round % 8);
        const size_t n = make_bytes(id, round, mine, sizeof mine);
        if (!write_file(name, mine, n) || !read_matches(name, mine, n)) return (void *)1;
        memset(shared, id, sizeof shared);
        if (!write_file("SHARED.P", shared, sizeof shared)) return (void *)1;
        char key[FF7_PMEM_KEY];
        ff7_pmem_key("SHARED.P", key, sizeof key);
        int have = 0;
        FILE *f = ff7_pmem_open_read(key, &have);
        if (!f) return (void *)1;
        unsigned char got[64];
        const size_t g = fread(got, 1, sizeof got, f);
        fclose(f);
        if (g != sizeof got) return (void *)1;
        for (size_t k = 1; k < g; k++) if (got[k] != got[0]) return (void *)1;   /* one whole copy, never mixed */
        unsigned files;
        size_t bytes;
        ff7_pmem_totals(&files, &bytes, NULL, 0, NULL);
    }
    return NULL;
}

static void test_threads(void)
{
    pthread_t t[4];
    for (int i = 0; i < 4; i++) CHECK(pthread_create(&t[i], NULL, worker, (void *)(size_t)i) == 0);
    for (int i = 0; i < 4; i++) {
        void *r = (void *)1;
        pthread_join(t[i], &r);
        CHECK(r == NULL);
    }
}

int main(void)
{
    CHECK(FF7_PMEM_HAVE == 1);
    test_parse_and_keys();
    test_cache_rule();
    test_battles();
    test_create_semantics();
    test_reader_outlives_replacement();
    test_drop();
    test_threads();
    if (fails) { printf("test_pfile_mem: %d of %d checks failed\n", fails, checks); return 1; }
    printf("test_pfile_mem: ok (%d checks)\n", checks);
    return 0;
}
