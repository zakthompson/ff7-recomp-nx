#include "nx_files.h"
#include <dirent.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

/* The shader set the card holds: Vulkan's (.vk.) on Switch 2 and the host builds, OpenGL ES's (.gles.) on Switch 1, whose
 * card is staged with the *.gles.* set only. NX_FILES_GLES=1 forces the Switch 1 name (tests/nx/test_nx_files_gles.c). */
#ifndef NX_FILES_GLES
#if defined(__SWITCH__) && !defined(__SWITCH2__)
#define NX_FILES_GLES 1
#else
#define NX_FILES_GLES 0
#endif
#endif

static const char *const k_required[] = {
    "ff7_en.exe",
    "data/lang-en/kernel/KERNEL.BIN",
    "data/menu",
    "data/sound/audio.dat",
#if NX_FILES_GLES
    "shaders/FFNx.flat.gles.vert",
#else
    "shaders/FFNx.flat.vk.vert",
#endif
    "FFNx.toml",
};

/* Appends to path (a folder) the entry of that folder whose name is `name` in any case. 0 when there is none. */
static int find_entry(char *path, size_t cap, const char *name, size_t len)
{
    DIR *d = opendir(path);
    if (!d) return 0;
    const struct dirent *e;
    int found = 0;
    while ((e = readdir(d)) != NULL) {
        if (strlen(e->d_name) == len && strncasecmp(e->d_name, name, len) == 0) {
            const size_t at = strlen(path);
            found = snprintf(path + at, cap - at, "/%s", e->d_name) < (int)(cap - at);
            break;
        }
    }
    closedir(d);
    return found;
}

/* Whether game_dir/rel exists, each part of rel matched in any case. */
static int present(const char *game_dir, const char *rel)
{
    char path[1024];
    if (snprintf(path, sizeof path, "%s", game_dir) >= (int)sizeof path) return 0;
    for (const char *p = rel; *p;) {
        const char *slash = strchr(p, '/');
        const size_t len = slash ? (size_t)(slash - p) : strlen(p);
        if (!find_entry(path, sizeof path, p, len)) return 0;
        p += len + (slash != NULL);
    }
    struct stat st;
    return stat(path, &st) == 0;
}

const char *nx_first_missing(const char *game_dir)
{
    for (size_t i = 0; i < sizeof k_required / sizeof k_required[0]; i++)
        if (!present(game_dir, k_required[i])) return k_required[i];
    return NULL;
}
