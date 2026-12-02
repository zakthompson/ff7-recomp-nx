/* Host test for src/hle/ff7_paths.c (tools/test_paths.sh): hle_host_path against the test's own
 * getcwd/stat stubs and a no-op mod redirect. Covers device-prefixed host paths (Horizon's
 * "sdmc:/...") and the C:\ drive-letter mapping, which must keep its meaning. */
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <dirent.h>
#include <unistd.h>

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

int main(void) {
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
    if (fails) { printf("test_paths: %d FAILED\n", fails); return 1; }
    printf("test_paths: all passed\n");
    return 0;
}
