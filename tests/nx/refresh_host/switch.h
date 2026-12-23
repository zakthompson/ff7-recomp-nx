/* The few libnx names src/nx/nx_refresh.c uses, for building it on the host (tests/nx/test_nx_refresh.c, run by
 * tools/test_nx_pure.sh). Not libnx: the test supplies the display, the console and the time. */
#ifndef REFRESH_HOST_SWITCH_H
#define REFRESH_HOST_SWITCH_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef uint64_t u64;
typedef uint32_t u32;
typedef uint32_t Handle;
#define INVALID_HANDLE ((Handle)0)
typedef uint32_t Result;
#define R_SUCCEEDED(rc) ((rc) == 0)
#define R_FAILED(rc) ((rc) != 0)
typedef struct { int handle; } Event;
typedef struct { char data[0x40]; } ViDisplayName;
typedef struct { u64 display_id; ViDisplayName display_name; bool initialized; } ViDisplay;
typedef enum { ViServiceType_Default = -1 } ViServiceType;
typedef enum { AppletOperationMode_Handheld, AppletOperationMode_Console } AppletOperationMode;
typedef enum { AppletFocusState_InFocus = 1, AppletFocusState_OutOfFocus, AppletFocusState_Background } AppletFocusState;

/* libnx's own vi session, the game window's: only the last of these may be called */
Result viInitialize(ViServiceType type);
void viExit(void);
Result viOpenDisplay(const char *name, ViDisplay *d);
Result viOpenDefaultDisplay(ViDisplay *d);
Result viCloseDisplay(ViDisplay *d);
Result viGetDisplayVsyncEvent(ViDisplay *d, Event *e);

/* a session of one's own (switch/sf/service.h, services/sm.h): the same names and macros, one function behind them */
typedef struct { Handle session; } Service;
typedef enum { SfOutHandleAttr_None = 0, SfOutHandleAttr_HipcCopy = 1, SfOutHandleAttr_HipcMove = 2 } SfOutHandleAttr;
typedef struct { SfOutHandleAttr attr0; } SfOutHandleAttrs;
typedef struct {
    u32 out_num_objects;
    Service *out_objects;
    SfOutHandleAttrs out_handle_attrs;
    Handle *out_handles;
} SfDispatchParams;
Result smGetService(Service *s, const char *name);
void serviceClose(Service *s);
Result serviceDispatchImpl(Service *s, u32 cmd, const void *in, u32 in_size, void *out, u32 out_size, SfDispatchParams p);
#define serviceDispatchIn(_s, _rid, _in, ...) serviceDispatchImpl((_s), (_rid), &(_in), sizeof(_in), NULL, 0, (SfDispatchParams){ __VA_ARGS__ })
#define serviceDispatchInOut(_s, _rid, _in, _out, ...) \
    serviceDispatchImpl((_s), (_rid), &(_in), sizeof(_in), &(_out), sizeof(_out), (SfDispatchParams){ __VA_ARGS__ })
void eventLoadRemote(Event *e, Handle handle, bool autoclear);
Result eventClear(Event *e);
Result eventWait(Event *e, u64 ns);
void eventClose(Event *e);
AppletOperationMode appletGetOperationMode(void);
AppletFocusState appletGetFocusState(void);
/* the game's window: its flag is eglSwapBuffers' (libnx reads it out of the structure) */
typedef struct { bool consumer_running_behind; } NWindow;
NWindow *nwindowGetDefault(void);
static inline bool nwindowIsConsumerRunningBehind(NWindow *nw) { return nw->consumer_running_behind; }
/* the GPU's counter; the driver's own opening and closing of it must not be called */
Result nvGpuGetTimestamp(u64 *ts);
u64 armGetSystemTick(void);
u64 armGetSystemTickFreq(void);
#endif
