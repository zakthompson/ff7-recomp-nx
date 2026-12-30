// src/launcher/un7z.c: moved from src/android/ (Android removal, M4a Task 7) for the Switch launcher, and ported to
// Horizon in M4b (M4b-R15): Horizon cannot map files, so nothing here maps one.
//
// un7z.c: unpack a .7z mod download for the launcher (ModDownloader.java), with the LZMA SDK's 7z
// reader (7-Zip 24.09 C sources, public domain; tools/fetch_deps.sh).
//
// Why native: Java's 7z decoder (commons-compress + xz) holds the LZMA window in one Java array
// at the size the packer chose, 256 MB for 7-Zip's Ultra preset (ChaOS), which is the whole
// default Java heap. The app cannot ask for the large heap either: it moves ART's heap over the
// game's fixed guest arena (0x33000000, src/host/ff7_boot.c).
//
// Every solid block ("folder") is decoded as a stream and written straight into its files, in
// pieces of at most 1 MB (0.3.1): memory stays at the block's dictionaries (64-256 MB for most mods)
// whatever the size of the mod, nothing is written twice, and ff7_un7z_cancel() stops it between
// two pieces. A block is a small graph of coders (stored, LZMA, LZMA2, the branch filters, Delta,
// BCJ2): each becomes a Stage that is asked for its next piece and asks the ones before it.
//
// Free space comes from the weak hook ff7_un7z_free_space, free memory from ff7_un7z_free_memory:
// both are held against what the archive needs before anything is written. The archive's sizes go to
// ff7_un7z_on_open and ff7_un7z_on_block; ff7_un7z_before_write runs before a file is created (a big
// file on the Switch past FAT32's 4 GB); the launcher core defines them (un7z.h).

#include "un7z.h"

#include "7z.h"
#include "7zAlloc.h"
#include "7zCrc.h"
#include "7zFile.h"
#include "Bcj2.h"
#include "Bra.h"
#include "Delta.h"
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
static _Atomic size_t g_heap_max;
void ff7_un7z_cancel(void) { atomic_store(&g_cancel, 1); }
void ff7_un7z_progress(unsigned long long *done, unsigned long long *total) { *done = atomic_load(&g_done); *total = atomic_load(&g_total); }
void ff7_un7z_set_heap_max(size_t bytes) { atomic_store(&g_heap_max, bytes); }
#define SZ_CANCELLED 1000
#define PIECE (1u << 20)      /* the most one stage hands on at a time */
#define PACK_BUF (1u << 18)   /* the archive is read 256 KB at a time */
#define MARGIN (64u << 20)    /* of free space, and of free memory, left alone */
#define CLUSTER (32u << 10)   /* a file takes whole clusters of the card: 32 KB on most, up to 128 KB on exFAT (then a mod of very many small
                               * files can still run out of room on the way, which is an error like any other) */
static const ISzAlloc g_alloc_temp = { SzAllocTemp, SzFreeTemp };

/* The weak defaults (un7z.h): free space unknown (the check is skipped), nothing logged */
__attribute__((weak)) unsigned long long ff7_un7z_free_space(const char *dir) { (void)dir; return 0; }
__attribute__((weak)) unsigned long long ff7_un7z_free_memory(void) { return 0; }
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
    if (!db->FileNameOffsets) { fail(err, errlen, "cannot unpack", "the archive has no file names"); return -1; }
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

/* Block f's coders; *props: what their PropsOffset counts from */
static SRes folder_of(const CSzArEx *db, UInt32 f, CSzFolder *folder, const Byte **props) {
    const CSzAr *p = &db->db;
    CSzData sd;
    *props = sd.Data = p->CodersData + p->FoCodersOffsets[f];
    sd.Size = p->FoCodersOffsets[(size_t)f + 1] - p->FoCodersOffsets[f];
    return SzGetNextFolderItem(folder, &sd);
}

static UInt64 coder_unpack_size(const CSzArEx *db, UInt32 f, UInt32 coder) {
    return db->db.CoderUnpackSizes[db->db.FoToCoderUnpackSizes[f] + coder];
}

/* The window a coder's dictionary is given: never more than it unpacks to, at least 1 MB */
static UInt64 window(UInt64 dict, UInt64 size) {
    if (dict > size) dict = size;
    return dict < PIECE ? PIECE : dict;
}

