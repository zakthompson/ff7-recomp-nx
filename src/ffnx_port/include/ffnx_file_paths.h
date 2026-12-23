/* ffnx_file_paths.h - force-included into the audio libraries' file openers (vgmstream's
 * streamfile_stdio.c, SoLoud's soloud_file.cpp). FFNx hands them the game's own paths
 * ("C:\FF7\data\movies\opening.ogg", "<basedir>/data\sound\audio.dat", music/vgmstream/...),
 * so their fopen goes through the game's path mapping and the mod overlay, as FFNx's own
 * file calls do (ffnx_prelude.h).
 *
 * vgmstream opens a sound file again for each stream it reads from it, on the console by dup and fdopen. Descriptors made by dup
 * share one offset, and newlib's fseeko trusts the offset its FILE remembers: with the buffer of FF7_READ_BUF_KB, a sound with one
 * stream per channel then read the other channel's bytes. So its dup fails here, and it takes its own way out: the file is opened
 * by its path, through ffnx_fopen, with an offset and a buffer of its own (as it does by itself on the Mac and Android). */
#ifndef FFNX_FILE_PATHS_H
#define FFNX_FILE_PATHS_H
#include <stdio.h>
#include <unistd.h>   /* before the macro below, which must not meet its dup */
#ifdef __cplusplus
extern "C" {
#endif
FILE *ffnx_fopen(const char *path, const char *mode);
#ifdef __cplusplus
}
#endif
#define fopen(p, m) ffnx_fopen(p, m)
#define dup(fd) (-1)
#endif
