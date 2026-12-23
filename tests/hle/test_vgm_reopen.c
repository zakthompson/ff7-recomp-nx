/* Host test (tools/test_paths.sh) of vgmstream's own file reader (external/deps/vgmstream/src/base/streamfile_stdio.c) as this
 * port builds it (src/ffnx_port/include/ffnx_file_paths.h), with the console's reopening by dup switched on (the Mac's build has
 * none). vgmstream opens a sound file again for each stream it reads from it. Two descriptors made by dup share one offset, and
 * newlib's FILE trusts its own idea of it, so with a large buffer one channel read the other's bytes (S1c Task 27). So here:
 * each opened FILE has an offset of its own and the buffer of FF7_READ_BUF_KB, and a file that cannot be opened again fails, with
 * nothing left open and the first one still good.
 * The offsets are looked at, not the bytes alone: this computer's stdio reads the right bytes either way. */
#include <errno.h>
#include <fcntl.h>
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

static int g_opens, g_card_error;
FILE *ffnx_fopen(const char *path, const char *mode)   /* win32_compat.cpp's, without the path mapping */
{
    if (g_card_error) { errno = EIO; return NULL; }
    FILE *f = fopen(path, mode);
    if (f) { ff7_files_read_buffer(f, mode); g_opens++; }
    return f;
}

#define N (300 * 1024)
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); return 1; } } while (0)
static unsigned char data[N], got[N];

static FILE *file_of(STREAMFILE *s) { return *(FILE **)(s + 1); }   /* STDIO_STREAMFILE: the callbacks, then its FILE */
static off_t at_of(STREAMFILE *s) { return lseek(fileno(file_of(s)), 0, SEEK_CUR); }
static int next_fd(void) { const int fd = open("/dev/null", O_RDONLY); close(fd); return fd; }
static int make(char *path, int n) { const int fd = mkstemp(path); return fd >= 0 && write(fd, data, (size_t)n) == n && close(fd) == 0; }

int main(void)
{
    for (int i = 0; i < N; i++) data[i] = (unsigned char)(i * 31 + (i >> 9));
    char path[] = "/tmp/test_vgm_reopenXXXXXX", small[] = "/tmp/test_vgm_reopenXXXXXX";
    CHECK(make(path, N) && make(small, 5000));
    unsetenv("FF7_READ_BUF_KB");
    const int fd0 = next_fd();
    STREAMFILE *a = open_stdio_streamfile(path);
    CHECK(a);
    STREAMFILE *b = a->open(a, path, 0), *c = a->open(a, path, 0);
    CHECK(b && c);

    /* an offset each: one descriptor moved, the others stand */
    STREAMFILE *const s[3] = { a, b, c };
    for (int i = 0; i < 3; i++) {
        off_t was[3];
        for (int k = 0; k < 3; k++) was[k] = at_of(s[k]);
        CHECK(lseek(fileno(file_of(s[i])), was[i] + 12345, SEEK_SET) == was[i] + 12345);
        for (int k = 0; k < 3; k++) CHECK(at_of(s[k]) == was[k] + (k == i ? 12345 : 0));
        CHECK(lseek(fileno(file_of(s[i])), was[i], SEEK_SET) == was[i]);
    }
    CHECK(g_opens == 3);   /* through the port's fopen: the path mapping, the mods, the buffer */

    /* two channels, 16 KB blocks by turns, not on a 1 KB boundary */
    for (int at = 0x54; at < N; at += 4000) {
        const int n = N - at < 4000 ? N - at : 4000;
        CHECK((int)(at / 16384 % 2 ? b : c)->read(at / 16384 % 2 ? b : c, got + at, at, (size_t)n) == n);
    }
    CHECK(!memcmp(got + 0x54, data + 0x54, N - 0x54));
#if defined(__APPLE__) || defined(__FreeBSD__)
    CHECK(file_of(b)->_bf._size == 65536 && file_of(c)->_bf._size == 65536);
#endif
    b->close(b);
    c->close(c);

    /* it cannot be opened again: a card error, then the file gone. No stream, nothing left open, the first one reads on */
    const int fd1 = next_fd();
    g_card_error = 1;
    CHECK(!a->open(a, path, 0) && next_fd() == fd1);
    g_card_error = 0;
    unlink(path);
    CHECK(!a->open(a, path, 0) && next_fd() == fd1);
    memset(got, 0, sizeof got);
    CHECK(a->read(a, got, 70001, 50000) == 50000 && !memcmp(got, data + 70001, 50000));
    a->close(a);
    CHECK(next_fd() == fd0);

    /* a small file is read whole and closed at once; it is opened again by its name too */
    a = open_stdio_streamfile(small);
    CHECK(a && !file_of(a) && (b = a->open(a, small, 0)) && b->read(b, got, 0, 5000) == 5000 && !memcmp(got, data, 5000));
    b->close(b);
    unlink(small);
    CHECK(!a->open(a, small, 0) && a->read(a, got, 1000, 4000) == 4000 && !memcmp(got, data + 1000, 4000));
    a->close(a);
    CHECK(next_fd() == fd0);
    printf("test_vgm_reopen: ok\n");
    return 0;
}