/* Block f's LZMA/LZMA2 dictionary (the largest among its coders; 0 when it has none): what ff7_un7z_on_block logs.
 * *memory: the windows all its coders hold at once */
static UInt64 folder_dict(const CSzArEx *db, UInt32 f, UInt64 *memory) {
    CSzFolder folder;
    const Byte *props;
    *memory = 0;
    if (folder_of(db, f, &folder, &props) != SZ_OK) return 0;
    UInt64 best = 0;
    for (UInt32 k = 0; k < folder.NumCoders; k++) {
        UInt64 d = coder_dict(&folder.Coders[k], props + folder.Coders[k].PropsOffset);
        if (d) *memory += window(d, coder_unpack_size(db, f, k));
        if (d > best) best = d;
    }
    return best;
}

/* The largest dictionary among the archive's blocks (what ff7_un7z_on_open logs); *memory: the most a block needs */
static UInt64 largest_dict(const CSzArEx *db, UInt64 *memory) {
    UInt64 best = 0;
    *memory = 0;
    for (UInt32 f = 0; f < db->db.NumFolders; f++) {
        UInt64 m, d = folder_dict(db, f, &m);
        if (d > best) best = d;
        if (m > *memory) *memory = m;
    }
    return best;
}

/* What the unpacked files take on the card */
static UInt64 room_needed(const CSzArEx *db) {
    UInt64 need = MARGIN;
    for (UInt32 i = 0; i < db->NumFiles; i++) {
        const UInt64 size = SzArEx_IsDir(db, i) ? 0 : SzArEx_GetFileSize(db, i);
        if (size >= (UInt64)1 << 48 || need >= (UInt64)1 << 48) return (UInt64)1 << 48;   /* no card has that: a damaged size */
        need += (size + CLUSTER - 1) / CLUSTER * CLUSTER;
    }
    return need;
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

/* ---- a block's stages ----
 * pull() gives a stage's next piece: *n bytes at *p, good until the stage is pulled again; *n 0 at its end. The bytes
 * belong to the stage (LZMA's are its dictionary): whoever changes them works on a copy. */
typedef struct Stage Stage;
struct Stage {
    SRes (*next)(Stage *s, const Byte **p, size_t *n);
    void (*close)(Stage *s);   /* what the stage holds besides itself, buf and its inputs; may be NULL */
    Stage *in[BCJ2_NUM_STREAMS];
    Byte *buf;
    UInt64 left;               /* bytes still to give */
};

static SRes pull(Stage *s, const Byte **p, size_t *n) {
    *n = 0;
    if (atomic_load(&g_cancel)) return SZ_CANCELLED;
    return s->next(s, p, n);
}

static void stage_free(Stage *s) {
    if (!s) return;
    for (int i = 0; i < BCJ2_NUM_STREAMS; i++) stage_free(s->in[i]);
    if (s->close) s->close(s);
    free(s->buf);
    free(s);
}

/* The archive's file, read by up to four pack streams in turn (BCJ2): at is where it stands */
typedef struct { CSzFile *file; UInt64 at; } Source;

typedef struct { Stage s; Source *src; UInt64 pos; } PackStage;   /* a pack stream's bytes; also a stored block */
static SRes pack_next(Stage *s, const Byte **p, size_t *n) {
    PackStage *k = (PackStage *)s;
    size_t want = s->left < PACK_BUF ? (size_t)s->left : PACK_BUF;
    if (!want) return SZ_OK;
    if (k->src->at != k->pos) {
        Int64 to = (Int64)k->pos;
        if (File_Seek(k->src->file, &to, SZ_SEEK_SET) != 0) return SZ_ERROR_READ;
    }
    size_t got = want;
    k->src->at = (UInt64)-1;   /* unknown until the read is known to be good */
    if (File_Read(k->src->file, s->buf, &got) != 0) return SZ_ERROR_READ;
    if (got != want) return SZ_ERROR_INPUT_EOF;
    k->src->at = k->pos += got;
    s->left -= got;
    *p = s->buf; *n = got;
    return SZ_OK;
}

typedef struct {
    Stage s;               /* buf: the dictionary, a ring */
    int lzma2, ended;
    CLzmaDec lz;
    CLzma2Dec lz2;
    const Byte *p;         /* input not taken yet */
    size_t n;
} LzmaStage;
static void lzma_close(Stage *s) {
    LzmaStage *z = (LzmaStage *)s;
    if (z->lzma2) Lzma2Dec_FreeProbs(&z->lz2, &g_alloc); else LzmaDec_FreeProbs(&z->lz, &g_alloc);
}
static SRes lzma_next(Stage *s, const Byte **p, size_t *n) {
    LzmaStage *z = (LzmaStage *)s;
    CLzmaDec *dec = z->lzma2 ? &z->lz2.decoder : &z->lz;
    while (s->left) {
        if (z->ended) return SZ_ERROR_DATA;   /* its end mark came early */
        if (!z->n) RINOK(pull(s->in[0], &z->p, &z->n))
        if (dec->dicPos == dec->dicBufSize) dec->dicPos = 0;
        SizeT start = dec->dicPos, room = dec->dicBufSize - start, took = z->n;
        if (room > PIECE) room = PIECE;
        if (room > s->left) room = (SizeT)s->left;
        ELzmaStatus status;
        SRes r = z->lzma2 ? Lzma2Dec_DecodeToDic(&z->lz2, start + room, z->p, &took, LZMA_FINISH_ANY, &status)
                          : LzmaDec_DecodeToDic(&z->lz, start + room, z->p, &took, LZMA_FINISH_ANY, &status);
        if (r != SZ_OK) return r;
        z->p += took; z->n -= took;
        if (status == LZMA_STATUS_FINISHED_WITH_MARK) z->ended = 1;
        size_t made = dec->dicPos - start;
        if (made) { s->left -= made; *p = s->buf + start; *n = made; return SZ_OK; }
        if (!took) return SZ_ERROR_DATA;      /* the packed bytes ran out */
    }
    return SZ_OK;
}

typedef struct {
    Stage s;               /* buf: PIECE bytes, converted in place */
    UInt32 method, pc, x86;
    unsigned delta;
    Byte state[DELTA_STATE_SIZE];
    const Byte *p;         /* input not taken yet */
    size_t n;
    size_t at, have;       /* buf: at..have was read but not converted: an instruction may go on in the next piece */
} FilterStage;
static SRes filter_next(Stage *s, const Byte **p, size_t *n) {
    FilterStage *t = (FilterStage *)s;
    memmove(s->buf, s->buf + t->at, t->have - t->at);
    t->have -= t->at;
    t->at = 0;
    int end = 0;
    while (t->have < PIECE && !end) {
        if (!t->n) RINOK(pull(s->in[0], &t->p, &t->n))
        size_t k = PIECE - t->have;
        if (k > t->n) k = t->n;
        if (!k) { end = 1; break; }
        memcpy(s->buf + t->have, t->p, k);
        t->have += k; t->p += k; t->n -= k;
    }
    if (!t->have) return SZ_OK;
    Byte *to = s->buf;
    switch (t->method) {
    case 3: Delta_Decode(t->state, t->delta, s->buf, t->have); to += t->have; break;
    case 0xA: to = Z7_BRANCH_CONV_DEC(ARM64)(s->buf, t->have, t->pc); break;
    case 0xB: to = Z7_BRANCH_CONV_DEC(RISCV)(s->buf, t->have, t->pc); break;
    case 0x3030103: to = Z7_BRANCH_CONV_ST_DEC(X86)(s->buf, t->have, t->pc, &t->x86); break;
    case 0x3030205: to = Z7_BRANCH_CONV_DEC(PPC)(s->buf, t->have, t->pc); break;
    case 0x3030401: to = Z7_BRANCH_CONV_DEC(IA64)(s->buf, t->have, t->pc); break;
    case 0x3030501: to = Z7_BRANCH_CONV_DEC(ARM)(s->buf, t->have, t->pc); break;
    case 0x3030701: to = Z7_BRANCH_CONV_DEC(ARMT)(s->buf, t->have, t->pc); break;
    case 0x3030805: to = Z7_BRANCH_CONV_DEC(SPARC)(s->buf, t->have, t->pc); break;
    }
    t->at = (size_t)(to - s->buf);
    t->pc += (UInt32)t->at;
    if (end) t->at = t->have;      /* the last bytes, too few for an instruction, stay as they are */
    if (!t->at) return SZ_ERROR_DATA;
    *p = s->buf; *n = t->at;
    return SZ_OK;
}

#define ADDR_BUF (1u << 16)
typedef struct {
    Stage s;               /* buf: PIECE bytes of output, then ADDR_BUF for the call targets and for the jump targets */
    CBcj2Dec dec;
    const Byte *p[2];      /* input not taken yet, of the call and the jump stream */
    size_t n[2];
} Bcj2Stage;
/* More input for stream i. The decoder wants whole, aligned targets (4 bytes) of the call and jump streams, wherever
 * their pieces end: those two go through a buffer */
static SRes bcj2_fill(Bcj2Stage *b, unsigned i) {
    size_t have = 0;
    const Byte *p = NULL;
    if (!BCJ2_IS_32BIT_STREAM(i)) RINOK(pull(b->s.in[i], &p, &have))
    else {
        const unsigned k = i - BCJ2_STREAM_CALL;
        Byte *to = b->s.buf + PIECE + k * ADDR_BUF;
        while (have < ADDR_BUF) {
            if (!b->n[k]) RINOK(pull(b->s.in[i], &b->p[k], &b->n[k]))
            size_t m = ADDR_BUF - have;
            if (m > b->n[k]) m = b->n[k];
            if (!m) break;
            memcpy(to + have, b->p[k], m);
            have += m; b->p[k] += m; b->n[k] -= m;
        }
        if (have & 3) return SZ_ERROR_DATA;
        p = to;
    }
    if (!have) return SZ_ERROR_DATA;   /* asked for and not there */
    b->dec.bufs[i] = p;
    b->dec.lims[i] = p + have;
    return SZ_OK;
}
static SRes bcj2_next(Stage *s, const Byte **p, size_t *n) {
    Bcj2Stage *b = (Bcj2Stage *)s;
    const size_t want = s->left < PIECE ? (size_t)s->left : PIECE;
    if (!want) return SZ_OK;
    b->dec.dest = s->buf;
    b->dec.destLim = s->buf + want;
    for (;;) {
        RINOK(Bcj2Dec_Decode(&b->dec))
        if (b->dec.dest == b->dec.destLim) break;
        if (b->dec.state >= BCJ2_NUM_STREAMS) return SZ_ERROR_DATA;
        RINOK(bcj2_fill(b, b->dec.state))
    }
    s->left -= want;
    *p = s->buf; *n = want;
    return SZ_OK;
}

typedef struct {
    const CSzArEx *db;
    UInt32 f;
    CSzFolder folder;
    const Byte *props;
    Source *src;
    unsigned used;         /* coders that have their stage: each feeds one other */
} Plan;

static Stage *stage_new(size_t size, size_t buf, SRes *res) {
    Stage *s = (Stage *)calloc(1, size);
    if (s && buf && !(s->buf = (Byte *)malloc(buf))) { free(s); s = NULL; }
    if (!s) *res = SZ_ERROR_MEM;
    return s;
}

/* The stage of coder c with the ones that feed it; NULL with *res set */
static Stage *build(Plan *q, UInt32 c, SRes *res) {
    const CSzFolder *fo = &q->folder;
    const CSzAr *ar = &q->db->db;
    if (c >= fo->NumCoders || (q->used & (1u << c))) { *res = SZ_ERROR_UNSUPPORTED; return NULL; }
    q->used |= 1u << c;
    const CSzCoderInfo *co = &fo->Coders[c];
    const Byte *props = q->props + co->PropsOffset;
    const UInt64 size = coder_unpack_size(q->db, q->f, c);
    UInt32 first_in = 0;
    for (UInt32 k = 0; k < c; k++) first_in += fo->Coders[k].NumStreams;

    /* the coder itself */
    Stage *s = NULL;
    unsigned inputs = 1;
    int stored = 0;
    *res = SZ_ERROR_UNSUPPORTED;
    switch (co->MethodID) {
    case 0:
        stored = 1;
        break;
    case 0x21:
    case 0x30101: {
        const int lzma2 = co->MethodID == 0x21;
        if (lzma2 ? co->PropsSize != 1 || props[0] > 40 : co->PropsSize < 5) return NULL;
        const UInt64 dict = window(coder_dict(co, props), size);
        if ((UInt64)(size_t)dict != dict) { *res = SZ_ERROR_MEM; return NULL; }
        if (!(s = stage_new(sizeof(LzmaStage), (size_t)dict, res))) return NULL;
        LzmaStage *z = (LzmaStage *)s;
        z->lzma2 = lzma2;
        LzmaDec_CONSTRUCT(&z->lz)
        Lzma2Dec_CONSTRUCT(&z->lz2)
        s->next = lzma_next;
        s->close = lzma_close;
        SRes r = lzma2 ? Lzma2Dec_AllocateProbs(&z->lz2, props[0], &g_alloc) : LzmaDec_AllocateProbs(&z->lz, props, co->PropsSize, &g_alloc);
        if (r != SZ_OK) { stage_free(s); *res = r; return NULL; }
        CLzmaDec *dec = lzma2 ? &z->lz2.decoder : &z->lz;
        dec->dic = s->buf;
        dec->dicBufSize = (SizeT)dict;
        if (lzma2) Lzma2Dec_Init(&z->lz2); else LzmaDec_Init(&z->lz);
        break;
    }
    case 0x303011B:
        if (!(s = stage_new(sizeof(Bcj2Stage), PIECE + 2 * ADDR_BUF, res))) return NULL;
        s->next = bcj2_next;
        Bcj2Dec_Init(&((Bcj2Stage *)s)->dec);
        inputs = BCJ2_NUM_STREAMS;
        break;
    case 3: case 0xA: case 0xB: case 0x3030103: case 0x3030205: case 0x3030401: case 0x3030501: case 0x3030701: case 0x3030805: {
        UInt32 pc = 0;
        if (co->MethodID == 3) { if (co->PropsSize != 1) return NULL; }
        else if (co->PropsSize == 4 && (co->MethodID == 0xA || co->MethodID == 0xB)) {
            pc = props[0] | (UInt32)props[1] << 8 | (UInt32)props[2] << 16 | (UInt32)props[3] << 24;
            if (pc & (co->MethodID == 0xA ? 3 : 1)) return NULL;
        } else if (co->PropsSize != 0) return NULL;
        if (!(s = stage_new(sizeof(FilterStage), PIECE, res))) return NULL;
        FilterStage *t = (FilterStage *)s;
        s->next = filter_next;
        t->method = co->MethodID;
        t->pc = pc;
        t->x86 = Z7_BRANCH_CONV_ST_X86_STATE_INIT_VAL;
        if (co->MethodID == 3) { t->delta = props[0] + 1u; Delta_Init(t->state); }
        break;
    }
    default:
        return NULL;
    }
    if (s) s->left = size;

    /* what feeds it: another coder (a bond) or a pack stream of the archive */
    if (co->NumStreams != inputs) goto unsupported;
    for (unsigned i = 0; i < inputs; i++) {
        const UInt32 in = first_in + i;
        Stage *from = NULL;
        for (UInt32 b = 0; b < fo->NumBonds && !from; b++)
            if (fo->Bonds[b].InIndex == in && !(from = build(q, fo->Bonds[b].OutIndex, res))) { stage_free(s); return NULL; }
        for (UInt32 k = 0; k < fo->NumPackStreams && !from; k++) {
            if (fo->PackStreams[k] != in) continue;
            const UInt64 *pos = ar->PackPositions + ar->FoStartPackStreamIndex[q->f] + k;
            if (!(from = stage_new(sizeof(PackStage), PACK_BUF, res))) { stage_free(s); return NULL; }
            from->next = pack_next;
            from->left = pos[1] - pos[0];
            ((PackStage *)from)->src = q->src;
            ((PackStage *)from)->pos = q->db->dataPos + pos[0];
        }
        if (!from) goto unsupported;
        if (stored) {      /* its bytes are the ones that feed it */
            if (from->left != size) { stage_free(from); *res = SZ_ERROR_DATA; return NULL; }
            s = from;
        } else s->in[i] = from;
    }
    *res = SZ_OK;
    return s;
unsupported:
    stage_free(s);
    *res = SZ_ERROR_UNSUPPORTED;
    return NULL;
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

/* The files of block f, written one after the other as its bytes come */
typedef struct {
    const CSzArEx *db;
    const char *outdir;
    UInt32 f, i, last;     /* i: the next of the block's files to look at */
    int fd;                /* the file being written, -1 none */
    UInt32 file, crc;      /* its number, and its CRC so far */
    UInt64 left, unsynced; /* bytes it still gets; bytes written since the last flush */
    char path[4096];
} Out;

/* Opens the block's next file; 1 when there is none left, -1 with err set */
static int out_open(Out *o, char *err, size_t errlen) {
    while (o->i < o->last && (o->db->FileToFolder[o->i] != o->f || SzArEx_IsDir(o->db, o->i))) o->i++;
    if (o->i >= o->last) return 1;
    if (atomic_load(&g_cancel)) { fail_res(err, errlen, SZ_CANCELLED); return -1; }   /* a piece can hold a thousand small files */
    o->file = o->i++;
    if (out_path(o->db, o->file, o->outdir, o->path, sizeof o->path, err, errlen) != 0) return -1;
    o->left = SzArEx_GetFileSize(o->db, o->file);
    o->crc = CRC_INIT_VAL;
    o->unsynced = 0;
    if (mkparent(o->path) == 0) {
        ff7_un7z_before_write(o->path, o->left);
        o->fd = open(o->path, O_WRONLY | O_CREAT | O_TRUNC, 0664);
    }
    if (o->fd < 0) { fail(err, errlen, "cannot write", strerror(errno)); return -1; }
    return 0;
}

/* Closes the file that got its last byte */
static int out_close(Out *o, char *err, size_t errlen) {
    const int fd = o->fd;
    o->fd = -1;
    if (close(fd) != 0) { fail_res(err, errlen, SZ_ERROR_WRITE); unlink(o->path); return -1; }
    if (SzBitWithVals_Check(&o->db->CRCs, o->file) && CRC_GET_DIGEST(o->crc) != o->db->CRCs.Vals[o->file]) {
        fail_res(err, errlen, SZ_ERROR_CRC);
        unlink(o->path);
        return -1;
    }
    return 0;
}

/* The block's next n bytes; n 0: there are no more (only empty files can follow) */
static int out_put(Out *o, const Byte *p, size_t n, char *err, size_t errlen) {
    for (;;) {
        if (o->fd < 0) {
            const int r = out_open(o, err, errlen);
            if (r != 0) return r < 0 ? -1 : 0;   /* bytes after the last file belong to none */
        }
        const size_t k = n < o->left ? n : (size_t)o->left;
        if (k) {
            if (write_all(o->fd, p, k) != 0) { fail_res(err, errlen, SZ_ERROR_WRITE); return -1; }
            o->crc = CrcUpdate(o->crc, p, k);
            p += k; n -= k; o->left -= k; o->unsynced += k;
            if (o->unsynced >= (256u << 20)) {   /* keep the page cache from piling up (Linux; elsewhere a flush) */
#ifdef POSIX_FADV_DONTNEED
                fdatasync(o->fd);
                posix_fadvise(o->fd, 0, 0, POSIX_FADV_DONTNEED);
#else
                fsync(o->fd);
#endif
                o->unsynced = 0;
            }
        }
        if (o->left) return 0;
        if (out_close(o, err, errlen) != 0) return -1;
    }
}

/* Unpacks block f into its files. 0, or -1 with err set (the file under way is deleted) */
static int unpack_block(const CSzArEx *db, UInt32 f, Source *src, const char *outdir, char *err, size_t errlen) {
    const UInt64 size = SzAr_GetFolderUnpackSize(&db->db, f);
    Out o = { db, outdir, f, db->FolderToFile[f], db->FolderToFile[(size_t)f + 1], -1, 0, 0, 0, 0, "" };
    if (!block_files_fit(db, o.i, o.last, size)) { fail_res(err, errlen, SZ_ERROR_DATA); return -1; }

    Plan q = { .db = db, .f = f, .src = src };
    SRes r = folder_of(db, f, &q.folder, &q.props);
    Stage *s = NULL;
    if (r == SZ_OK && size) s = build(&q, q.folder.UnpackStream, &r);
    if (r != SZ_OK) { fail_res(err, errlen, r); return -1; }

    /* the block's own CRC, unless it is the CRC of its only file */
    const int check = SzBitWithVals_Check(&db->db.FolderCRCs, f) &&
        !(o.last - o.i == 1 && SzArEx_GetFileSize(db, o.i) == size && SzBitWithVals_Check(&db->CRCs, o.i) &&
          db->CRCs.Vals[o.i] == db->db.FolderCRCs.Vals[f]);
    UInt32 crc = CRC_INIT_VAL;
    UInt64 out = 0;
    int bad = 0;
    while (out < size) {
        const Byte *p = NULL;
        size_t n = 0;
        r = pull(s, &p, &n);
        if (r == SZ_OK && (!n || n > size - out)) r = SZ_ERROR_DATA;
        if (r != SZ_OK) break;
        if ((bad = out_put(&o, p, n, err, errlen)) != 0) break;
        if (check) crc = CrcUpdate(crc, p, n);
        out += n;
        atomic_fetch_add(&g_done, n);
    }
    stage_free(s);
    if (!bad && r == SZ_OK && check && CRC_GET_DIGEST(crc) != db->db.FolderCRCs.Vals[f]) r = SZ_ERROR_CRC;
    if (!bad && r != SZ_OK) { fail_res(err, errlen, r); bad = 1; }
    if (!bad) bad = out_put(&o, NULL, 0, err, errlen);
    if (o.fd >= 0) { close(o.fd); unlink(o.path); }
    return bad ? -1 : 0;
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

    CSzArEx db;
    SzArEx_Init(&db);
    int rc = -1;
    SRes r = look.buf ? SzArEx_Open(&db, &look.vt, &g_alloc, &g_alloc_temp) : SZ_ERROR_MEM;
    if (r != SZ_OK) { fail(err, errlen, "cannot read the 7z archive", sres_name(r)); goto done; }
    if (db.db.NumFolders && !db.FolderToFile) { fail(err, errlen, "cannot unpack", "the archive has no files"); goto done; }
    {
        UInt64 total = 0, memory;
        for (UInt32 f = 0; f < db.db.NumFolders; f++) total += SzAr_GetFolderUnpackSize(&db.db, f);
        atomic_store(&g_total, total);
        ff7_un7z_on_open((unsigned)db.db.NumFolders, largest_dict(&db, &memory), total);
        if (mkdirs(outdir) != 0) { fail(err, errlen, "cannot create the unpack folder", strerror(errno)); goto done; }
        /* everything unpacks before the archive is deleted: check the room first, and the memory (0: unknown, not checked) */
        const UInt64 freeb = ff7_un7z_free_space(outdir), need = room_needed(&db);
        char d[160];
        if (freeb != 0 && freeb < need) {
            snprintf(d, sizeof d, "unpacking this mod needs %.1f GB, %.1f GB free", need / 1073741824.0, freeb / 1073741824.0);
            fail(err, errlen, "not enough free space", d);
            goto done;
        }
        UInt64 most = atomic_load(&g_heap_max);
        if (!most) { const UInt64 m = ff7_un7z_free_memory(); most = !m ? (UInt64)-1 : m > MARGIN ? m - MARGIN : 1; }
        if (memory > most) {
            snprintf(d, sizeof d, "unpacking this mod needs %llu MB, %llu MB free", (unsigned long long)((memory + (1u << 20) - 1) >> 20), (unsigned long long)(most >> 20));
            fail(err, errlen, "not enough memory", d);
            goto done;
        }
    }

    // directories and empty files (no folder)
    for (UInt32 i = 0; i < db.NumFiles; i++) {
        if (db.FileToFolder[i] != (UInt32)-1) continue;
        if (atomic_load(&g_cancel)) { fail_res(err, errlen, SZ_CANCELLED); goto done; }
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

    Source src = { &in.file, (UInt64)-1 };
    for (UInt32 f = 0; f < db.db.NumFolders; f++) {
        UInt64 memory;
        const UInt64 dict = folder_dict(&db, f, &memory);
        if (atomic_load(&g_cancel)) { fail_res(err, errlen, SZ_CANCELLED); goto done; }
        ff7_un7z_on_block((unsigned)f + 1, (unsigned)db.db.NumFolders, dict, SzAr_GetFolderUnpackSize(&db.db, f));   /* L8 */
        if (unpack_block(&db, f, &src, outdir, err, errlen) != 0) goto done;
    }
    rc = 0;

done:
    SzArEx_Free(&db, &g_alloc);
    free(look.buf);
    File_Close(&in.file);
    return rc;
}
