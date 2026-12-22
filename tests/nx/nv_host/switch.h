/* the host's stand-in for libnx, as far as libdrm_nouveau's nouveau.c needs it (test_gl_bocache.c has the functions). NvMap,
 * NvFence and NvAddressSpace have libnx 4.12.0's members: nouveau.c checks its structures' offsets. */
#ifndef NV_HOST_SWITCH_H
#define NV_HOST_SWITCH_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
typedef uint8_t u8;
typedef uint32_t u32;
typedef int32_t s32;
typedef uint64_t u64;
typedef u32 Result;
typedef u64 iova_t;
#define R_SUCCEEDED(r) ((r) == 0)
#define R_FAILED(r) ((r) != 0)

typedef enum { NvKind_Pitch = 0, NvKind_C64_2C = 0xe6, NvKind_C128_2C = 0xf4, NvKind_Generic_16BX2 = 0xfe } NvKind;
typedef struct NvMap { u32 handle, id, size; void *cpu_addr; NvKind kind; bool has_init, is_cpu_cacheable; } NvMap;
typedef struct NvFence { u32 id, value; } NvFence;
typedef struct NvAddressSpace { u32 fd, page_size; bool has_init; } NvAddressSpace;
typedef struct { u32 arch, big_page_size; } nvioctl_gpu_characteristics;

/* free is 0, as libnx's Mutex: the driver's structures come from calloc. sched_yield: the test's threads are few */
typedef u32 Mutex;
void mutexLock(Mutex *m);
void mutexUnlock(Mutex *m);

Result nvInitialize(void);
void nvExit(void);
Result nvFenceInit(void);
void nvFenceExit(void);
Result nvMapInit(void);
void nvMapExit(void);
Result nvGpuInit(void);
void nvGpuExit(void);
const nvioctl_gpu_characteristics *nvGpuGetCharacteristics(void);
Result nvAddressSpaceCreate(NvAddressSpace *a, u32 page_size);
void nvAddressSpaceClose(NvAddressSpace *a);
Result nvAddressSpaceMap(NvAddressSpace *a, u32 handle, bool gpu_cacheable, NvKind kind, iova_t *out);
Result nvAddressSpaceUnmap(NvAddressSpace *a, iova_t iova);
Result nvMapCreate(NvMap *m, void *cpu_addr, u32 size, u32 align, NvKind kind, bool cpu_cacheable);
Result nvMapLoadRemote(NvMap *m, u32 id);
void nvMapClose(NvMap *m);
static inline u32 nvMapGetHandle(NvMap *m) { return m->handle; }
static inline u32 nvMapGetId(NvMap *m) { return m->id; }
static inline u32 nvMapGetSize(NvMap *m) { return m->size; }
Result nvFenceWait(NvFence *f, s32 timeout_us);
u32 nvFenceGetFd(void);
Result nvioctlNvhostCtrl_SyncptRead(u32 fd, u32 id, u32 *out);
static inline u64 armGetSystemTick(void) { return 0; }
static inline u64 armTicksToNs(u64 t) { return t; }
#endif
