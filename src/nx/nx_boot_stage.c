/* nx_boot_stage.c - logs/boot_stage.txt: "load: main" at main's first line, and the trail read back at the next start
 * (nx_boot_stage.h). Nothing here runs inside libnx's start-up or exit (M4b fix round 5). */
#include "nx_boot_stage.h"
#include "nx_heap_priv.h"
#include "nx_log.h"
#include "nx_pure.h"
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <switch.h>

#define STAGE_PATH NX_LOG_DIR "/" NX_BOOT_STAGE_FILE

static uint64_t now_ms(void) { return armGetSystemTick() * 1000 / armGetSystemTickFreq(); }

void nx_boot_stage(const char *stage)
{
    char line[256];
    if (nx_boot_stage_format(line, sizeof line, now_ms(), stage) != 0) return;
    const size_t len = strlen(line);
    const int fd = open(STAGE_PATH, O_WRONLY | O_CREAT | O_APPEND, 0666);
    if (fd < 0) return;
    if (write(fd, line, len) == (ssize_t)len) fsync(fd);
    close(fd);
}

void nx_boot_stage_main(int argc, char **argv)
{
    char s[224];
    int at = snprintf(s, sizeof s, "load: main (static initialisation done), argc %d:", argc);
    for (int i = 0; i < argc && argv && at > 0 && (size_t)at < sizeof s; i++)
        at += snprintf(s + at, sizeof s - at, " %s", argv[i] ? argv[i] : "(null)");
    nx_boot_stage(s);
}

static char g_before[256];

const char *nx_boot_trail_before_this_load(void) { return g_before; }

void nx_boot_trail_log(void)
{
    static char text[16384];
    size_t got = 0;
    FILE *f = fopen(STAGE_PATH, "r");
    if (!f) {
        nx_logf("nx: boot trail: %s not found (errno %d)", STAGE_PATH, errno);
        return;
    }
    /* the tail when it is larger than the buffer: the latest stages matter */
    if (fseek(f, 0, SEEK_END) == 0) {
        const long size = ftell(f);
        if (size > (long)sizeof text - 1) fseek(f, size - (long)(sizeof text - 1), SEEK_SET);
        else fseek(f, 0, SEEK_SET);
    }
    got = fread(text, 1, sizeof text - 1, f);
    text[got] = 0;
    fclose(f);
    unsigned lines = 0;
    for (const char *p = text; *p; p++) lines += *p == '\n';
    nx_logf("nx: boot trail (%s, %u line(s), oldest first; this load began at t=%" PRIu64 "):", STAGE_PATH, lines,
            g_nx_ih.start_tick * 1000 / armGetSystemTickFreq());
    for (char *p = text; *p;) {
        char *end = strchr(p, '\n');
        if (end) *end = 0;
        if (*p) nx_logf("nx: boot trail: %s", p);
        if (!end) break;
        *end = '\n';
        p = end + 1;
    }
    if (nx_boot_trail_last_before(text, g_nx_ih.start_tick * 1000 / armGetSystemTickFreq(), g_before, sizeof g_before))
        nx_logf("nx: boot trail: the last stage before this load: %s", g_before);
    else
        nx_logf("nx: boot trail: no stage from before this load");
    /* emptied: the next start sees only what came after this one */
    FILE *w = fopen(STAGE_PATH, "w");
    if (w) fclose(w);
}
