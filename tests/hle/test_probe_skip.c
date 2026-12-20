/* Host test for src/hle/ff7_probe_skip.c (tools/test_paths.sh): which of FFNx's probe families are skipped, with a
 * fake card and a fake mod overlay (S1c Task 0). A family is skipped only when neither the card nor a mod has it. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include "ff7_probe_skip.h"

/* The real lookups ff7_probe_skip.c falls back to (not used here: every test passes its own). */
const char *ff7_guest_cwd(void) { return ""; }
int ff7_mods_has_prefix(const char *p) { (void)p; return 0; }

static int passed, fails;
static void check(int ok, const char *what) {
    printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
    if (ok) passed++; else fails++;
}

/* ---- the fake card and mods: folders present, mod prefixes, every lookup counted ---- */
static const char *g_dirs[16], *g_mods[16], *g_cwd = "";
static int g_card_calls, g_mod_calls;
static int has(const char *const *set, const char *s) {
    for (int i = 0; set[i]; i++) if (!strcasecmp(set[i], s)) return 1;
    return 0;
}
static int fake_dir(const char *rel) { g_card_calls++; return has(g_dirs, rel); }
static int fake_mod(const char *prefix) { g_mod_calls++; return has(g_mods, prefix); }
static const char *fake_cwd(void) { return g_cwd; }

static const struct ff7_probe_root ROOTS[] = {
    {"direct_mode_path", "direct"}, {"mod_path", "mods/Textures"}, {"override_mod_path", ""},
    {"override_path", "override"}, {"hext_patching_path", "hext/ff7/en"}, {"external_voice_path", "voice"},
    {"external_sfx_path", "sfx"},
};

/* stderr of init into out */
static char g_log[8192];
static void init_case(const char *const *dirs, const char *const *mods, const char *knob) {
    memset(g_dirs, 0, sizeof g_dirs); memset(g_mods, 0, sizeof g_mods);
    for (int i = 0; dirs && dirs[i]; i++) g_dirs[i] = dirs[i];
    for (int i = 0; mods && mods[i]; i++) g_mods[i] = mods[i];
    g_cwd = ""; g_card_calls = g_mod_calls = 0;
    if (knob) setenv("FF7_PROBE_SKIP", knob, 1); else unsetenv("FF7_PROBE_SKIP");
    const struct ff7_probe_io io = {fake_dir, fake_mod, fake_cwd, "/g"};
    ff7_probe_skip_test_reset(&io);
    char tmpl[] = "/tmp/test_probe_skipXXXXXX";
    int fd = mkstemp(tmpl), saved = dup(2);
    fflush(stderr); dup2(fd, 2);
    ff7_probe_skip_init(ROOTS, (int)(sizeof ROOTS / sizeof ROOTS[0]));
    fflush(stderr); dup2(saved, 2); close(saved); close(fd);
    FILE *f = fopen(tmpl, "r");
    size_t got = f ? fread(g_log, 1, sizeof g_log - 1, f) : 0; g_log[got] = 0; if (f) fclose(f);
    remove(tmpl);
}
/* ff7_probe_skip with stderr dropped (a first-level folder's decision logs) */
static int skip(const char *path) {
    int saved = dup(2);
    FILE *null = fopen("/dev/null", "w");
    fflush(stderr); dup2(fileno(null), 2);
    const int r = ff7_probe_skip(path);
    fflush(stderr); dup2(saved, 2); close(saved); fclose(null);
    return r;
}

static void test_nothing_there(void) {   /* the console without mods: no folder, no mod */
    init_case(NULL, NULL, NULL);
    check(strstr(g_log, "[paths] probe skip on (FF7_PROBE_SKIP=1)") != NULL, "knob unset: on, said once");
    check(strstr(g_log, "[paths] probe skipped: direct_mode_path (direct not present)\n") != NULL, "direct: skipped, logged");
    check(strstr(g_log, "[paths] probe skipped: mod_path (mods/Textures not present)\n") != NULL, "mods/Textures: skipped, logged");
    check(strstr(g_log, "[paths] probe skipped: hext_patching_path (hext/ff7/en not present)\n") != NULL, "hext: skipped, logged");
    check(strstr(g_log, "override_mod_path") == NULL, "an empty root: no family, no line");
    check(strstr(g_log, "[paths] probe skip: 6 of 6 families skipped") != NULL, "summary line");
    check(skip("/g/direct/battle/RSAA") && skip("/g/direct/battle.lgp/RSAA") && skip("/g/direct/menu_us.lgp/x.TEX"),
          "direct/<lgp>/<f>, <lgp>.lgp, <lgp>_us.lgp: skipped");
    check(skip("/g/direct/magic/FF7/DATA/BATTLE/MAGIC/THUNDER/KAMI_1.S") && skip("/g/direct/char//AXFE.RSD"),
          "direct/<lgp>/<current dir>/<f> and an empty current dir: skipped");
    check(skip("/G/Direct\\battle\\RSAA"), "the game root and the folder in any case, backslashes");
    check(skip("/g/mods/Textures/field/nmkin_1/nmkin_1_03_00.png") && skip("/g/mods/textures/menu/usfont_a_l_00.dds"),
          "mods/Textures/<kind>/...: skipped");
    check(skip("hext/ff7/en") && skip("./hext/ff7/en"), "hext/ff7/en itself (FFNx's relative stat): skipped");
    check(skip("/g/voice/nmkin_5/w1_8a.ogg") && skip("/g/sfx/6161.ogg") && skip("/g/override/movies/mk8.avi"),
          "voice, sfx, override: skipped");
    check(!skip("/g/data/field/flevel.lgp") && !skip("/g/mods") && !skip("/g/hext/ff7") && !skip("/g/directx/a"),
          "not in a family (data/, a parent of a root, a longer name): probed");
    check(!skip("/elsewhere/direct/battle/RSAA") && !skip("sdmc:/ff7-recomp-nx/achievements/x.txt"),
          "outside the game root: probed");
    check(!skip("/g/direct/battle/../RSAA") && !skip("/g/direct/../data/x"), "a '..' anywhere: probed");
    check(!skip("C:\\FF7\\direct\\battle\\RSAA"), "a drive letter: probed");
    g_cwd = "data";
    check(!skip("hext/ff7/en") && skip("/g/hext/ff7/en"), "relative while the guest has a working directory: probed");
    g_cwd = "";
    const int calls = g_card_calls + g_mod_calls;
    for (int i = 0; i < 100; i++) skip("/g/direct/battle/RSAA");
    check(g_card_calls + g_mod_calls == calls, "a skipped probe asks neither the card nor the mods");
}

