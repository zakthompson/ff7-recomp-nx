/* tests/hle/test_trail.c - FF7_TRAIL's slots and text (src/host/ff7_trail.c), on the host. */
#include "ff7_trail.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

static char buf[65536];
static const char *fmt(void) { ff7_trail_format(buf, sizeof buf); return buf; }
/* the line of the slot named `name` (a copy), or "" */
static char line_buf[4096];
static const char *line_of(const char *name) {
    char key[64];
    snprintf(key, sizeof key, " %s ", name);
    const char *p = strstr(fmt(), key);
    line_buf[0] = 0;
    if (!p) return line_buf;
    while (p > buf && p[-1] != '\n') p--;
    const char *e = strchr(p, '\n');
    size_t n = e ? (size_t)(e - p) : strlen(p);
    if (n >= sizeof line_buf) n = sizeof line_buf - 1;
    memcpy(line_buf, p, n);
    line_buf[n] = 0;
    return line_buf;
}

static volatile uint32_t cur_func = 0x00676578u;
static const char *volatile cur_import = "GetTickCount";

static void *worker(void *arg) {
    (void)arg;
    ff7_trail_name("worker");
    ff7_trail_begin("decode", 7);
    ff7_trail_end();
    return NULL;
}

static void *unnamed(void *arg) {
    (void)arg;
    ff7_trail_begin("vkQueueSubmit", 0);
    ff7_trail_mark("cmd", 3);
    /* returns inside the scope: the slot keeps it */
    return NULL;
}

