/*
 * Copyright 2012 Red Hat Inc.
 *
 * Permission is hereby granted, free of charge, to any person obtaining a
 * copy of this software and associated documentation files (the "Software"),
 * to deal in the Software without restriction, including without limitation
 * the rights to use, copy, modify, merge, publish, distribute, sublicense,
 * and/or sell copies of the Software, and to permit persons to whom the
 * Software is furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
 * THE COPYRIGHT HOLDER(S) OR AUTHOR(S) BE LIABLE FOR ANY CLAIM, DAMAGES OR
 * OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE,
 * ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR
 * OTHER DEALINGS IN THE SOFTWARE.
 *
 * Authors: Ben Skeggs
 */

/* ff7-recomp-nx: a changed copy of source/nouveau.c of devkitPro's libdrm_nouveau 1.0.1
 * (https://github.com/devkitPro/libdrm_nouveau/tree/v1.0.1; the headers beside it are that version's, unchanged). It is
 * linked as an object file, and defines every symbol of the archive's nouveau.o, so the linker never takes that one; the
 * archive's other objects (pushbuf.o, bufctx.o, bomap.o) call it. They share private.h's structures:
 * src/nx/CMakeLists.txt refuses another version of the archive, and the checks below another layout.
 *
 * What is changed, each place marked "ff7-recomp-nx":
 *   - deleted buffers are kept and used again (FF7_GL_BOCACHE; the rules: src/nx/nx_gl_bocache.h). With the knob at 0
 *     every call to the nv service is the library's own, in its order;
 *   - buffers made and deleted are counted and timed for FF7_PERF, with the knob at 0 too. */

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <strings.h>
#include <stdbool.h>
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <malloc.h>

#include "libdrm_lists.h"
#include "libdrm_atomics.h"
#include "nouveau_drm.h"
#include "nouveau.h"
#include "private.h"

#include "nvif/class.h"
#include "nvif/cl0080.h"
#include "nvif/ioctl.h"
#include "nvif/unpack.h"

#include <stddef.h>
#include "ff7_perf.h"        /* ff7-recomp-nx */
#include "nx_gl_bocache.h"
#include "nx_heap.h"
#include "nx_log.h"

#ifdef DEBUG
#	define TRACE(x...) printf("nouveau: " x)
#	define CALLED() TRACE("CALLED: %s\n", __PRETTY_FUNCTION__)
#else
#	define TRACE(x...)
# define CALLED()
#endif

/* ff7-recomp-nx: the pool of deleted buffers ---------------------------------------------------------------------- */

/* the library's structures with ours behind them: the archive's objects see only the first part */
struct ff7_bo {
	struct nouveau_bo_priv priv;
	nx_boc_node node;     /* key and class: set when it is made; class 0: never pooled (an imported buffer has 0 too) */
	bool shared;          /* its name went out, or its fence was asked for: the window's surfaces */
	bool cpu_mapped;      /* nouveau_bo_map was called on it */
	NvFence last;         /* its last use, kept when a wait resets priv.fence; id -1: none */
};

struct ff7_device {
	struct nouveau_device_priv priv;
	Mutex lock;           /* the pool's: never held across a call to the nv service, malloc's or the log's */
	nx_boc pool;
	uint32_t seen_id, seen_value;   /* the last fence ff7_saw_fence took to the pool (id 0 and value 0 at first: then it looks) */
};

/* what pushbuf.o reads and writes: the offsets of the installed archive (its debug information) */
_Static_assert(offsetof(struct nouveau_bo_priv, refcnt) == 80 && offsetof(struct nouveau_bo_priv, map_addr) == 88 &&
	       offsetof(struct nouveau_bo_priv, access) == 100 && offsetof(struct nouveau_bo_priv, map) == 104 &&
	       offsetof(struct nouveau_bo_priv, fence) == 136 && sizeof(struct nouveau_bo_priv) == 144,
	       "nouveau_bo_priv is not libdrm_nouveau 1.0.1's");
_Static_assert(offsetof(struct nouveau_device_priv, addr_space) == 88 && sizeof(struct nouveau_device_priv) == 104,
	       "nouveau_device_priv is not libdrm_nouveau 1.0.1's");
