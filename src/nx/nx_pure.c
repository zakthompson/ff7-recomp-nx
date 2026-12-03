#include "nx_pure.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

nx_heap_plan nx_heap_split(uint64_t override_bytes, uint64_t want_host_bytes, uint64_t granule)
{
    nx_heap_plan p = {0, 0};
    if (granule == 0) granule = 1;
    const uint64_t total = override_bytes - override_bytes % granule;
    uint64_t host = (want_host_bytes + granule - 1) / granule * granule;
    if (host > total) host = total;
    const uint64_t keep = (uint64_t)NX_HEAP_KEEP_MB * NX_MB;
    if (total - host < keep) {
        host = total > keep ? (total - keep) / granule * granule : 0;
    }
    if (host < (uint64_t)NX_HEAP_MIN_HOST_MB * NX_MB) return p;   /* refuse */
    p.host_bytes = host;
    p.give_back_bytes = override_bytes - host;
    return p;
}

const char *nx_launch_problem(const nx_launch_info *li)
{
    if (li->applet_type != 0 || li->sys_resource == 0)
        return "Launch ff7-recomp-nx by holding R while starting a game (title takeover). "
               "Applet mode does not have enough memory.";
    return NULL;
}

const char *nx_launch_refusal(const nx_launch_info *li, const char *heap_problem)
{
    const char *p = nx_launch_problem(li);
    return p ? p : heap_problem;
}

int nx_env_load(const char *path)
{
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    char line[1024];
    int n = 0;
    while (fgets(line, sizeof line, f)) {
        size_t len = strlen(line);
        if (len == sizeof line - 1 && line[len - 1] != '\n') {   /* overlong line: drop the rest of it */
            int c;
            while ((c = fgetc(f)) != EOF && c != '\n') {}
            continue;
        }
        line[strcspn(line, "\r\n")] = 0;
        char *eq = strchr(line, '=');
        if (!eq || eq == line || line[0] == '#') continue;
        *eq = 0;
        if (setenv(line, eq + 1, 1) == 0) n++;
    }
    fclose(f);
    return n;
}

int64_t nx_marker_time(const char *text)
{
    long long t = 0;
    if (!text || sscanf(text, "running %lld", &t) != 1 || t < 0) return 0;
    return (int64_t)t;
}

uint32_t nx_erpt_candidates(const uint8_t *list, int64_t from, uint32_t max, uint32_t *idx)
{
    uint32_t count = 0, n = 0;
    memcpy(&count, list, 4);
    for (uint32_t k = 0; k < count && k < 12 && n < max; k++) {
        int64_t when = 0;
        memcpy(&when, list + 8 + (size_t)k * NX_ERPT_ENTRY + NX_ERPT_WHEN, 8);
        if (from && when < from - 5) break;
        idx[n++] = k;
    }
    return n;
}
