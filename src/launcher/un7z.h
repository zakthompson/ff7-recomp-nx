/* un7z.h: the launcher's .7z unpacker (un7z.c, C, the LZMA SDK's 7z reader). One unpack at a time: the cancel flag,
 * the progress counters and the memory cap are process-wide. */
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

/* The most memory a block's dictionaries may take together; an archive that needs more is refused before anything is
 * written. 0, the default: what ff7_un7z_free_memory says less 64 MB. */
void ff7_un7z_set_heap_max(size_t bytes);

/* Hooks: un7z.c holds weak defaults (free space and memory unknown: not checked; nothing logged); the launcher core defines them all
 * (src/launcher/core/mod_downloader.cpp). */
unsigned long long ff7_un7z_free_space(const char *dir);   /* bytes free where dir is; 0 = unknown (M4b-R24) */
unsigned long long ff7_un7z_free_memory(void);             /* bytes malloc can still give; 0 = unknown */
/* Before a file of `size` bytes is first opened for writing: the core makes
 * it a big file on the Switch when it cannot be a plain file on FAT32 (ff7l::create_big_file). Default: nothing. */
void ff7_un7z_before_write(const char *path, unsigned long long size);
/* After SzArEx_Open: the archive's blocks, the largest LZMA/LZMA2 dictionary among them, and the unpacked total. */
void ff7_un7z_on_open(unsigned blocks, unsigned long long dict_bytes, unsigned long long unpacked);
/* As block index (1-based) of blocks starts to decode: its own dictionary (0: none) and its unpacked size (L8). */
void ff7_un7z_on_block(unsigned index, unsigned blocks, unsigned long long dict_bytes, unsigned long long unpacked);

#ifdef __cplusplus
}
#endif
