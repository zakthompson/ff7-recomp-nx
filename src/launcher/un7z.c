// src/launcher/un7z.c: moved from src/android/ (Android removal, M4a Task 7) for the Switch launcher, and ported to
// Horizon in M4b (M4b-R15): Horizon cannot map files, so nothing here maps one.
//
// un7z.c: unpack a .7z mod download for the launcher (ModDownloader.java), with the LZMA SDK's 7z
// reader (7-Zip 24.09 C sources, public domain; tools/fetch_deps.sh).
//
// Why native: Java's 7z decoder (commons-compress + xz) holds the LZMA window in one Java array
// at the size the packer chose, 256 MB for 7-Zip's Ultra preset (ChaOS), which is the whole
// default Java heap. The app cannot ask for the large heap either: it moves ART's heap over the
// game's fixed guest arena (0x33000000, src/host/ff7_boot.c). Each solid block ("folder") is
// decoded into a file; a block holding a single file (an .iro, the usual mod) becomes that file
// by a rename.
//
// An LZMA or LZMA2 block (what 7-Zip writes for mods) is decoded as a stream through a buffer of
// its dictionary size and written out as it goes: memory stays at the dictionary (64-256 MB),
// whatever the size of the mod. A streamed block holding several files is then split into them by
// sequential reads of its temp file (1 MB at a time, CRC while copying). Other methods (BCJ2,
// filters) decode into one heap buffer of the block's size, up to FF7_UN7Z_HEAP_MAX (a run-time
// cap: ff7_un7z_set_heap_max); a larger block is refused (M4b-R15). ff7_un7z_cancel() stops a
// streaming decode and a split.
//
// Free space comes from the weak hook ff7_un7z_free_space and the archive's sizes go to
// ff7_un7z_on_open and ff7_un7z_on_block; ff7_un7z_before_write runs before a block file or a
// split-out file is created (a big file on the Switch past FAT32's 4 GB); the launcher core
// defines them (un7z.h).

#include "un7z.h"

#include "7z.h"
#include "7zAlloc.h"
#include "7zCrc.h"
#include "7zFile.h"
#include "Lzma2Dec.h"
#include "LzmaDec.h"

#include <errno.h>
#include <fcntl.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static const ISzAlloc g_alloc = { SzAlloc, SzFree };
static atomic_int g_cancel;
static _Atomic unsigned long long g_done, g_total;   /* unpacked bytes so far / in all (progress) */
static _Atomic size_t g_heap_max = FF7_UN7Z_HEAP_MAX;
void ff7_un7z_cancel(void) { atomic_store(&g_cancel, 1); }
void ff7_un7z_progress(unsigned long long *done, unsigned long long *total) { *done = atomic_load(&g_done); *total = atomic_load(&g_total); }
void ff7_un7z_set_heap_max(size_t bytes) { atomic_store(&g_heap_max, bytes ? bytes : (size_t)FF7_UN7Z_HEAP_MAX); }
#define SZ_CANCELLED 1000
#define COPY_BUF (1u << 20)   /* a streamed block's split reads 1 MB at a time (M4b-R15) */
static const ISzAlloc g_alloc_temp = { SzAllocTemp, SzFreeTemp };

/* The weak defaults (un7z.h): free space unknown (the check is skipped), nothing logged */
__attribute__((weak)) unsigned long long ff7_un7z_free_space(const char *dir) { (void)dir; return 0; }
__attribute__((weak)) void ff7_un7z_before_write(const char *path, unsigned long long size) { (void)path; (void)size; }
__attribute__((weak)) void ff7_un7z_on_open(unsigned blocks, unsigned long long dict_bytes, unsigned long long unpacked) { (void)blocks; (void)dict_bytes; (void)unpacked; }
__attribute__((weak)) void ff7_un7z_on_block(unsigned index, unsigned blocks, unsigned long long dict_bytes, unsigned long long unpacked) { (void)index; (void)blocks; (void)dict_bytes; (void)unpacked; }

