/* the host's stand-in for newlib's malloc.h: test_gl_bocache.c counts what the driver takes from the heap, and refuses it */
#ifndef NV_HOST_MALLOC_H
#define NV_HOST_MALLOC_H
#include <stddef.h>
void *t_memalign(size_t align, size_t size);
void t_free(void *p);
#define memalign t_memalign
#define free t_free
#endif
