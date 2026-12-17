/* nx_files.c built with -DNX_FILES_GLES=1 (the Switch 1 game): it requires the OpenGL ES shader set the Switch 1 card
 * holds (shaders/FFNx.flat.gles.vert), not Vulkan's. The Vulkan variant is test_nx_required_files in test_nx_pure.c. */
#include "nx_files.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int touch(const char *dir, const char *rel)
{
    char p[512];
    snprintf(p, sizeof p, "%s/%s", dir, rel);
    for (char *s = p + strlen(dir) + 1; *s; s++)
        if (*s == '/') { *s = 0; mkdir(p, 0755); *s = '/'; }
    FILE *f = fopen(p, "w");
    if (!f) return -1;
    fclose(f);
    return 0;
}

#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); return 1; } } while (0)

int main(void)
{
    char dir[] = "/tmp/test_nx_files_gles_XXXXXX";
    CHECK(mkdtemp(dir) != NULL);
    const char *base[] = { "ff7_en.exe", "data/lang-en/kernel/kernel.bin", "data/menu/menu_us.lgp", "data/sound/audio.dat", "FFNx.toml" };
    for (unsigned i = 0; i < sizeof base / sizeof base[0]; i++) CHECK(touch(dir, base[i]) == 0);
    /* a Vulkan shader alone does not satisfy Switch 1 */
    CHECK(touch(dir, "shaders/FFNx.flat.vk.vert") == 0);
    const char *m = nx_first_missing(dir);
    CHECK(m && strcmp(m, "shaders/FFNx.flat.gles.vert") == 0);
    CHECK(touch(dir, "shaders/FFNx.flat.gles.vert") == 0);
    CHECK(nx_first_missing(dir) == NULL);
    puts("test_nx_files_gles: ok");
    return 0;
}
