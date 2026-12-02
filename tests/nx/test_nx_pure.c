/* nx pure helpers (src/nx/nx_pure.c): heap split, launch check, env.txt loader. Built by tools/test_nx_pure.sh. */
#include "nx_pure.h"
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); return 1; } } while (0)
#define MB NX_MB
#define MSG "Launch ff7-recomp-nx by holding R while starting a game (title takeover). Applet mode does not have enough memory."

static int test_nx_heap_split(void)
{
    nx_heap_plan p = nx_heap_split(9001 * MB, 3072 * MB, 2 * MB);
    CHECK(p.host_bytes == 3072 * MB);
    CHECK(p.give_back_bytes == 9001 * MB - 3072 * MB);
    p = nx_heap_split(5000 * MB, 3072 * MB, 2 * MB);
    CHECK(p.host_bytes == 2696 * MB);
    CHECK(5000 * MB - p.host_bytes == 2304 * MB);
    CHECK(p.give_back_bytes == 2304 * MB);
    p = nx_heap_split(3000 * MB, 3072 * MB, 2 * MB);
    CHECK(p.host_bytes == 0 && p.give_back_bytes == 0);
    p = nx_heap_split(9001 * MB, 3071 * MB + 1, 2 * MB);   /* odd request rounds up to 2 MB */
    CHECK(p.host_bytes == 3072 * MB);
    p = nx_heap_split(9001 * MB, 1025 * MB, 2 * MB);
    CHECK(p.host_bytes == 1026 * MB);
    p = nx_heap_split(9001 * MB, 100 * MB, 2 * MB);        /* under the 1024 MB floor: refuse */
    CHECK(p.host_bytes == 0);
    p = nx_heap_split(3400 * MB, 3072 * MB, 2 * MB);       /* 3400-2304 = 1096 MB, still >= 1024 */
    CHECK(p.host_bytes == 1096 * MB);
    return 0;
}

static int test_nx_launch_problem(void)
{
    nx_launch_info ok = { 0, 48 * MB, 9001 * MB };
    CHECK(nx_launch_problem(&ok) == NULL);
    nx_launch_info nores = { 0, 0, 9001 * MB };
    CHECK(nx_launch_problem(&nores) && strcmp(nx_launch_problem(&nores), MSG) == 0);
    nx_launch_info applet = { 3, 48 * MB, 9001 * MB };
    CHECK(nx_launch_problem(&applet) && strcmp(nx_launch_problem(&applet), MSG) == 0);
    return 0;
}

static int test_nx_env_load(void)
{
    char path[] = "/tmp/test_nx_env_XXXXXX";
    int fd = mkstemp(path);
    CHECK(fd >= 0);
    const char *txt = "# a comment\n\nNXT_A=b=c\r\nNXT_B=\n#NXT_C=1\nnoequals\n=novalue\nNXT_D=x y\n";
    CHECK(write(fd, txt, strlen(txt)) == (ssize_t)strlen(txt));
    close(fd);
    unsetenv("NXT_A"); unsetenv("NXT_B"); unsetenv("NXT_C"); unsetenv("NXT_D");
    CHECK(nx_env_load(path) == 3);
    CHECK(getenv("NXT_A") && strcmp(getenv("NXT_A"), "b=c") == 0);
    CHECK(getenv("NXT_B") && getenv("NXT_B")[0] == 0);
    CHECK(getenv("NXT_C") == NULL);
    CHECK(getenv("NXT_D") && strcmp(getenv("NXT_D"), "x y") == 0);
    unlink(path);
    CHECK(nx_env_load("/nonexistent/env.txt") == -1);
    return 0;
}

static void put_report(uint8_t *list, uint32_t k, int64_t when)
{
    memcpy(list + 8 + k * NX_ERPT_ENTRY + NX_ERPT_WHEN, &when, 8);
}

static int test_nx_erpt_window(void)
{
    static uint8_t list[0x15E8];
    uint32_t idx[16];
    uint32_t count = 5;
    memcpy(list, &count, 4);
    put_report(list, 0, 1000); put_report(list, 1, 900); put_report(list, 2, 100);   /* newest first */
    put_report(list, 3, 90); put_report(list, 4, 80);
    CHECK(nx_erpt_candidates(list, 0, 16, idx) == 5);            /* no bound */
    CHECK(nx_erpt_candidates(list, 897, 16, idx) == 2);          /* 900 >= 897-5, 100 is older: stop */
    CHECK(idx[0] == 0 && idx[1] == 1);
    CHECK(nx_erpt_candidates(list, 905, 16, idx) == 2);          /* 900 >= 905-5 (inside the 5 s slack) */
    CHECK(nx_erpt_candidates(list, 906, 16, idx) == 1);          /* 900 < 901 */
    CHECK(nx_erpt_candidates(list, 5000, 16, idx) == 0);         /* all older: none */
    CHECK(nx_erpt_candidates(list, 0, 3, idx) == 3);             /* max */
    count = 40; memcpy(list, &count, 4);
    CHECK(nx_erpt_candidates(list, 0, 64, idx) == 12);           /* the newest 12 only */
    return 0;
}

static int test_nx_marker_time(void)
{
    CHECK(nx_marker_time("running 1764700000\n") == 1764700000);
    CHECK(nx_marker_time("running\n") == 0);
    CHECK(nx_marker_time("") == 0);
    CHECK(nx_marker_time(NULL) == 0);
    return 0;
}

int main(void)
{
    int fails = 0;
    fails += test_nx_heap_split();
    fails += test_nx_launch_problem();
    fails += test_nx_env_load();
    fails += test_nx_erpt_window();
    fails += test_nx_marker_time();
    puts(fails ? "test_nx_pure: FAILED" : "test_nx_pure: all passed");
    return fails ? 1 : 0;
}