int main(void) {
    /* off: probes do nothing, no slot is made */
    ff7_trail_enable(0, &cur_func, &cur_import);
    ff7_trail_name("main");
    ff7_trail_begin("off", 1);
    CHECK(strstr(fmt(), " main ") == NULL);

    ff7_trail_enable(1, &cur_func, &cur_import);
    CHECK(strncmp(fmt(), "trail #", 7) == 0);
    CHECK(strstr(buf, "game: func 00676578 import GetTickCount") != NULL);

    /* nested scopes, a note and the event list */
    ff7_trail_name("main");
    ff7_trail_begin("frame", 0);
    ff7_trail_begin("load", 0x2a);
    ff7_trail_note("field/md1stin.p");
    ff7_trail_mark("tick", 0);
    const char *l = line_of("main");
    CHECK(strstr(l, "live") != NULL);
    CHECK(strstr(l, "in: frame ") != NULL);
    CHECK(strstr(l, " > load(2a) ") != NULL);
    CHECK(strstr(l, "last note \"field/md1stin.p\"") != NULL);
    CHECK(strstr(l, "last: .tick ") != NULL);           /* newest first */
    CHECK(strstr(l, ">load(2a) ") != NULL);
    CHECK(strstr(l, "ev 3") != NULL);                     /* begin, begin, mark */
    ff7_trail_end();
    ff7_trail_end();
    l = line_of("main");
    CHECK(strstr(l, "in: -") != NULL);                    /* no scope left */
    CHECK(strstr(l, "last: <frame ") != NULL);

    /* an extra end does nothing */
    ff7_trail_end();
    l = line_of("main");
    CHECK(strstr(l, "in: -") != NULL);

    /* deeper than the stack keeps: counted, the first 8 shown, and the ends still pair up */
    for (int i = 0; i < 12; i++) ff7_trail_begin("deep", (uint32_t)i);
    l = line_of("main");
    CHECK(strstr(l, "(+4 deeper)") != NULL);
    for (int i = 0; i < 12; i++) ff7_trail_end();
    l = line_of("main");
    CHECK(strstr(l, "in: -") != NULL);

    /* a long note is cut, not overrun */
    char longnote[200];
    memset(longnote, 'x', sizeof longnote - 1);
    longnote[sizeof longnote - 1] = 0;
    ff7_trail_note(longnote);
    l = line_of("main");
    CHECK(strstr(l, "last note \"...xxxxxxxx") != NULL);
    CHECK(strstr(l, "xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx") == NULL);

    /* a long path keeps its end */
    ff7_trail_note("/Volumes/Overflow/ff7-recomp-nx/build/repro-load/game/mods/Textures/field/md1stin/md1stin_00_00.png");
    l = line_of("main");
    CHECK(strstr(l, "md1stin_00_00.png\"") != NULL);
    CHECK(strstr(l, "/Volumes/") == NULL);

    /* a thread that ended: its slot says so */
    pthread_t t;
    pthread_create(&t, NULL, worker, NULL);
    pthread_join(t, NULL);
    l = line_of("worker");
    CHECK(strstr(l, "ended") != NULL);
    CHECK(strstr(l, "last: <decode(7) ") != NULL);

    /* an unnamed thread is named by its first scope, and an open scope at its end is kept */
    pthread_create(&t, NULL, unnamed, NULL);
    pthread_join(t, NULL);
    l = line_of("first:vkQueueSubmit");
    CHECK(l[0] != 0);
    CHECK(strstr(l, "in: vkQueueSubmit ") != NULL);
    CHECK(strstr(l, "last: .cmd(3) ") != NULL);

    /* live slots are listed before ended ones */
    fmt();
    CHECK(strstr(buf, " main ") < strstr(buf, " worker "));

    /* many short threads: slots are reused, nothing overflows */
    for (int i = 0; i < 200; i++) {
        pthread_create(&t, NULL, worker, NULL);
        pthread_join(t, NULL);
    }
    CHECK(strstr(fmt(), " main ") != NULL);

    /* a small buffer is cut and NUL-terminated */
    char small[40];
    size_t n = ff7_trail_format(small, sizeof small);
    CHECK(n < sizeof small && small[n] == 0);

    /* the writer rewrites the file in place: a shorter text leaves no tail of the longer one */
    setenv("FF7_TRAIL_PATH", "build/test_trail/trail.txt", 1);
    CHECK(ff7_trail_write() == 0);
    for (int i = 0; i < 12; i++) ff7_trail_begin("deep", (uint32_t)i);
    CHECK(ff7_trail_write() == 0);
    for (int i = 0; i < 12; i++) ff7_trail_end();
    CHECK(ff7_trail_write() == 0);
    FILE *f = fopen("build/test_trail/trail.txt", "rb");
    CHECK(f != NULL);
    if (f) {
        static char file[65536];
        size_t got = fread(file, 1, sizeof file - 1, f);
        fclose(f);
        file[got] = 0;
        CHECK(strstr(file, "deep") == NULL || strstr(file, "in: deep") == NULL);
        CHECK(strncmp(file, "trail #", 7) == 0);
    }

    /* the teardown's finish removes the file; the next write makes it again */
    ff7_trail_finish();
    CHECK(fopen("build/test_trail/trail.txt", "rb") == NULL);
    CHECK(ff7_trail_write() == 0);
    f = fopen("build/test_trail/trail.txt", "rb");
    CHECK(f != NULL);
    if (f) fclose(f);
    ff7_trail_finish();

    /* FF7_DEBUG=1 (the launcher's Debug mode) turns the trail on at 200 ms; FF7_TRAIL, when set, decides */
    unsetenv("FF7_TRAIL");
    unsetenv("FF7_DEBUG");
    CHECK(ff7_debug_mode() == 0);
    CHECK(ff7_trail_init(&cur_func, &cur_import) == 0);
    setenv("FF7_DEBUG", "1", 1);
    CHECK(ff7_debug_mode() == 1);
    CHECK(ff7_trail_init(&cur_func, &cur_import) == 200);
    setenv("FF7_TRAIL", "0", 1);
    CHECK(ff7_trail_init(&cur_func, &cur_import) == 0);    /* an explicit 0 wins */
    setenv("FF7_TRAIL", "500", 1);
    CHECK(ff7_trail_init(&cur_func, &cur_import) == 500);
    setenv("FF7_DEBUG", "0", 1);
    unsetenv("FF7_TRAIL");
    CHECK(ff7_debug_mode() == 0);
    CHECK(ff7_trail_init(&cur_func, &cur_import) == 0);
    unsetenv("FF7_DEBUG");

    if (fails) { fprintf(stderr, "test_trail: %d failure(s)\n", fails); return 1; }
    printf("test_trail: all passed\n");
    return 0;
}