static void fail(char *err, size_t n, const char *what, const char *detail) {
    snprintf(err, n, "%s%s%s", what, detail && *detail ? ": " : "", detail ? detail : "");
}

static const char *sres_name(SRes r) {
    switch (r) {
    case SZ_ERROR_DATA: return "damaged data";
    case SZ_ERROR_MEM: return "out of memory";
    case SZ_ERROR_CRC: return "checksum mismatch";
    case SZ_ERROR_UNSUPPORTED: return "unsupported compression method";
    case SZ_ERROR_INPUT_EOF: return "the archive is cut short";
    case SZ_ERROR_ARCHIVE: return "not a valid 7z archive";
    case SZ_ERROR_READ: return "read error";
    case SZ_ERROR_WRITE: return "cannot write (storage full?)";
    case SZ_CANCELLED: return "cancelled";
    default: return "error";
    }
}

/* name of file i as UTF-8, '\\' turned into '/'; NULL when out of memory. *nul: the name holds a NUL before its end
 * (the UTF-8 copy stops there) */
static char *entry_name(const CSzArEx *db, UInt32 i, int *nul) {
    size_t n = SzArEx_GetFileNameUtf16(db, i, NULL);
    UInt16 *w = (UInt16 *)malloc(n * sizeof(UInt16));
    char *s = (char *)malloc(n * 4 + 1);
    if (!w || !s) { free(w); free(s); return NULL; }
    SzArEx_GetFileNameUtf16(db, i, w);
    *nul = 0;
    for (size_t k = 0; k + 1 < n; k++) if (!w[k]) *nul = 1;
    size_t o = 0;
    for (size_t k = 0; k < n && w[k]; k++) {
        UInt32 c = w[k];
        if (c >= 0xD800 && c < 0xDC00 && k + 1 < n && w[k + 1] >= 0xDC00 && w[k + 1] < 0xE000) {
            c = 0x10000 + ((c - 0xD800) << 10) + (w[k + 1] - 0xDC00);
            k++;
        }
        if (c == '\\') c = '/';
        if (c < 0x80) s[o++] = (char)c;
        else if (c < 0x800) { s[o++] = (char)(0xC0 | c >> 6); s[o++] = (char)(0x80 | (c & 0x3F)); }
        else if (c < 0x10000) { s[o++] = (char)(0xE0 | c >> 12); s[o++] = (char)(0x80 | ((c >> 6) & 0x3F)); s[o++] = (char)(0x80 | (c & 0x3F)); }
        else { s[o++] = (char)(0xF0 | c >> 18); s[o++] = (char)(0x80 | ((c >> 12) & 0x3F)); s[o++] = (char)(0x80 | ((c >> 6) & 0x3F)); s[o++] = (char)(0x80 | (c & 0x3F)); }
    }
    s[o] = 0;
    free(w);
    return s;
}

/* outdir/<file i> into path; -1 with err set when the name is absolute, has a ".." component (it would leave
 * outdir), a ':' (a device on Horizon: "sdmc:") or a NUL: "bad path in archive: <name>", as ModDownloader.target
 * words it */
static int out_path(const CSzArEx *db, UInt32 i, const char *outdir, char *path, size_t pathlen, char *err, size_t errlen) {
    int nul = 0;
    char *s = entry_name(db, i, &nul);
    if (!s) { fail(err, errlen, "cannot unpack", "out of memory"); return -1; }
    int bad = nul || s[0] == '/' || s[0] == 0 || strchr(s, ':') != NULL;
    for (char *p = s; *p && !bad;) {
        char *e = strchr(p, '/');
        size_t len = e ? (size_t)(e - p) : strlen(p);
        if (len == 2 && p[0] == '.' && p[1] == '.') bad = 1;
        if (!e) break;
        p = e + 1;
    }
    if (bad) { fail(err, errlen, "bad path in archive", s); free(s); return -1; }
    int n = snprintf(path, pathlen, "%s/%s", outdir, s);
    free(s);
    if (n < 0 || (size_t)n >= pathlen) { fail(err, errlen, "cannot unpack", "a path in the archive is too long"); return -1; }
    return 0;
}

