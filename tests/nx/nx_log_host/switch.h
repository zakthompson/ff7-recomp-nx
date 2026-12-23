/* The few libnx names src/nx/nx_log.c uses, for building it on the host (tests/nx/test_nx_log_stdio.c, run by
 * tools/test_nx_pure.sh). Not libnx: a zeroed Mutex is unlocked, as libnx's is; the time service answers 0. */
#ifndef NX_LOG_HOST_SWITCH_H
#define NX_LOG_HOST_SWITCH_H
#include <sched.h>
#include <stdatomic.h>
#include <stdint.h>
#include <time.h>

typedef uint64_t u64;
typedef uint32_t Result;
#define R_SUCCEEDED(rc) ((rc) == 0)
#define R_FAILED(rc) ((rc) != 0)

typedef atomic_int Mutex;
static inline void mutexLock(Mutex *m) { while (atomic_exchange(m, 1)) sched_yield(); }
static inline int mutexTryLock(Mutex *m) { return !atomic_exchange(m, 1); }
static inline void mutexUnlock(Mutex *m) { atomic_store(m, 0); }

static inline void svcSleepThread(int64_t ns)
{
    struct timespec t = { (time_t)(ns / 1000000000), (long)(ns % 1000000000) };
    nanosleep(&t, NULL);
}

typedef enum { TimeType_UserSystemClock } TimeType;
static inline Result timeInitialize(void) { return 0; }
static inline Result timeGetCurrentTime(TimeType type, u64 *t) { (void)type; *t = 0; return 0; }
static inline void timeExit(void) {}

/* every fsync of nx_log.c goes through the test, which counts them and can hold one up */
#include <unistd.h>
int test_fsync(int fd);
#ifndef NX_LOG_HOST_TEST
#define fsync(fd) test_fsync(fd)
#endif
/* ... and every rename, which it can refuse, and which overwrites nothing, as Horizon's */
#include <stdio.h>
int test_rename(const char *from, const char *to);
#ifndef NX_LOG_HOST_TEST
#define rename(from, to) test_rename(from, to)
#endif
#endif
