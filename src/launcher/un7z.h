/* un7z.h: the launcher's .7z unpacker (un7z.c, C, the LZMA SDK's 7z reader). One unpack at a time: the cancel flag,
 * the progress counters and the heap cap are process-wide. */
#pragma once
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Unpacks archive into outdir (made if absent). 0 ok; -1 with a message in err. */
int ff7_un7z(const char *archive, const char *outdir, char *err, size_t errlen);
/* Stops a running ff7_un7z (from any thread): it returns -1 with "cancelled". ff7_un7z clears the flag as it starts. */
void ff7_un7z_cancel(void);
/* Unpacked bytes so far and in all, for the running (or last) ff7_un7z. */
void ff7_un7z_progress(unsigned long long *done, unsigned long long *total);

/* A block that cannot be streamed (BCJ2 or a filter) decodes into one heap buffer of its unpacked size, at most this
 * (M4b-R15); a larger one is refused. The default; ff7_un7z_set_heap_max changes it at run time. */
#define FF7_UN7Z_HEAP_MAX (256u << 20)
void ff7_un7z_set_heap_max(size_t bytes);   /* 0 restores FF7_UN7Z_HEAP_MAX */

/* Hooks: un7z.c holds weak defaults (free space unknown: not checked; nothing logged); the launcher core defines them all
 * (src/launcher/core/mod_downloader.cpp). */
unsigned long long ff7_un7z_free_space(const char *dir);   /* bytes free where dir is; 0 = unknown (M4b-R24) */
/* Before a file of `size` bytes (a block file, or a file split out of one) is first opened for writing: the core makes
 * it a big file on the Switch when it cannot be a plain file on FAT32 (ff7l::create_big_file). Default: nothing. */
void ff7_un7z_before_write(const char *path, unsigned long long size);
/* After SzArEx_Open: the archive's blocks, the largest LZMA/LZMA2 dictionary among them, and the unpacked total. */
void ff7_un7z_on_open(unsigned blocks, unsigned long long dict_bytes, unsigned long long unpacked);
/* As block index (1-based) of blocks starts to decode: its own dictionary (0: none) and its unpacked size (L8). */
void ff7_un7z_on_block(unsigned index, unsigned blocks, unsigned long long dict_bytes, unsigned long long unpacked);

#ifdef __cplusplus
}
#endif