/* Dictionary size of an LZMA or LZMA2 coder, from its properties; 0 for other coders */
static UInt64 coder_dict(const CSzCoderInfo *c, const Byte *props) {
    if (c->MethodID == 0x21) {
        if (c->PropsSize != 1 || props[0] > 40) return 0;
        return props[0] == 40 ? 0xFFFFFFFFu : ((UInt64)(2 | (props[0] & 1)) << (props[0] / 2 + 11));
    }
    if (c->MethodID == 0x30101) {
        if (c->PropsSize < 5) return 0;
        return props[1] | ((UInt32)props[2] << 8) | ((UInt32)props[3] << 16) | ((UInt32)props[4] << 24);
    }
    return 0;
}

/* Block f's LZMA/LZMA2 dictionary (the largest among its coders; 0 when it has none): what ff7_un7z_on_block logs */
static UInt64 folder_dict(const CSzArEx *db, UInt32 f) {
    const CSzAr *p = &db->db;
    CSzFolder folder;
    CSzData sd;
    const Byte *data = p->CodersData + p->FoCodersOffsets[f];
    sd.Data = data;
    sd.Size = p->FoCodersOffsets[(size_t)f + 1] - p->FoCodersOffsets[f];
    if (SzGetNextFolderItem(&folder, &sd) != SZ_OK) return 0;
    UInt64 best = 0;
    for (UInt32 k = 0; k < folder.NumCoders; k++) {
        UInt64 d = coder_dict(&folder.Coders[k], data + folder.Coders[k].PropsOffset);
        if (d > best) best = d;
    }
    return best;
}

/* The largest dictionary among the archive's blocks (what ff7_un7z_on_open logs) */
static UInt64 largest_dict(const CSzArEx *db) {
    UInt64 best = 0;
    for (UInt32 f = 0; f < db->db.NumFolders; f++) {
        UInt64 d = folder_dict(db, f);
        if (d > best) best = d;
    }
    return best;
}

static int mkdirs(const char *path) {   /* path: a directory */
    char buf[4096];
    size_t n = strlen(path);
    if (n >= sizeof buf) return -1;
    memcpy(buf, path, n + 1);
    for (size_t i = 1; i <= n; i++) {
        if (buf[i] == '/' || buf[i] == 0) {
            char c = buf[i];
            buf[i] = 0;
            if (mkdir(buf, 0775) != 0 && errno != EEXIST) return -1;
            buf[i] = c;
        }
    }
    return 0;
}

static int mkparent(const char *file) {
    char buf[4096];
    size_t n = strlen(file);
    if (n >= sizeof buf) return -1;
    memcpy(buf, file, n + 1);
    char *slash = strrchr(buf, '/');
    if (!slash) return 0;
    *slash = 0;
    return mkdirs(buf);
}

static int write_all(int fd, const Byte *p, size_t n) {
    while (n) {
        ssize_t w = write(fd, p, n > (1u << 24) ? (1u << 24) : n);
        if (w <= 0) { if (w < 0 && errno == EINTR) continue; return -1; }
        p += w; n -= (size_t)w;
    }
    return 0;
}

/* Decode folder f as a stream into fd when it is one LZMA or LZMA2 coder; *crc gets the CRC32
 * of the output. SZ_ERROR_UNSUPPORTED: another kind of block (the caller decodes it in memory). */