/* the values nx_boc_class knows */
_Static_assert(NOUVEAU_BO_GART == 0x2u && NOUVEAU_BO_MAP == 0x80000000u && NOUVEAU_BO_NOSNOOP == 0x20000000u &&
	       NvKind_Generic_16BX2 == 0xfe && NvKind_Pitch == 0, "a flag or kind is not nx_gl_bocache.c's");

static inline struct ff7_bo *ff7_bo(struct nouveau_bo *bo) { return (struct ff7_bo *)bo; }
static inline struct ff7_device *ff7_device(struct nouveau_device *dev) { return (struct ff7_device *)dev; }
static inline struct ff7_bo *ff7_bo_of(nx_boc_node *n)
{
	return (struct ff7_bo *)((char *)n - offsetof(struct ff7_bo, node));
}

/* A line of the pool's, the first time only (bit: which). */
#define FF7_SAY(fdev, bit, ...) do { \
	mutexLock(&(fdev)->lock); \
	const bool said_ = (fdev)->pool.said & (1u << (bit)); \
	(fdev)->pool.said |= 1u << (bit); \
	mutexUnlock(&(fdev)->lock); \
	if (!said_) nx_logf("nx: gl buffers: " __VA_ARGS__); \
} while (0)
enum { SAID_SHORT, SAID_CHANNEL, SAID_NO_MEMORY, SAID_NONE, SAID_COUNTER, SAID_AHEAD, SAID_CAP };   /* SAID_CAP + the class */

/* What nouveau_bo_del does to a buffer in the library: wait for the GPU, unmap, free. Without the pool's lock. */
static void ff7_bo_free(struct ff7_bo *fbo);

static uint32_t ff7_free_chain(nx_boc_node *n)
{
	uint32_t freed = 0;
	while (n) {
		nx_boc_node *next = n->next;
		ff7_bo_free(ff7_bo_of(n));
		n = next;
		freed++;
	}
	return freed;
}

/* Everything in the pool goes back to the heap; how many. off: and nothing comes in any more. */
static uint32_t ff7_pool_empty(struct ff7_device *fdev, bool off)
{
	mutexLock(&fdev->lock);
	if (off) fdev->pool.on = 0;
	nx_boc_node *all = nx_boc_take_all(&fdev->pool);
	mutexUnlock(&fdev->lock);
	return ff7_free_chain(all);
}

/* The heap's free part, when the pool asks for it: with too little, the pool gives its buffers back. */
static void ff7_pool_look(struct ff7_device *fdev)
{
	mutexLock(&fdev->lock);
	const bool look = fdev->pool.on && fdev->pool.look;
	mutexUnlock(&fdev->lock);
	if (!look) return;
	const uint64_t free_bytes = nx_heap_free_at_least(NX_BOC_BACK);
	mutexLock(&fdev->lock);
	const int empty = nx_boc_room(&fdev->pool, free_bytes);
	mutexUnlock(&fdev->lock);
	if (!empty) return;
	const uint32_t n = ff7_pool_empty(fdev, false);
	FF7_SAY(fdev, SAID_SHORT, "the pool gives way: %llu MB of the heap are free, the reserve is %llu MB: %u buffer(s) freed, "
		"none kept until %llu MB are free (said once)", (unsigned long long)(free_bytes >> 20),
		(unsigned long long)(NX_BOC_RESERVE >> 20), (unsigned)n, (unsigned long long)(NX_BOC_BACK >> 20));
}

/* nouveau_bo_ref sees every buffer of a submission right after pushbuf.o gave it its fence: this is where the pool learns
 * the last submission's number, and that there is one channel. */
static void ff7_saw_fence(struct nouveau_bo *bo)
{
	struct nouveau_bo_priv *nvbo = nouveau_bo(bo);
	struct ff7_device *fdev = ff7_device(bo->device);
	if (!nx_gl_bocache || (s32)nvbo->fence.id < 0) return;
	if (nvbo->fence.id == __atomic_load_n(&fdev->seen_id, __ATOMIC_RELAXED) &&
	    nvbo->fence.value == __atomic_load_n(&fdev->seen_value, __ATOMIC_RELAXED))
		return;   /* the submission's other buffers */
	__atomic_store_n(&fdev->seen_id, nvbo->fence.id, __ATOMIC_RELAXED);
	__atomic_store_n(&fdev->seen_value, nvbo->fence.value, __ATOMIC_RELAXED);
	mutexLock(&fdev->lock);
	const int second = nx_boc_submitted(&fdev->pool, nvbo->fence.id, nvbo->fence.value);
	mutexUnlock(&fdev->lock);
	if (second) {
		const uint32_t n = ff7_pool_empty(fdev, true);
		FF7_SAY(fdev, SAID_CHANNEL, "a second GPU channel is in use: the pool is off (%u buffer(s) freed)", (unsigned)n);
	}
	ff7_pool_look(fdev);   /* here too: the game may fill the heap while no buffer is made or deleted */
}

