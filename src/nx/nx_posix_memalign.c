/* posix_memalign for Switch 1 (cmake/bgfx.cmake links it under FF7_BGFX_RENDERERS=nx-gles): devkitA64's newlib declares
 * it, but libnx's C library does not define it (libounce does, for Switch 2), and bimg's astc-encoder calls it
 * (aligned_malloc). memalign and free are newlib's. */
#include <errno.h>
#include <malloc.h>
#include <stdlib.h>

int posix_memalign(void **out, size_t align, size_t size)
{
    if (align < sizeof(void *) || (align & (align - 1))) return EINVAL;   /* a power of two, at least a pointer */
    void *p = memalign(align, size);
    if (!p) return ENOMEM;
    *out = p;
    return 0;
}