static SRes stream_folder(const CSzArEx *db, UInt32 f, ILookInStreamPtr look, int fd, UInt64 size, UInt32 *crc) {
    const CSzAr *p = &db->db;
    CSzFolder folder;
    CSzData sd;
    const Byte *data = p->CodersData + p->FoCodersOffsets[f];
    sd.Data = data;
    sd.Size = p->FoCodersOffsets[(size_t)f + 1] - p->FoCodersOffsets[f];
    if (SzGetNextFolderItem(&folder, &sd) != SZ_OK || folder.NumCoders != 1 || folder.NumPackStreams != 1)
        return SZ_ERROR_UNSUPPORTED;
    const CSzCoderInfo *c = &folder.Coders[0];
    int lzma2 = c->MethodID == 0x21;
    if (!lzma2 && c->MethodID != 0x30101) return SZ_ERROR_UNSUPPORTED;
    const Byte *props = data + c->PropsOffset;
    UInt64 dict = coder_dict(c, props);
    if (lzma2 ? c->PropsSize != 1 || props[0] > 40 : c->PropsSize < 5) return SZ_ERROR_UNSUPPORTED;
    if (dict > size) dict = size;
    if (dict < (1u << 20)) dict = 1u << 20;
    size_t dicSize = (size_t)dict;
    UInt32 pi = p->FoStartPackStreamIndex[f];
    UInt64 inSize = p->PackPositions[pi + 1] - p->PackPositions[pi];
    RINOK(LookInStream_SeekTo(look, db->dataPos + p->PackPositions[pi]))

    CLzmaDec lz;
    CLzma2Dec lz2;
    CLzmaDec *dec;
    if (lzma2) {
        Lzma2Dec_CONSTRUCT(&lz2)
        RINOK(Lzma2Dec_AllocateProbs(&lz2, props[0], &g_alloc))
        dec = &lz2.decoder;
    } else {
        LzmaDec_CONSTRUCT(&lz)
        RINOK(LzmaDec_AllocateProbs(&lz, props, c->PropsSize, &g_alloc))
        dec = &lz;
    }
    Byte *dic = (Byte *)malloc(dicSize);
    if (!dic) {
        if (lzma2) Lzma2Dec_FreeProbs(&lz2, &g_alloc); else LzmaDec_FreeProbs(&lz, &g_alloc);
        return SZ_ERROR_MEM;
    }
    dec->dic = dic;
    dec->dicBufSize = dicSize;
    if (lzma2) Lzma2Dec_Init(&lz2); else LzmaDec_Init(&lz);

    SRes res = SZ_OK;
    UInt64 out = 0, synced = 0;
    UInt32 sum = CRC_INIT_VAL;
    for (;;) {
        if (atomic_load(&g_cancel)) { res = SZ_CANCELLED; break; }
        const void *inBuf = NULL;
        size_t lookahead = 1 << 18;
        if (lookahead > inSize) lookahead = (size_t)inSize;
        res = ILookInStream_Look(look, &inBuf, &lookahead);
        if (res != SZ_OK) break;
        size_t start = dec->dicPos;
        SizeT limit = dicSize;
        if (size - out < (UInt64)(dicSize - start)) limit = start + (SizeT)(size - out);
        SizeT inProcessed = (SizeT)lookahead;
        ELzmaStatus status;
        res = lzma2 ? Lzma2Dec_DecodeToDic(&lz2, limit, (const Byte *)inBuf, &inProcessed, LZMA_FINISH_ANY, &status)
                    : LzmaDec_DecodeToDic(&lz, limit, (const Byte *)inBuf, &inProcessed, LZMA_FINISH_ANY, &status);
        inSize -= inProcessed;
        if (res != SZ_OK) break;
        res = ILookInStream_Skip(look, inProcessed);
        if (res != SZ_OK) break;
        size_t made = dec->dicPos - start;
        if (made) {
            if (write_all(fd, dic + start, made) != 0) { res = SZ_ERROR_WRITE; break; }
            sum = CrcUpdate(sum, dic + start, made);
            out += made;
            atomic_fetch_add(&g_done, made);
            if (out - synced >= (256u << 20)) {   /* keep the page cache from piling up (Linux; elsewhere a flush) */
#ifdef POSIX_FADV_DONTNEED
                fdatasync(fd);
                posix_fadvise(fd, 0, (off_t)out, POSIX_FADV_DONTNEED);
#else
                fsync(fd);
#endif
                synced = out;
            }
        }
        if (dec->dicPos == dicSize) dec->dicPos = 0;    /* the dictionary is a ring */
        if (out == size) break;
        if (inProcessed == 0 && made == 0) { res = SZ_ERROR_DATA; break; }
        if (status == LZMA_STATUS_FINISHED_WITH_MARK) { res = SZ_ERROR_DATA; break; }   /* ended early */
    }
    free(dic);
    if (lzma2) Lzma2Dec_FreeProbs(&lz2, &g_alloc); else LzmaDec_FreeProbs(&lz, &g_alloc);
    *crc = CRC_GET_DIGEST(sum);
    if (res == SZ_OK && SzBitWithVals_Check(&p->FolderCRCs, f) && *crc != p->FolderCRCs.Vals[f]) res = SZ_ERROR_CRC;
    return res;
}