/* Reads the channel's counter, the number of the last submission that has passed, and tells the pool. One call, which reads
 * the hardware now. Nothing else tells the pool: nvFenceWait goes through an event that libnx shares between waits, and one
 * still signalled from an earlier wait would answer for a submission that is not over. false: the pool learnt nothing. */
static bool ff7_read_counter(struct ff7_device *fdev, uint32_t channel)
{
	uint32_t value = 0;
	const Result rc = nvioctlNvhostCtrl_SyncptRead(nvFenceGetFd(), channel, &value);
	if (R_FAILED(rc)) {
		FF7_SAY(fdev, SAID_COUNTER, "the GPU's counter %u could not be read (0x%x): no buffer is used again until it can be "
			"(said once)", (unsigned)channel, (unsigned)rc);
		return false;
	}
	mutexLock(&fdev->lock);
	const bool believed = nx_boc_passed(&fdev->pool, value);
	const uint32_t submitted = fdev->pool.submitted;
	mutexUnlock(&fdev->lock);
	if (!believed)
		FF7_SAY(fdev, SAID_AHEAD, "the GPU's counter %u reads %u, past the last submission %u: not believed (said once)",
			(unsigned)channel, (unsigned)value, (unsigned)submitted);
	return believed;
}

/* has fence passed, as far as the pool knows? */
static bool ff7_fence_known(struct ff7_device *fdev, const NvFence *fence)
{
	if (!nx_gl_bocache || (s32)fence->id < 0) return false;
	mutexLock(&fdev->lock);
	const bool known = fdev->pool.has_channel && fence->id == fdev->pool.channel && nx_boc_is_passed(&fdev->pool, fence->value);
	mutexUnlock(&fdev->lock);
	return known;
}

/* A deleted buffer (no reference left) into the pool; false: the caller frees it. */
static bool ff7_pool_put(struct ff7_bo *fbo)
{
	struct ff7_device *fdev = ff7_device(fbo->priv.base.device);
	if (!nx_gl_bocache || fbo->node.cls == NX_BOC_NONE || fbo->shared) return false;
	if (fbo->node.cls == NX_BOC_TEXTURE && fbo->cpu_mapped) return false;
	ff7_pool_look(fdev);
	if ((s32)fbo->priv.fence.id >= 0) fbo->last = fbo->priv.fence;
	nx_boc_node *out;
	mutexLock(&fdev->lock);
	const int taken = nx_boc_put(&fdev->pool, &fbo->node, (s32)fbo->last.id >= 0, fbo->last.id, fbo->last.value, &out);
	mutexUnlock(&fdev->lock);
	if (out) {
		const int cls = out->cls;
		ff7_free_chain(out);
		FF7_SAY(fdev, SAID_CAP + cls, "the pool is full of %s (%llu MB or %u of them): the oldest go (said once)",
			cls == NX_BOC_STAGING ? "upload buffers" : "textures",
			(unsigned long long)((cls == NX_BOC_STAGING ? NX_BOC_CAP_STAGING : NX_BOC_CAP_TEXTURE) >> 20), NX_BOC_CAP_COUNT);
	}
	return taken;
}

/* A buffer of this key out of the pool, as a new one, or NULL. */
static struct ff7_bo *ff7_pool_take(struct ff7_device *fdev, const nx_boc_key *key, int cls, union nouveau_bo_config *config)
{
	nx_boc_node *n = NULL;
	for (int tries = 0; tries < 2 && !n; tries++) {
		int ask;
		mutexLock(&fdev->lock);
		n = nx_boc_take(&fdev->pool, key, &ask);
		const uint32_t channel = fdev->pool.channel;
		mutexUnlock(&fdev->lock);
		if (n || !ask || tries || !ff7_read_counter(fdev, channel)) break;
	}
	if (!n) return NULL;

