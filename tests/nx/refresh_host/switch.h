/* The few libnx names src/nx/nx_refresh.c uses, for building it on the host (tests/nx/test_nx_refresh.c, run by
 * tools/test_nx_pure.sh). Not libnx: the test supplies the display, the console and the time. */
#ifndef REFRESH_HOST_SWITCH_H
#define REFRESH_HOST_SWITCH_H
#include <stdint.h>

typedef uint64_t u64;
typedef uint32_t Result;
#define R_SUCCEEDED(rc) ((rc) == 0)
#define R_FAILED(rc) ((rc) != 0)
typedef struct { int handle; } Event;
typedef struct { int open; } ViDisplay;
typedef enum { ViServiceType_Default = -1 } ViServiceType;
typedef enum { AppletOperationMode_Handheld, AppletOperationMode_Console } AppletOperationMode;
typedef enum { AppletFocusState_InFocus = 1, AppletFocusState_OutOfFocus, AppletFocusState_Background } AppletFocusState;

Result viInitialize(ViServiceType type);
void viExit(void);
Result viOpenDefaultDisplay(ViDisplay *d);
Result viCloseDisplay(ViDisplay *d);
Result viGetDisplayVsyncEvent(ViDisplay *d, Event *e);
Result eventClear(Event *e);
Result eventWait(Event *e, u64 ns);
void eventClose(Event *e);
AppletOperationMode appletGetOperationMode(void);
AppletFocusState appletGetFocusState(void);
u64 armGetSystemTick(void);
u64 armGetSystemTickFreq(void);
#endif
