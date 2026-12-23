/* The few libnx names src/nx/nx_freeze.c and nx_cardtime.c use, for building them on the host (tests/nx/test_nx_freeze.c and
 * test_nx_cardtime.c, run by tools/test_nx_pure.sh). Not libnx: the tests supply the kernel, the threads and the time. */
#ifndef FREEZE_HOST_SWITCH_H
#define FREEZE_HOST_SWITCH_H
#include <stddef.h>
#include <stdint.h>
#include <stdatomic.h>
#include <string.h>

typedef uint64_t u64;
typedef uint32_t u32;
typedef uint32_t Result;
typedef u32 Handle;
#define R_SUCCEEDED(rc) ((rc) == 0)
#define R_FAILED(rc) ((rc) != 0)
#define MAKERESULT(module, description) ((((module) & 0x1FF)) | ((description) & 0x1FFF) << 9)
enum { Module_Kernel = 1, KernelError_InvalidHandle = 114, KernelError_TimedOut = 117, KernelError_InvalidState = 125 };
#define CUR_THREAD_HANDLE ((Handle)0xFFFF8000)

typedef void (*ThreadFunc)(void *);
typedef struct { Handle handle; void *stack_mem, *stack_mirror; size_t stack_sz; } Thread;
typedef enum { ThreadActivity_Runnable = 0, ThreadActivity_Paused = 1 } ThreadActivity;
typedef union { u64 x; } CpuRegister;
typedef struct { CpuRegister cpu_gprs[29]; u64 fp, lr, sp; CpuRegister pc; } ThreadContext;
typedef struct { u64 addr, size; u32 type; } MemoryInfo;
typedef enum { AppletFocusState_InFocus = 1, AppletFocusState_OutOfFocus, AppletFocusState_Background } AppletFocusState;
typedef atomic_int Mutex;

Result threadCreate(Thread *t, ThreadFunc entry, void *arg, void *stack_mem, size_t stack_sz, int prio, int cpuid);
Result threadStart(Thread *t);
Result threadClose(Thread *t);
Handle threadGetCurHandle(void);
Handle envGetMainThreadHandle(void);
int envIsSyscallHinted(unsigned svc);
Result svcSetThreadActivity(Handle h, ThreadActivity a);
Result svcGetThreadContext3(ThreadContext *c, Handle h);
Result svcGetThreadId(u64 *id, Handle h);
Result svcWaitSynchronizationSingle(Handle h, u64 ns);
Result svcQueryMemory(MemoryInfo *mi, u32 *pi, u64 at);
void svcSleepThread(int64_t ns);
int mutexTryLock(Mutex *m);
void mutexUnlock(Mutex *m);
AppletFocusState appletGetFocusState(void);
u64 armGetSystemTick(void);
static inline u64 armTicksToNs(u64 t) { return t * 625 / 12; }   /* 19.2 MHz */
#endif