	struct ff7_bo *fbo = ff7_bo_of(n);
	struct nouveau_bo *bo = &fbo->priv.base;
	/* as nouveau_bo_new leaves a new one; device, handle, size, flags, offset and the mapping are its own still */
	bo->map = NULL;   /* a read's transfer takes a map that is set for one that needs no wait */
	if (config) bo->config = *config;
	else memset(&bo->config, 0, sizeof(bo->config));
	fbo->priv.name = 0;
	fbo->priv.access = 0;
	fbo->priv.fence.id = UINT32_MAX;
	fbo->priv.fence.value = 0;
	fbo->last = fbo->priv.fence;
	fbo->cpu_mapped = false;
	atomic_set(&fbo->priv.refcnt, 1);
	/* a new buffer is all zeros. A staging buffer's old pixels are nobody's to see: a write fills the box it copies from, a
	 * read is filled by the GPU before the CPU may look */
	if (cls != NX_BOC_STAGING) memset(fbo->priv.map_addr, 0, bo->size);
	return fbo;
}

/* ------------------------------------------------------------------------------------------------------------------- */

/* Unused
int
nouveau_object_mthd(struct nouveau_object *obj,
		    uint32_t mthd, void *data, uint32_t size)
{
	return 0;
}
*/

/* Unused
void
nouveau_object_sclass_put(struct nouveau_sclass **psclass)
{
}
*/

/* Unused
int
nouveau_object_sclass_get(struct nouveau_object *obj,
			  struct nouveau_sclass **psclass)
{
	return 0;
}
*/

int
nouveau_object_mclass(struct nouveau_object *obj,
		      const struct nouveau_mclass *mclass)
{
  // TODO: Only used for VP3 firmware upload
	CALLED();
	return 0;
}

/* NVGPU_IOCTL_CHANNEL_ALLOC_OBJ_CTX */
int
nouveau_object_new(struct nouveau_object *parent, uint64_t handle,
		   uint32_t oclass, void *data, uint32_t length,
		   struct nouveau_object **pobj)
{
	struct nouveau_object *obj;
	CALLED();

	if (!(obj = calloc(1, sizeof(*obj))))
		return -ENOMEM;

	if (oclass == NOUVEAU_FIFO_CHANNEL_CLASS)
	{
		struct nouveau_fifo *fifo;
		if (!(fifo = calloc(1, sizeof(*fifo)))) {
			free(obj);
			return -ENOMEM;
		}
		fifo->object = parent;
		fifo->channel = 0;
		fifo->pushbuf = 0;
		obj->data = fifo;
		obj->length = sizeof(*fifo);
	}

	obj->parent = parent;
	obj->oclass = oclass;
	*pobj = obj;
	return 0;
}

/* NVGPU_IOCTL_CHANNEL_FREE_OBJ_CTX */
void
nouveau_object_del(struct nouveau_object **pobj)
{
	CALLED();
	if (!pobj)
		return;

	struct nouveau_object *obj = *pobj;
	if (!obj)
		return;

	if (obj->data)
		free(obj->data);
	free(obj);
	*pobj = NULL;
}

void
nouveau_drm_del(struct nouveau_drm **pdrm)
{
	CALLED();
	struct nouveau_drm *drm = *pdrm;
	free(drm);
	*pdrm = NULL;
}

int
nouveau_drm_new(int fd, struct nouveau_drm **pdrm)
{
	CALLED();
	struct nouveau_drm *drm;
	if (!(drm = calloc(1, sizeof(*drm)))) {
		return -ENOMEM;
	}

	drm->fd = fd;
	drm->version = 0x01000202;
	*pdrm = drm;
	return 0;
}