/* Copies len bytes at off of the block file fd into the new file path, COPY_BUF at a time (sequential reads, no
 * mapping: M4b-R15); *crc gets their CRC32. */
static SRes copy_out(int fd, UInt64 off, UInt64 len, const char *path, Byte *buf, UInt32 *crc) {
    if (lseek(fd, (off_t)off, SEEK_SET) < 0) return SZ_ERROR_READ;
    if (mkparent(path) != 0) return SZ_ERROR_WRITE;
    ff7_un7z_before_write(path, len);
    int ofd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0664);
    if (ofd < 0) return SZ_ERROR_WRITE;
    UInt32 sum = CRC_INIT_VAL;
    SRes res = SZ_OK;
    while (len) {
        if (atomic_load(&g_cancel)) { res = SZ_CANCELLED; break; }
        ssize_t n = read(fd, buf, len > COPY_BUF ? COPY_BUF : (size_t)len);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) { res = n == 0 ? SZ_ERROR_DATA : SZ_ERROR_READ; break; }
        if (write_all(ofd, buf, (size_t)n) != 0) { res = SZ_ERROR_WRITE; break; }
        sum = CrcUpdate(sum, buf, (size_t)n);
        len -= (UInt64)n;
    }
    if (close(ofd) != 0 && res == SZ_OK) res = SZ_ERROR_WRITE;
    *crc = CRC_GET_DIGEST(sum);
    return res;
}

static void fail_res(char *err, size_t errlen, SRes r) {
    if (r == SZ_CANCELLED) fail(err, errlen, "cancelled", NULL);
    else fail(err, errlen, "cannot unpack", sres_name(r));
}

/* Files first..last-1 of a block (directories skipped) must lie inside its size64 bytes */
static int block_files_fit(const CSzArEx *db, UInt32 first, UInt32 last, UInt64 size64) {
    UInt64 start = db->UnpackPositions[first];
    for (UInt32 i = first; i < last; i++) {
        if (SzArEx_IsDir(db, i)) continue;
        UInt64 off = db->UnpackPositions[i] - start, len = SzArEx_GetFileSize(db, i);
        if (off > size64 || len > size64 - off) return 0;
    }
    return 1;
}

