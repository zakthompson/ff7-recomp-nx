/* Host test (tools/test_paths.sh) of vgmstream's own file reader (external/deps/vgmstream/src/base/streamfile_stdio.c) as this
 * port builds it (src/ffnx_port/include/ffnx_file_paths.h), with the console's reopening by dup and fdopen switched on: the
 * FILE that plays the music has FF7_READ_BUF_KB's buffer, so a refill of vgmstream's own 32 KB is one request to the card and
 * not 32 (S1c Task 27); the bytes are the file's. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "ff7_files.h"
#include "streamfile.h"

void (*hle_file_opened)(FILE *f, const char *mode);
int (*hle_path_absent)(const char *host);
void (*hle_path_changed)(const char *host, int how);
int vgmstream_is_virtual_filename(const char *name) { (void)name; return 0; }
void vgm_logi(const char *fmt, ...) { (void)fmt; }

static FILE *g_first;
FILE *ffnx_fopen(const char *path, const char *mode)   /* win32_compat.cpp's, without the path mapping */
{
    g_first = fopen(path, mode);
    if (g_first) ff7_files_read_buffer(g_first, mode);
    return g_first;
}

#define N (300 * 1024)
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); return 1; } } while (0)

int main(void)
{
    static unsigned char data[N], got[N];
    for (int i = 0; i < N; i++) data[i] = (unsigned char)(i * 31 + (i >> 9));
    char path[] = "/tmp/test_vgm_reopenXXXXXX";
    const int fd = mkstemp(path);
    CHECK(fd >= 0 && write(fd, data, N) == N && close(fd) == 0);
    unsetenv("FF7_READ_BUF_KB");
    STREAMFILE *a = open_stdio_streamfile(path);
    CHECK(a);
    STREAMFILE *b = a->open(a, path, 0);
    CHECK(b);
    /* STDIO_STREAMFILE: the callbacks, then its FILE */
    FILE *fa = *(FILE **)(a + 1), *fb = *(FILE **)(b + 1);
    CHECK(fa == g_first && fb != fa);   /* reopened from the descriptor, not by name */
    for (int at = 0; at < N; at += 5000) {
        const int n = N - at < 5000 ? N - at : 5000;
        CHECK((int)b->read(b, got + at, at, n) == n);
    }
    CHECK(!memcmp(got, data, N));
#if defined(__APPLE__) || defined(__FreeBSD__)
    CHECK(fb->_bf._size == 65536);
#endif
    b->close(b);
    a->close(a);
    unlink(path);
    printf("test_vgm_reopen: ok\n");
    return 0;
}