int
nouveau_device_new(struct nouveau_object *parent, int32_t oclass,
		   void *data, uint32_t size, struct nouveau_device **pdev)
{
	struct nouveau_drm *drm = nouveau_drm(parent);
	struct nouveau_device_priv *nvdev;
	Result rc;
	CALLED();

	if (!(nvdev = calloc(1, sizeof(struct ff7_device))))   /* ff7-recomp-nx: with the pool */
		return -ENOMEM;
	*pdev = &nvdev->base;
	nvdev->base.object.parent = &drm->client;
	nvdev->base.object.handle = ~0ULL;
	nvdev->base.object.oclass = NOUVEAU_DEVICE_CLASS;
	nvdev->base.object.length = ~0;

	rc = nvInitialize();
	if (R_SUCCEEDED(rc))
	{
		rc = nvFenceInit();
		if (R_SUCCEEDED(rc))
		{
			rc = nvMapInit();
			if (R_SUCCEEDED(rc))
			{
				rc = nvGpuInit();
				if (R_SUCCEEDED(rc))
				{
					const nvioctl_gpu_characteristics* info = nvGpuGetCharacteristics();
					nvdev->base.chipset = info->arch; // should be 0x120 (NVGPU_GPU_ARCH_GM200)
					rc = nvAddressSpaceCreate(&nvdev->addr_space, info->big_page_size);
					if (R_FAILED(rc))
						nvGpuExit();
				}
				if (R_FAILED(rc))
					nvMapExit();
			}
			if (R_FAILED(rc))
				nvFenceExit();
		}
		if (R_FAILED(rc))
			nvExit();
	}

	if (R_FAILED(rc))
	{
		free(nvdev);
		return -rc;
	}

	ff7_device(&nvdev->base)->pool.on = nx_gl_bocache != 0;   /* ff7-recomp-nx */
	ff7_device(&nvdev->base)->pool.look = 1;                  /* the first buffer asks for the heap's free part */
	return 0;
}

void
nouveau_device_del(struct nouveau_device **pdev)
{
	CALLED();
	struct nouveau_device_priv *nvdev = nouveau_device(*pdev);

	if (nvdev) {
		if (nx_gl_bocache) {
			/* ff7-recomp-nx: the pooled buffers go first, each as nouveau_bo_del frees it: unmapped while the address
			 * space is open, and its pages plain memory again before they return to the heap (and to the loader) */
			struct ff7_device *fdev = ff7_device(&nvdev->base);
			const u64 t0 = armGetSystemTick();
			mutexLock(&fdev->lock);
			const uint64_t bytes = fdev->pool.bytes[NX_BOC_STAGING] + fdev->pool.bytes[NX_BOC_TEXTURE];
			mutexUnlock(&fdev->lock);
			const uint32_t n = ff7_pool_empty(fdev, true);
			const nx_boc *p = &fdev->pool;   /* nothing uses the device any more */
			nx_logf("nx: gl buffers: the driver closes: %u buffer(s) of %.1f MB in the pool freed in %llu ms (in the run: %u "
				"used again, %u made, %u over the cap, gave way %u time(s))", (unsigned)n, bytes / 1048576.0,
				(unsigned long long)(armTicksToNs(armGetSystemTick() - t0) / 1000000), (unsigned)p->hits,
				(unsigned)p->misses, (unsigned)p->evicted, (unsigned)p->given_way);
		}
		nvAddressSpaceClose(&nvdev->addr_space);
		nvGpuExit();
		nvMapExit();
		nvFenceExit();
		nvExit();
		free(nvdev->client);
		free(nvdev);
		*pdev = NULL;
	}
}

int
nouveau_getparam(struct nouveau_device *dev, uint64_t param, uint64_t *value)
{
	/* NOUVEAU_GETPARAM_PTIMER_TIME = NVGPU_GPU_IOCTL_GET_GPU_TIME */
	int ret = 0;
	if (param == NOUVEAU_GETPARAM_GRAPH_UNITS)
		*value = (16 << 8) | 4;
	else if (param == NOUVEAU_GETPARAM_PCI_DEVICE)
		*value = 0; // dummy
	else
		ret = -EINVAL;
	return ret;
}

/* Unused
int
nouveau_setparam(struct nouveau_device *dev, uint64_t param, uint64_t value)
{
	return 0;
}
*/

int
nouveau_client_new(struct nouveau_device *dev, struct nouveau_client **pclient)
{
	struct nouveau_device_priv *nvdev = nouveau_device(dev);
	struct nouveau_client_priv *pcli;
	int id = 0, i, ret = -ENOMEM;
	uint32_t *clients;
	CALLED();

	mutexLock(&nvdev->lock);

	for (i = 0; i < nvdev->nr_client; i++) {
		id = ffs(nvdev->client[i]) - 1;
		if (id >= 0)
			goto out;
	}

	clients = realloc(nvdev->client, sizeof(uint32_t) * (i + 1));
	if (!clients)
		goto unlock;
	nvdev->client = clients;
	nvdev->client[i] = 0;
	nvdev->nr_client++;

out:
	pcli = calloc(1, sizeof(*pcli));
	if (pcli) {
		nvdev->client[i] |= (1 << id);
		pcli->base.device = dev;
		pcli->base.id = (i * 32) + id;
		ret = 0;
	}

	*pclient = &pcli->base;

unlock:
	mutexUnlock(&nvdev->lock);
	return ret;
}

