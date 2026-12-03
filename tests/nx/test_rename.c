/* test_rename.c: src/host/ff7_rename.h with a rename that fails over an existing target (Horizon's),
 * and with the real one (POSIX: first try, the helper is rename()). Files in a scratch folder. */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int g_calls, g_fail_exist = 1, g_errno = EEXIST, g_any_errno;
static int horizon_rename(const char *a, const char *b) {
    g_calls++;
    if (g_fail_exist && access(b, F_OK) == 0) { errno = g_errno; return -1; }
    return rename(a, b);
}
#define FF7_RENAME_IMPL horizon_rename
#define FF7_RENAME_ANY_ERRNO g_any_errno
#include "ff7_rename.h"

static int fails;
#define CHECK(c) do { if (!(c)) { fails++; printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

static void put(const char *p, const char *s) { FILE *f = fopen(p, "wb"); fputs(s, f); fclose(f); }
static int has(const char *p, const char *s) {
    char b[64] = {0}; FILE *f = fopen(p, "rb"); if (!f) return 0;
    size_t n = fread(b, 1, sizeof b - 1, f); (void)n; fclose(f); return strcmp(b, s) == 0;
}

int main(void) {
    char dir[] = "/tmp/ff7_rename_testXXXXXX";
    if (!mkdtemp(dir)) return 2;
    char a[128], b[128], c[128];
    snprintf(a, sizeof a, "%s/a", dir); snprintf(b, sizeof b, "%s/b", dir); snprintf(c, sizeof c, "%s/c", dir);

    /* Horizon: plain rename over an existing file fails; the helper replaces it */
    put(a, "new"); put(b, "old");
    CHECK(horizon_rename(a, b) == -1);
    CHECK(ff7_rename_replace(a, b) == 0);
    CHECK(has(b, "new") && access(a, F_OK) != 0);
    /* a missing source is a real failure and leaves the target alone */
    CHECK(ff7_rename_replace(a, b) == -1 && has(b, "new"));
    /* no target: first try */
    g_calls = 0; put(a, "x"); unlink(b);
    CHECK(ff7_rename_replace(a, b) == 0 && g_calls == 1 && has(b, "x"));

    /* the save-state sequence: five saves of one slot, tmp -> path with the previous one kept as bak */
    unlink(a); unlink(b); unlink(c);
    for (int i = 1; i <= 5; i++) {
        char v[8]; snprintf(v, sizeof v, "v%d", i);
        put(a, v);                                         /* the tmp file */
        CHECK(ff7_replace_keep_bak(a, b, c) == 0);
        CHECK(has(b, v));
        if (i > 1) { char pv[8]; snprintf(pv, sizeof pv, "v%d", i - 1); CHECK(has(c, pv)); }
        CHECK(access(a, F_OK) != 0);
    }
    /* the final step fails (tmp is gone): the old file is put back, bak is not lost either */
    CHECK(ff7_replace_keep_bak(a, b, c) == -1);
    CHECK(has(b, "v5"));

    /* POSIX, rename fails for another reason (EACCES) with both files there: nothing is deleted, failure returned */
    g_fail_exist = 1; g_errno = EACCES; g_any_errno = 0;
    put(a, "n"); put(b, "keep");
    CHECK(ff7_rename_replace(a, b) == -1 && errno == EACCES && has(b, "keep") && has(a, "n"));
    put(c, "oldbak");
    CHECK(ff7_replace_keep_bak(a, b, c) == -1 && has(b, "keep") && has(a, "n") && has(c, "oldbak"));
    /* ENOTEMPTY counts as "target exists"; Horizon (any errno) replaces whatever the errno */
    g_errno = ENOTEMPTY; CHECK(ff7_rename_replace(a, b) == 0 && has(b, "n"));
    put(a, "m"); g_errno = EACCES; g_any_errno = 1;
    CHECK(ff7_rename_replace(a, b) == 0 && has(b, "m"));
    g_errno = EEXIST; g_any_errno = 0; unlink(c);

    /* POSIX: the real rename succeeds first time, nothing removed first */
    g_fail_exist = 0; g_calls = 0;
    put(a, "p1"); put(b, "p0");
    CHECK(ff7_rename_replace(a, b) == 0 && g_calls == 1 && has(b, "p1"));

    unlink(a); unlink(b); unlink(c); rmdir(dir);
    printf(fails ? "test_rename: %d FAILED\n" : "test_rename: all passed\n", fails);
    return fails ? 1 : 0;
}