/* Returns 0 and leaves err empty on success; otherwise a message in err. */
int ff7_un7z(const char *archive, const char *outdir, char *err, size_t errlen) {
    err[0] = 0;
    atomic_store(&g_cancel, 0);
    atomic_store(&g_done, 0);
    atomic_store(&g_total, 0);
    /* the CRC table once, whichever thread comes first (0 none, 1 being made, 2 ready); the others wait for it */
    static atomic_int crc_state;
    int expect = 0;
    if (atomic_compare_exchange_strong(&crc_state, &expect, 1)) { CrcGenerateTable(); atomic_store(&crc_state, 2); }
    else while (atomic_load(&crc_state) != 2) { }

    CFileInStream in;
    if (InFile_Open(&in.file, archive) != 0) { fail(err, errlen, "cannot open the download", strerror(errno)); return -1; }
    FileInStream_CreateVTable(&in);
    CLookToRead2 look;
    LookToRead2_CreateVTable(&look, False);
    look.bufSize = 1 << 18;
    look.buf = (Byte *)malloc(look.bufSize);
    look.realStream = &in.vt;
    LookToRead2_INIT(&look);
    Byte *copy = NULL;   /* the split's read buffer, COPY_BUF, made when first needed */

    CSzArEx db;
    SzArEx_Init(&db);
    int rc = -1;
    SRes r = look.buf ? SzArEx_Open(&db, &look.vt, &g_alloc, &g_alloc_temp) : SZ_ERROR_MEM;
    if (r != SZ_OK) { fail(err, errlen, "cannot read the 7z archive", sres_name(r)); goto done; }
    {
        UInt64 total = 0;
        for (UInt32 f = 0; f < db.db.NumFolders; f++) total += SzAr_GetFolderUnpackSize(&db.db, f);
        atomic_store(&g_total, total);
        ff7_un7z_on_open((unsigned)db.db.NumFolders, largest_dict(&db), total);
        if (mkdirs(outdir) != 0) { fail(err, errlen, "cannot create the unpack folder", strerror(errno)); goto done; }
        /* everything unpacks before the archive is deleted: check the room first */
        UInt64 freeb = ff7_un7z_free_space(outdir);   /* 0: unknown, not checked */
        if (freeb != 0 && freeb < total + (64u << 20)) {
            char d[160];
            snprintf(d, sizeof d, "this mod unpacks to %.1f GB, %.1f GB free", total / 1073741824.0, freeb / 1073741824.0);
            fail(err, errlen, "not enough free space", d);
            goto done;
        }
    }

    // directories and empty files (no folder)
    for (UInt32 i = 0; i < db.NumFiles; i++) {
        if (db.FileToFolder[i] != (UInt32)-1) continue;
        char path[4096];
        if (out_path(&db, i, outdir, path, sizeof path, err, errlen) != 0) goto done;
        if (SzArEx_IsDir(&db, i)) { if (mkdirs(path) != 0) { fail(err, errlen, "cannot create folder", strerror(errno)); goto done; } }
        else {
            if (mkparent(path) != 0) { fail(err, errlen, "cannot create folder", strerror(errno)); goto done; }
            int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0664);
            if (fd < 0) { fail(err, errlen, "cannot write", strerror(errno)); goto done; }
            close(fd);
        }
    }

    for (UInt32 f = 0; f < db.db.NumFolders; f++) {
        if (atomic_load(&g_cancel)) { fail_res(err, errlen, SZ_CANCELLED); goto done; }
        UInt64 size64 = SzAr_GetFolderUnpackSize(&db.db, f);
        if (size64 == 0) continue;
        UInt32 first = db.FolderToFile[f], last = db.FolderToFile[f + 1];
        if (!block_files_fit(&db, first, last, size64)) { fail(err, errlen, "cannot unpack", "damaged data"); goto done; }
        UInt64 start = db.UnpackPositions[first];
        UInt32 nfiles = 0, only = first;
        for (UInt32 i = first; i < last; i++) if (!SzArEx_IsDir(&db, i)) { nfiles++; only = i; }
        int one_file = nfiles == 1 && SzArEx_GetFileSize(&db, only) == size64;

        ff7_un7z_on_block((unsigned)f + 1, (unsigned)db.db.NumFolders, folder_dict(&db, f), size64);   /* L8 */
        char tmp[4096];
        snprintf(tmp, sizeof tmp, "%s/.7zblock%u", outdir, (unsigned)f);
        ff7_un7z_before_write(tmp, size64);   /* a one-file block is renamed to that file: a big .iro stays big */
        int fd = open(tmp, O_RDWR | O_CREAT | O_TRUNC, 0664);
        if (fd < 0) { fail(err, errlen, "cannot write", strerror(errno)); goto done; }
        UInt32 folder_crc = 0;
        r = stream_folder(&db, f, &look.vt, fd, size64, &folder_crc);
        if (r == SZ_OK) {
            if (one_file) {
                /* the block is exactly one file (the common .iro mod): its CRC is the block's; it becomes that file */
                close(fd);
                char path[4096];
                if (SzBitWithVals_Check(&db.CRCs, only) && folder_crc != db.CRCs.Vals[only]) {
                    fail(err, errlen, "cannot unpack", "checksum mismatch"); unlink(tmp); goto done;
                }
                if (out_path(&db, only, outdir, path, sizeof path, err, errlen) != 0) { unlink(tmp); goto done; }
                if (mkparent(path) != 0 || rename(tmp, path) != 0) { fail(err, errlen, "cannot write", strerror(errno)); unlink(tmp); goto done; }
                continue;
            }
            /* several files in the block: split them out of the block file by sequential reads */
            if (!copy && !(copy = (Byte *)malloc(COPY_BUF))) { fail_res(err, errlen, SZ_ERROR_MEM); close(fd); unlink(tmp); goto done; }
            for (UInt32 i = first; i < last; i++) {
                if (SzArEx_IsDir(&db, i)) continue;
                char path[4096];
                if (out_path(&db, i, outdir, path, sizeof path, err, errlen) != 0) { close(fd); unlink(tmp); goto done; }
                UInt32 crc = 0;
                r = copy_out(fd, db.UnpackPositions[i] - start, SzArEx_GetFileSize(&db, i), path, copy, &crc);
                if (r == SZ_OK && SzBitWithVals_Check(&db.CRCs, i) && crc != db.CRCs.Vals[i]) r = SZ_ERROR_CRC;
                if (r != SZ_OK) { fail_res(err, errlen, r); close(fd); unlink(tmp); goto done; }
            }
            close(fd);
            unlink(tmp);
            continue;
        }
        close(fd);
        unlink(tmp);
        if (r != SZ_ERROR_UNSUPPORTED) { fail_res(err, errlen, r); goto done; }

        /* A block that cannot be streamed (BCJ2, a filter): decoded into the heap, up to the cap (M4b-R15) */
        if (size64 > (UInt64)atomic_load(&g_heap_max)) {
            snprintf(err, errlen, "this archive uses a filter the Switch cannot unpack (%llu MB in one block)",
                     (unsigned long long)((size64 + (1u << 20) - 1) >> 20));
            goto done;
        }
        size_t size = (size_t)size64;
        Byte *buf = (Byte *)malloc(size);
        if (!buf) { fail_res(err, errlen, SZ_ERROR_MEM); goto done; }
        r = SzAr_DecodeFolder(&db.db, f, &look.vt, db.dataPos, buf, size, &g_alloc);
        if (r == SZ_OK && atomic_load(&g_cancel)) r = SZ_CANCELLED;
        if (r != SZ_OK) { fail_res(err, errlen, r); free(buf); goto done; }
        atomic_fetch_add(&g_done, size64);
        for (UInt32 i = first; i < last; i++) {
            if (SzArEx_IsDir(&db, i)) continue;
            UInt64 off = db.UnpackPositions[i] - start, len = SzArEx_GetFileSize(&db, i);
            char path[4096];
            if (SzBitWithVals_Check(&db.CRCs, i) && CrcCalc(buf + off, (size_t)len) != db.CRCs.Vals[i]) {
                fail(err, errlen, "cannot unpack", "checksum mismatch"); free(buf); goto done;
            }
            if (out_path(&db, i, outdir, path, sizeof path, err, errlen) != 0) { free(buf); goto done; }
            int ofd = mkparent(path) == 0 ? open(path, O_WRONLY | O_CREAT | O_TRUNC, 0664) : -1;
            int ok = ofd >= 0 && write_all(ofd, buf + off, (size_t)len) == 0;
            if (ofd >= 0 && close(ofd) != 0) ok = 0;
            if (!ok) { fail(err, errlen, "cannot write", strerror(errno)); free(buf); goto done; }
        }
        free(buf);
    }
    rc = 0;

done:
    free(copy);
    SzArEx_Free(&db, &g_alloc);
    free(look.buf);
    File_Close(&in.file);
    return rc;
}