void
nouveau_client_del(struct nouveau_client **pclient)
{
	struct nouveau_client_priv *pcli = nouveau_client(*pclient);
	struct nouveau_device_priv *nvdev;
	CALLED();
	if (pcli) {
		int id = pcli->base.id;
		nvdev = nouveau_device(pcli->base.device);
		mutexLock(&nvdev->lock);
		nvdev->client[id / 32] &= ~(1 << (id % 32));
		mutexUnlock(&nvdev->lock);
		cli_map_free(&pcli->base);
		free(pcli);
	}
}

static int
nouveau_bo_fence_wait(struct nouveau_bo *bo, uint32_t access)
{
	CALLED();
	struct nouveau_bo_priv *nvbo = nouveau_bo(bo);
	int ret = 0;

	if ((s32)nvbo->fence.id >= 0) {
		TRACE("waiting on fence {%d,%u}\n", (int)nvbo->fence.id, nvbo->fence.value);
		Result res = nvFenceWait(&nvbo->fence, (access & NOUVEAU_BO_NOBLOCK) ? 0 : -1);
		if (R_FAILED(res))
			ret = -EAGAIN;
		else {
			ff7_bo(bo)->last = nvbo->fence;   /* ff7-recomp-nx: the pool must know its last use still */
			// Reset the fence since we're done with it.
			nvbo->fence.id = -1;
			nvbo->fence.value = 0;

			// TODO: Check for NOUVEAU_BO_WR - maybe we're supposed to flush cache?
		}
	}

	if (ret == 0)
		nvbo->access = 0;
	return ret;
}

static void
ff7_bo_free(struct ff7_bo *fbo)   /* ff7-recomp-nx: the library's nouveau_bo_del */
{
	struct nouveau_bo_priv *nvbo = &fbo->priv;
	struct nouveau_bo *bo = &nvbo->base;
	struct nouveau_device_priv *nvdev = nouveau_device(bo->device);

	if (!ff7_fence_known(ff7_device(bo->device), &nvbo->fence))   /* ff7-recomp-nx: a call less */
		nouveau_bo_fence_wait(bo, 0);
	nvAddressSpaceUnmap(&nvdev->addr_space, bo->offset);
	nvMapClose(&nvbo->map);
	if (nvbo->map_addr)
		free(nvbo->map_addr);
	free(nvbo);
}

static void
nouveau_bo_del(struct nouveau_bo *bo)
{
	CALLED();
	const uint64_t t0 = ff7r_perf_bo_begin();   /* ff7-recomp-nx */

	if (!ff7_pool_put(ff7_bo(bo)))
		ff7_bo_free(ff7_bo(bo));
	ff7r_perf_bo(FF7R_PERF_BO_DEL, t0, 0);
}

static int
ff7_bo_make(struct nouveau_device *dev, uint32_t flags, uint32_t align,   /* ff7-recomp-nx: the library's nouveau_bo_new */
	    uint64_t size, union nouveau_bo_config *config,
	    struct nouveau_bo **pbo)
{
	struct nouveau_device_priv *nvdev = nouveau_device(dev);

	struct nouveau_bo_priv *nvbo = calloc(1, sizeof(struct ff7_bo));
	struct nouveau_bo *bo = &nvbo->base;
	Result rc;

	if (!nvbo)
		return -ENOMEM;

	NvKind kind = NvKind_Pitch;
	if (config)
		kind = (NvKind)config->nvc0.memtype;

	TRACE("Allocating BO of size %ld, align %d, flags 0x%x and kind 0x%x\n", size, align, flags, kind);
	void* mem = memalign(0x1000, size);
	if (!mem)
	{
		TRACE("Out of memory\n");
		free(nvbo);
		return -ENOMEM;
	}

	rc = nvMapCreate(&nvbo->map, mem, size, align, kind, false);
	if (R_FAILED(rc))
	{
		TRACE("Failed to create nvmap object (%x)\n", rc);
		free(mem);
		free(nvbo);
		return -rc;
	}

