/* ff7_files.h - read buffers for the game's read-only files (ff7_files.c; S1c lever 3). Standalone: no win32hle.h.
 * Every read-only stream the game (pcrecomp's CreateFileA, hle_file_reopen) or FFNx (ffnx_fopen) opens gets a stdio
 * buffer of FF7_READ_BUF_KB, so the thousands of small reads at a loading boundary become a few card reads. */
#ifndef FF7_FILES_H
#define FF7_FILES_H
#include <stddef.h>
#include <stdio.h>
#if !defined(_WIN32)
#include <sys/types.h>   /* off_t */
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* FF7_READ_BUF_KB (env, read once at the first call): the stdio buffer, in bytes, a read-only game file gets. Unset: the
 * default (64 KB: Q-S1c-4 measured shorter loading hitches than 16 KB or none); "0": none (stdio's own, as before); 1..1024 KB; anything else: the default,
 * with one "[ff7] files: FF7_READ_BUF_KB=<v> ignored" line. */
size_t ff7_files_read_buf_bytes(void);
/* 1 for a pure read mode ("r", "rb", "rt"): no '+', 'w' or 'a'. */
int ff7_files_read_only_mode(const char *mode);
/* setvbuf(f, NULL, _IOFBF, size) on a read-only stream right after its fopen (before any I/O); a no-op for size 0 or a
 * write mode. stdio owns the buffer (freed at fclose). */
void ff7_files_read_buffer(FILE *f, const char *mode);
/* fdopen with that buffer: vgmstream reopens a playing file by dup and fdopen (src/ffnx_port/include/ffnx_file_paths.h), and
 * its reads, 32 KB at a time, are made by the audio mixer. */
FILE *ff7_files_fdopen(int fd, const char *mode);
/* pcrecomp's path index hooks (nx-0013), set by ff7_files_install. path_absent: 1 when the path index says host is
 * missing (ff7_pathindex_lookup == FF7PI_ABSENT; 0 when off, unknown or present). path_changed: after the HLE created or
 * wrote host: how 0 notes FF7PI_CREATED_FILE, any other how FF7PI_CHANGED (its folder listed again). */
int ff7_files_path_absent(const char *host);
void ff7_files_path_changed(const char *host, int how);
/* ff7_hle_register: sets pcrecomp's hle_file_opened, hle_path_absent and hle_path_changed (release stores) and logs once:
 * "[ff7] files: read buffer <N> KB (FF7_READ_BUF_KB); stdio's own <B> B, st_blksize <S>" (B, S: from a probe FILE on
 * ff7_en.exe; B from fp->_bf._size on newlib and BSD, "?" elsewhere). */
void ff7_files_install(void);
/* Tests only (tests/hle/test_files.c): forget the knob, so the next call reads FF7_READ_BUF_KB again. */
void ff7_files_reset(void);

#if !defined(_WIN32)
/* fseeko(f, off, SEEK_SET) for a READ-ONLY stream, skipped when the stream is already at off with neither its EOF nor
 * its error flag set: that fseek would change nothing but drop the buffer (newlib and BSD drop it at every seek when
 * the buffer is not st_blksize, as FF7_READ_BUF_KB's are). 0, or fseeko's -1. Not for a write stream: a write then a
 * read needs the seek. Header-inline: the .iro reader (src/mods/iro.cpp) uses it without the HLE. */
static inline int ff7_files_seek_set(FILE *f, off_t off) {
    if (!feof(f) && !ferror(f) && ftello(f) == off) return 0;
    return fseeko(f, off, SEEK_SET);
}
#endif

#ifdef __cplusplus
}
#endif
#endif