static void test_folder_only(void) {   /* the card has direct/ and mods/Textures/field, no mods */
    const char *dirs[] = {"direct", "direct/battle", "mods/Textures", "mods/Textures/field", "hext/ff7/en", NULL};
    init_case(dirs, NULL, "1");
    check(strstr(g_log, "direct_mode_path (") == NULL && strstr(g_log, "mod_path (") == NULL &&
          strstr(g_log, "hext_patching_path (") == NULL, "folders on the card: not skipped");
    check(!skip("/g/direct/battle/RSAA") && !skip("/g/DIRECT/Battle/RSAA"), "direct/battle (on the card): probed");
    check(skip("/g/direct/magic/THUNDE00.TEX") && skip("/g/direct/battle.lgp/RSAA"),
          "direct/magic, direct/battle.lgp (not on the card, no mod): skipped");
    check(!skip("/g/direct/kernel.bin"), "a file right in a family's folder: probed");
    check(!skip("/g/mods/Textures/field/x.png") && skip("/g/mods/Textures/magic/x.png"), "mods/Textures/<kind>");
    check(!skip("hext/ff7/en"), "hext on the card: probed");
    const int calls = g_card_calls;
    skip("/g/direct/magic/A"); skip("/g/direct/MAGIC/B"); skip("/g/direct/battle/C");
    check(g_card_calls == calls, "a first-level folder is decided once (any case)");
}

static void test_mod_only(void) {   /* no folder on the card; a mod supplies direct/battle/... and mods/Textures/menu/... */
    const char *mods[] = {"direct/", "direct/battle/", "mods/Textures/", "mods/Textures/menu/", NULL};
    init_case(NULL, mods, NULL);
    check(strstr(g_log, "direct_mode_path (") == NULL && strstr(g_log, "mod_path (") == NULL,
          "a mod supplies files there: not skipped");
    check(strstr(g_log, "hext_patching_path (hext/ff7/en not present)") != NULL, "hext: no folder, no mod: skipped");
    check(!skip("/g/direct/battle/RSAA"), "direct/battle (a mod's): probed, so the mapping can redirect it");
    check(skip("/g/direct/magic/THUNDE00.TEX"), "direct/magic (no folder, no mod): skipped");
    check(!skip("/g/mods/Textures/menu/usfont_a_l_00.dds") && skip("/g/mods/Textures/field/x.dds"), "mods/Textures/<kind>");
}

static void test_written(void) {   /* a writer creates a folder in a skipped family: probed from then on */
    init_case(NULL, NULL, NULL);
    check(skip("/g/mods/Textures/field/a.png"), "before the write: skipped");
    int saved = dup(2);
    FILE *null = fopen("/dev/null", "w");
    fflush(stderr); dup2(fileno(null), 2);
    ff7_probe_skip_written("/g/mods/Textures");   /* make_path's mkdir */
    ff7_probe_skip_written("/g/data/save/x.ff7"); /* not in a family: nothing changes */
    fflush(stderr); dup2(saved, 2); close(saved); fclose(null);
    check(!skip("/g/mods/Textures/field/a.png") && !skip("/g/mods/Textures/x.png"), "after a write: probed");
    check(skip("/g/direct/battle/RSAA"), "another family: still skipped");
}

static void test_knob_off(void) {
    init_case(NULL, NULL, "0");
    check(strstr(g_log, "[paths] probe skip off (FF7_PROBE_SKIP=0): every probe goes to the card, as before") != NULL &&
          strstr(g_log, "probe skipped") == NULL, "knob 0: one line, no family skipped");
    check(g_card_calls == 0 && g_mod_calls == 0, "knob 0: no lookup at init");
    check(!skip("/g/direct/battle/RSAA") && !skip("hext/ff7/en"), "knob 0: everything probed");
    init_case(NULL, NULL, "yes");
    check(strstr(g_log, "[paths] FF7_PROBE_SKIP=yes ignored (0 or 1): 1") != NULL && skip("/g/direct/battle/RSAA"),
          "a bad value: said, and on");
}

static void test_before_init(void) {
    const struct ff7_probe_io io = {fake_dir, fake_mod, fake_cwd, "/g"};
    ff7_probe_skip_test_reset(&io);
    check(!skip("/g/direct/battle/RSAA"), "before init: nothing skipped");
}

int main(void) {
    test_before_init();
    test_nothing_there();
    test_folder_only();
    test_mod_only();
    test_written();
    test_knob_off();
    printf("test_probe_skip: %d passed, %d failed\n", passed, fails);
    return fails ? 1 : 0;
}