	rc = nvAddressSpaceMap(&nvdev->addr_space, nvMapGetHandle(&nvbo->map), !(flags & NOUVEAU_BO_COHERENT), kind, &bo->offset);
	if (R_FAILED(rc))
	{
		TRACE("Failed to map object to address space (%x)\n", rc);
		nvMapClose(&nvbo->map);
		free(mem);
		free(nvbo);
		return -rc;
	}

	atomic_set(&nvbo->refcnt, 1);
	bo->device = dev;
	bo->handle = nvMapGetHandle(&nvbo->map);
	bo->size = size;
	bo->flags = flags;
	nvbo->map_addr = mem;
	nvbo->fence.id = UINT32_MAX;
	ff7_bo(bo)->last.id = UINT32_MAX;   /* ff7-recomp-nx */
	memset(nvbo->map_addr, 0, bo->size);

	if (config)
		bo->config = *config;
	*pbo = bo;
	return 0;
}

int
nouveau_bo_new(struct nouveau_device *dev, uint32_t flags, uint32_t align,
	       uint64_t size, union nouveau_bo_config *config,
	       struct nouveau_bo **pbo)
{
	CALLED();
	const uint64_t t0 = ff7r_perf_bo_begin();   /* ff7-recomp-nx */

	if (align < 0x1000)
		align = 0x1000;
	size = (size + 0xFFF) &~ 0xFFF;

	/* ff7-recomp-nx: from the pool, if it has one like it that the GPU is done with */
	struct ff7_device *fdev = ff7_device(dev);
	const uint32_t kind = config ? config->nvc0.memtype : NvKind_Pitch;
	const int cls = nx_gl_bocache ? nx_boc_class(flags, align, config != NULL, kind) : NX_BOC_NONE;
	const nx_boc_key key = { size, align, flags, kind };
	if (cls != NX_BOC_NONE) {
		struct ff7_bo *fbo = ff7_pool_take(fdev, &key, cls, config);
		if (fbo) {
			*pbo = &fbo->priv.base;
			ff7r_perf_bo(FF7R_PERF_BO_HIT, t0, size);
			return 0;
		}
	}

	int ret = ff7_bo_make(dev, flags, align, size, config, pbo);
	if (ret) {   /* no memory, or no more mappings: what the pool holds may be what is missing */
		const uint32_t n = nx_gl_bocache ? ff7_pool_empty(fdev, false) : 0;
		if (n && (ret = ff7_bo_make(dev, flags, align, size, config, pbo)) == 0)
			FF7_SAY(fdev, SAID_NO_MEMORY, "a buffer of %llu KB could not be made: %u in the pool freed, then it could (said once)",
				(unsigned long long)(size >> 10), (unsigned)n);
	}
	if (ret)   /* the caller goes on without it (Mesa: GL_OUT_OF_MEMORY, which bgfx does not look at): a part of the picture */
		FF7_SAY(fdev, SAID_NONE, "a buffer of %llu KB could not be made (error %d, %llu MB of the heap are free): what it was for "
			"is missing from the picture (said once)", (unsigned long long)(size >> 10), ret,
			(unsigned long long)(nx_heap_free_at_least(size) >> 20));
	if (ret == 0 && cls != NX_BOC_NONE) {
		ff7_bo(*pbo)->node.key = key;
		ff7_bo(*pbo)->node.cls = (uint8_t)cls;
		mutexLock(&fdev->lock);
		nx_boc_missed(&fdev->pool, size);
		mutexUnlock(&fdev->lock);
	}
	ff7r_perf_bo(FF7R_PERF_BO_MISS, t0, size);
	return ret;
}

/* Unused
static int
nouveau_bo_wrap_locked(struct nouveau_device *dev, uint32_t handle,
		       struct nouveau_bo **pbo, int name)
{
	return 0;
}

static void
nouveau_bo_make_global(struct nouveau_bo_priv *nvbo)
{
}

int
nouveau_bo_wrap(struct nouveau_device *dev, uint32_t handle,
		struct nouveau_bo **pbo)
{
	// NV30-only
	CALLED();
	return 0;
}
*/

int
nouveau_bo_name_ref(struct nouveau_device *dev, uint32_t name,
		    struct nouveau_bo **pbo)
{
	CALLED();
	struct nouveau_device_priv *nvdev = nouveau_device(dev);
	struct nouveau_bo_priv *nvbo = calloc(1, sizeof(struct ff7_bo));   /* ff7-recomp-nx: class 0, so never pooled */
	struct nouveau_bo *bo = &nvbo->base;
	Result rc;

