/* nx_gl_bocache.h - the rules of the OpenGL driver's buffer pool (FF7_GL_BOCACHE, Switch 1; S1c Task 32).
 *
 * switch-mesa makes a buffer for every texture level it uploads and destroys it after the copy; each costs 7 calls to the nv
 * service and 2 to the kernel. src/nx/libdrm_nouveau/source/nouveau.c (our copy of the one file of libdrm_nouveau that
 * makes buffers) puts a deleted buffer into this pool and hands it out again. No nv call and no lock here: nouveau.c makes the
 * calls and holds the pool's lock around each function below. tests/nx/test_gl_bocache.c runs both on the host.
 *
 * WHICH BUFFERS (nx_boc_class). Only the two kinds a texture's creation makes, told by their exact flags:
 *   - STAGING: no layout, flags GART|MAP. The CPU writes the pixels, the GPU copies them (or the other way round, for a
 *     read). Being mapped is what they are for;
 *   - TEXTURE: the storage of an uncompressed-kind texture (NvKind_Generic_16BX2). Not one the CPU maps.
 * Everything else is made and destroyed as the library does: the command buffers, the driver's own and vertex buffers, the
 * window's surfaces (their flags differ, and they are exported), and textures in one of the GPU's compressible kinds (depth,
 * 64 and 128 bits a pixel or block, so BC1 to BC7). Those keep a state per tile that only the kernel resets, when it maps
 * the buffer: clearing them with the CPU would not give the zeros that a new one shows.
 *
 * WHEN A BUFFER MAY GO OUT AGAIN. A submission's fence is a number that grows by one with each (NvFence.value). A buffer last
 * used by submission N goes out only when N + 1 has passed, one later than the copy needs: the GPU's level 2 cache is written
 * back and emptied at the head of the submission after (libdrm_nouveau's pushbuf.c, generate_flush_cmdlist), and what the
 * GPU left in it must not land on what the CPU has written since. The library is spared that question because it unmaps.
 *   - Numbers are compared by their distance, so a wrap at 2^32 does not matter.
 *   - What has passed is read off the channel's counter (nouveau.c ff7_read_counter), and nothing else says it. A reading past
 *     the last submission is not believed.
 *   - While the submission that must pass has not been sent, the counter is not asked.
 *   - A buffer without a number: the GPU never used it, or the submission that did was refused, and the channel may send
 *     those commands with its next one. It waits as if the next submission used it.
 *   - One channel only: NvFence.id names the channel's counter. If a second one is ever seen, a buffer may have been used by
 *     both and carry the number of one, so the pool is emptied and stays off.
 *
 * HOW MUCH. 16 MB of staging buffers and 32 MB of textures, and 256 of each: every buffer is also a handle and a mapping in
 * the nv service, whose own limits are not known, and the game holds about a thousand. Over a cap the class's oldest go. The buffers lie in the heap the
 * game and the mods use: with less than NX_BOC_RESERVE free the pool is emptied and takes nothing, until NX_BOC_BACK is
 * free. The reserve is above ff7_world_keep.h's 512 MB, so the pool gives way first. */
#ifndef NX_GL_BOCACHE_H
#define NX_GL_BOCACHE_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

/* FF7_GL_BOCACHE: 1 the pool, 0 the library's own ways. Set once by nx_perf_bocache_setup (nx_perf_sys.c), before the game
 * thread starts; read when the driver opens its device. */
extern int nx_gl_bocache;

enum { NX_BOC_NONE, NX_BOC_STAGING, NX_BOC_TEXTURE, NX_BOC_CLASSES };

#define NX_BOC_CAP_STAGING (16ull << 20)
#define NX_BOC_CAP_TEXTURE (32ull << 20)
#define NX_BOC_CAP_COUNT   256u
#define NX_BOC_RESERVE     (640ull << 20)
#define NX_BOC_BACK        (704ull << 20)
#define NX_BOC_LOOK_SUBMITS 64u            /* the free heap is looked at again after so many submissions ... */
#define NX_BOC_LOOK_BYTES  (16ull << 20)   /* ... or so many bytes of new buffers */
#define NX_BOC_BUCKETS 64

typedef struct nx_boc_key { uint64_t size; uint32_t align, flags, kind; } nx_boc_key;

typedef struct nx_boc_node {
    struct nx_boc_node *next, *prev;       /* its class, the longest in the pool first; next alone chains what is to be freed */
    struct nx_boc_node *bnext, *bprev;     /* its bucket, in the same order */
    nx_boc_key key;
    uint32_t ready;                        /* the submission that must have passed */
    uint8_t cls, pooled;
} nx_boc_node;

typedef struct nx_boc_list { nx_boc_node *first, *last; } nx_boc_list;

typedef struct nx_boc {
    int on;                                /* 0: takes nothing (the knob, a second channel, the device is closing) */
    int is_short;                          /* the heap is: takes nothing for now */
    int look;                              /* the heap is to be looked at */
    int has_channel, has_passed;
    uint32_t channel, submitted, passed;   /* the channel's counter; the last submission seen; the last known to have passed */
    uint32_t submits;                      /* since the last look */
    uint64_t made;                         /* bytes of new buffers since then */
    nx_boc_list cls[NX_BOC_CLASSES], bucket[NX_BOC_BUCKETS];
    uint64_t bytes[NX_BOC_CLASSES];
    uint32_t count[NX_BOC_CLASSES];
    uint32_t said;                         /* lines already logged, a bit each (nouveau.c) */
    uint32_t hits, misses, evicted, given_way;   /* of the run; misses: of the two classes only */
} nx_boc;

/* The class of a buffer asked for with these (align: as asked; has_config: a layout was given, kind: its kind). */
int nx_boc_class(uint32_t flags, uint32_t align, int has_config, uint32_t kind);

/* A submission of channel's was seen on a buffer. 1: a second channel: the pool is off now, and the caller empties it. */
int nx_boc_submitted(nx_boc *p, uint32_t channel, uint32_t value);
/* The channel's counter reads value: that submission and all before it have passed. 0: it is past the last submission seen, so
 * it is not that counter's: nothing is changed. */
int nx_boc_passed(nx_boc *p, uint32_t value);
/* ... is it known? */
int nx_boc_is_passed(const nx_boc *p, uint32_t value);

/* A deleted buffer into the pool. fenced: the GPU used it last in submission value of channel; 0: it has no number. 0: not
 * taken, the caller frees it. 1: taken; *out is the chain (by next) of what had to go for it, for the caller to free. */
int nx_boc_put(nx_boc *p, nx_boc_node *n, int fenced, uint32_t channel, uint32_t value, nx_boc_node **out);
/* The longest-pooled buffer of this key that may go out, or NULL. *ask is 1 when there is one whose submission
 * may have passed by now: the caller reads the counter, says it with nx_boc_passed and calls again. */
nx_boc_node *nx_boc_take(nx_boc *p, const nx_boc_key *key, int *ask);
/* Everything in the pool, as a chain by next. */
nx_boc_node *nx_boc_take_all(nx_boc *p);

/* A buffer of the two classes had to be made. */
void nx_boc_missed(nx_boc *p, uint64_t bytes);
/* The heap has free_bytes free (p->look was set). 1: the caller empties the pool. */
int nx_boc_room(nx_boc *p, uint64_t free_bytes);

#ifdef __cplusplus
}
#endif
#endif
