/* nx_gl_bocache.c - see nx_gl_bocache.h. No Horizon includes: tests/nx/test_gl_bocache.c builds it on the host. */
#include "nx_gl_bocache.h"
#include <stddef.h>

int nx_gl_bocache = 0;

/* libdrm_nouveau's nouveau.h and libnx's NvKind (nouveau.c checks that they are these) */
#define BO_GART    0x00000002u
#define BO_MAP     0x80000000u
#define BO_NOSNOOP 0x20000000u
#define KIND_16BX2 0xfeu

int nx_boc_class(uint32_t flags, uint32_t align, int has_config, uint32_t kind)
{
    if (align > 0x1000) return NX_BOC_NONE;
    if (!has_config) return flags == (BO_GART | BO_MAP) ? NX_BOC_STAGING : NX_BOC_NONE;
    return flags == (BO_GART | BO_NOSNOOP) && kind == KIND_16BX2 ? NX_BOC_TEXTURE : NX_BOC_NONE;
}

/* a at or after b, on numbers that wrap */
static int reached(uint32_t a, uint32_t b) { return (int32_t)(a - b) >= 0; }

int nx_boc_submitted(nx_boc *p, uint32_t channel, uint32_t value)
{
    if (!p->has_channel) {
        p->has_channel = 1;
        p->channel = channel;
        p->submitted = value;
        return 0;
    }
    if (channel != p->channel) {
        const int was = p->on;
        p->on = 0;
        return was;
    }
    if (value == p->submitted || !reached(value, p->submitted)) return 0;
    p->submits += value - p->submitted;
    p->submitted = value;
    if (p->submits >= NX_BOC_LOOK_SUBMITS) p->look = 1;
    return 0;
}

int nx_boc_passed(nx_boc *p, uint32_t value)
{
    if (!p->has_channel || !reached(p->submitted, value)) return 0;
    if (p->has_passed && !reached(value, p->passed)) return 1;   /* an older reading: another thread was quicker */
    p->has_passed = 1;
    p->passed = value;
    return 1;
}

int nx_boc_is_passed(const nx_boc *p, uint32_t value) { return p->has_passed && reached(p->passed, value); }

static nx_boc_list *bucket_of(nx_boc *p, const nx_boc_key *k)
{
    uint32_t h = (uint32_t)(k->size >> 12) * 0x9e3779b1u ^ k->flags * 0x85ebca6bu ^ k->kind;
    h ^= h >> 15;
    return &p->bucket[h % NX_BOC_BUCKETS];
}

static int same_key(const nx_boc_key *a, const nx_boc_key *b)
{
    return a->size == b->size && a->align == b->align && a->flags == b->flags && a->kind == b->kind;
}

static void link_last(nx_boc *p, nx_boc_node *n)
{
    nx_boc_list *c = &p->cls[n->cls], *b = bucket_of(p, &n->key);
    n->next = NULL;
    n->prev = c->last;
    *(c->last ? &c->last->next : &c->first) = n;
    c->last = n;
    n->bnext = NULL;
    n->bprev = b->last;
    *(b->last ? &b->last->bnext : &b->first) = n;
    b->last = n;
    n->pooled = 1;
    p->bytes[n->cls] += n->key.size;
    p->count[n->cls]++;
}

static void unlink_node(nx_boc *p, nx_boc_node *n)
{
    nx_boc_list *c = &p->cls[n->cls], *b = bucket_of(p, &n->key);
    *(n->prev ? &n->prev->next : &c->first) = n->next;
    *(n->next ? &n->next->prev : &c->last) = n->prev;
    *(n->bprev ? &n->bprev->bnext : &b->first) = n->bnext;
    *(n->bnext ? &n->bnext->bprev : &b->last) = n->bprev;
    n->next = n->prev = n->bnext = n->bprev = NULL;
    n->pooled = 0;
    p->bytes[n->cls] -= n->key.size;
    p->count[n->cls]--;
}

int nx_boc_put(nx_boc *p, nx_boc_node *n, int fenced, uint32_t channel, uint32_t value, nx_boc_node **out)
{
    static const uint64_t cap[NX_BOC_CLASSES] = { 0, NX_BOC_CAP_STAGING, NX_BOC_CAP_TEXTURE };
    *out = NULL;
    if (!p->on || p->is_short || p->look) return 0;   /* look: the heap's answer is not in yet */
    if (n->cls <= NX_BOC_NONE || n->cls >= NX_BOC_CLASSES || n->pooled || n->key.size > cap[n->cls]) return 0;
    if (!p->has_channel || (fenced && channel != p->channel)) return 0;
    n->ready = (fenced ? value : p->submitted + 1u) + 1u;
    nx_boc_node **tail = out;
    while (p->bytes[n->cls] + n->key.size > cap[n->cls] || p->count[n->cls] >= NX_BOC_CAP_COUNT) {
        nx_boc_node *old = p->cls[n->cls].first;
        unlink_node(p, old);
        *tail = old;
        tail = &old->next;
        p->evicted++;
    }
    link_last(p, n);
    return 1;
}

nx_boc_node *nx_boc_take(nx_boc *p, const nx_boc_key *key, int *ask)
{
    *ask = 0;
    if (!p->on) return NULL;
    for (nx_boc_node *n = bucket_of(p, key)->first; n; n = n->bnext) {
        if (!same_key(&n->key, key)) continue;
        if (nx_boc_is_passed(p, n->ready)) {
            unlink_node(p, n);
            p->hits++;
            return n;
        }
        if (reached(p->submitted, n->ready)) *ask = 1;   /* else the submission after its last use is not under way yet */
    }
    return NULL;
}

nx_boc_node *nx_boc_take_all(nx_boc *p)
{
    nx_boc_node *out = NULL, **tail = &out;
    for (int c = NX_BOC_NONE + 1; c < NX_BOC_CLASSES; c++)
        while (p->cls[c].first) {
            nx_boc_node *n = p->cls[c].first;
            unlink_node(p, n);
            *tail = n;
            tail = &n->next;
        }
    return out;
}

void nx_boc_missed(nx_boc *p, uint64_t bytes)
{
    p->misses++;
    p->made += bytes;
    if (p->made >= NX_BOC_LOOK_BYTES) p->look = 1;
}

int nx_boc_room(nx_boc *p, uint64_t free_bytes)
{
    p->look = 0;
    p->submits = 0;
    p->made = 0;
    if (p->is_short ? free_bytes >= NX_BOC_BACK : free_bytes >= NX_BOC_RESERVE) {
        p->is_short = 0;
        return 0;
    }
    const int was = p->is_short;
    p->is_short = 1;
    if (!was) p->given_way++;
    return !was;
}