	rc = nvMapLoadRemote(&nvbo->map, name);
	if (R_FAILED(rc))
	{
		TRACE("Failed to load nvmap object (%x)\n", rc);
		free(nvbo);
		return -rc;
	}

	u32 handle = nvMapGetHandle(&nvbo->map);
	NvKind kind = NvKind_Generic_16BX2; // NvKind_C32_2C or NvKind_C32_2CRA could be used here, but they need special support that nouveau seems to lack.
	rc = nvAddressSpaceMap(&nvdev->addr_space, handle, true, kind, &bo->offset);
	if (R_FAILED(rc))
	{
		TRACE("Failed to map named buffer (%x)\n", rc);
		nvMapClose(&nvbo->map);
		free(nvbo);
		return -rc;
	}

	atomic_set(&nvbo->refcnt, 1);
	bo->device = dev;
	bo->handle = handle;
	bo->size = nvMapGetSize(&nvbo->map);
	bo->flags = NOUVEAU_BO_GART;
	nvbo->fence.id = UINT32_MAX;
	ff7_bo(bo)->last.id = UINT32_MAX;   /* ff7-recomp-nx */
	*pbo = bo;

	bo->config.nvc0.memtype = kind;
	bo->config.nvc0.tile_mode = 0x040;
	return 0;
}

int
nouveau_bo_name_get(struct nouveau_bo *bo, uint32_t *name)
{
	CALLED();
	struct nouveau_bo_priv *nvbo = nouveau_bo(bo);

	ff7_bo(bo)->shared = true;   /* ff7-recomp-nx: somebody else may use it from now on */
	*name = nvMapGetId(&nvbo->map);
	return 0;
}

void
nouveau_bo_ref(struct nouveau_bo *bo, struct nouveau_bo **pref)
{
	CALLED();
	struct nouveau_bo *ref = *pref;
	if (bo) {
		atomic_inc(&nouveau_bo(bo)->refcnt);
	}
	if (ref) {
		ff7_saw_fence(ref);   /* ff7-recomp-nx */
		if (atomic_dec_and_test(&nouveau_bo(ref)->refcnt))
			nouveau_bo_del(ref);
	}
	*pref = bo;
}

int
nouveau_bo_prime_handle_ref(struct nouveau_device *dev, int prime_fd,
			    struct nouveau_bo **bo)
{
	CALLED();
	return -ENOSYS;
}

int
nouveau_bo_set_prime(struct nouveau_bo *bo, int *prime_fd)
{
	CALLED();
	return -ENOSYS;
}

int
nouveau_bo_get_syncpoint(struct nouveau_bo *bo, unsigned int *out_threshold)
{
	CALLED();
	struct nouveau_bo_priv *nvbo = nouveau_bo(bo);

	ff7_bo(bo)->shared = true;   /* ff7-recomp-nx: only the window's surfaces are asked */
	if (out_threshold)
		*out_threshold = nvbo->fence.value;

	return nvbo->fence.id;
}

int
nouveau_bo_wait(struct nouveau_bo *bo, uint32_t access,
		struct nouveau_client *client)
{
	CALLED();
	struct nouveau_bo_priv *nvbo = nouveau_bo(bo);
	struct nouveau_pushbuf *push;

	if (!(access & NOUVEAU_BO_RDWR))
		return 0;

	push = cli_push_get(client, bo);
	if (push && push->channel)
		nouveau_pushbuf_kick(push, push->channel);

	if (!(nvbo->access & NOUVEAU_BO_WR) && !(access & NOUVEAU_BO_WR))
		return 0;

	return nouveau_bo_fence_wait(bo, access);
}

int
nouveau_bo_map(struct nouveau_bo *bo, uint32_t access,
	       struct nouveau_client *client)
{
	CALLED();
	struct nouveau_bo_priv *nvbo = nouveau_bo(bo);
	ff7_bo(bo)->cpu_mapped = true;   /* ff7-recomp-nx */
	bo->map = nvbo->map_addr;
	return nouveau_bo_wait(bo, access, client);
}

void
nouveau_bo_unmap(struct nouveau_bo *bo)
{
	CALLED();
	bo->map = NULL;
}
