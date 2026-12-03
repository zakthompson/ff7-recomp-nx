/* Host test for src/hle/ff7_paths.c (tools/test_paths.sh): hle_host_path against the test's own
 * getcwd/stat stubs and a no-op mod redirect. Covers device-prefixed host paths (Horizon's
 * "sdmc:/...") and the C:\ drive-letter mapping, which must keep its meaning. */
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <dirent.h>
#include <stdlib.h>
#include <unistd.h>
#include "ff7_paths.h"

const char *hle_host_path(const char *guest, char *buf, unsigned n);
void ff7_restore_guest_cwd(const char *cwd);

/* ---- stubs ---- */
const char *ff7_mods_redirect(const char *rel, char *buf, unsigned n) { (void)rel; (void)buf; (void)n; return 0; }
char *test_getcwd(char *buf, size_t n) { snprintf(buf, n, "/test/game"); return buf; }
/* Every probed path "exists" except as listed: data and data/x.lgp exist exactly as spelled. */
int test_stat(const char *path, struct stat *st) {
    if (!strcmp(path, "./data") || !strcmp(path, "data/x.lgp")) { memset(st, 0, sizeof *st); st->st_mode = S_IFREG; return 0; }
    errno = ENOENT; return -1;
}
DIR *test_opendir(const char *p) { (void)p; errno = ENOENT; return NULL; }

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
    if (fails) { printf("test_paths: %d FAILED\n", fails); return 1; }
    printf("test_paths: all passed\n");
    return 0;
}
