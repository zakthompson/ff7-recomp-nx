// win32_compat.cpp - the Win32 calls FFNx's *own* code makes (src/ffnx_port/include/*.h),
// on Android. The lifted game's Win32 calls go through win32hle instead; this is only
// FFNx's view. Where Android has an equivalent it is used (files, time, paths); where it
// has none the call answers the way Windows does when the thing is absent (no registry
// key, no DLL, no extra monitor), so FFNx takes its existing fallback path.
#include <dirent.h>
#include <fnmatch.h>
#include <pthread.h>
#include <sched.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>
#include "../host/ff7_rename.h"
#include "../host/ff7_fclose.h"
#include "../host/ff7_perf.h"
#include "../hle/ff7_files.h"   // ff7_files_read_buffer: read-only opens get FF7_READ_BUF_KB
#include "../hle/ff7_probe_skip.h"   // FFNx's probes into folders that are not there: answered without the card
#include "../hle/ff7_paths.h"        // ff7_host_path_absent: a file the path index knows is not there
#include "../hle/ff7_path_index.h"   // writes notify it
#include <errno.h>
#include "../host/ff7_trail.h"
#ifdef __APPLE__
#include <mach/mach.h>
#endif
#ifdef __SWITCH__
#include <switch.h>        // svcGetInfo
#endif
#include <atomic>
#include <mutex>
#include <string>
#include <windows.h>
#include <mmsystem.h>
#include <shlwapi.h>
#include <shlobj.h>
#include "libavcodec/avcodec.h"
#include "ffnx_android.h"

extern HWND gameHwnd;   // FFNx's global (C++ linkage)
static HWND ffnx_game_hwnd() { return gameHwnd; }

namespace {
thread_local DWORD t_last_error;

// HANDLEs for FFNx's own files: index + base into a FILE* table.
constexpr uint32_t FH_BASE = 0x00FF0000u;
constexpr int FH_MAX = 256;
FILE *g_fh[FH_MAX];
std::mutex g_fh_lock;
FILE *fh_get(HANDLE h) { uint32_t i = h - FH_BASE; return (h >= FH_BASE && i < FH_MAX) ? g_fh[i] : nullptr; }

struct find_state { DIR *d; char dir[1024]; char pat[256]; };
}  // namespace

extern "C" {

// ---- process / time
DWORD GetCurrentDirectoryA(DWORD n, LPSTR buf) { if (!getcwd(buf, n)) return 0; return (DWORD)strlen(buf); }
BOOL SetCurrentDirectoryA(LPCSTR p) { return chdir(p) == 0; }
// NULL is the game; FFNX_MODULE (ffnx_boot.cpp) is FFNx itself, installed as the game's
// graphics driver AF3DN.P, which is how DllMain tells it is driving FF7 (not FF8).
DWORD GetModuleFileNameA(HMODULE m, LPSTR buf, DWORD n) {
    char cwd[1024]; if (!getcwd(cwd, sizeof cwd)) cwd[0] = 0;
    return (DWORD)snprintf(buf, n, "%s/%s", cwd, m == FFNX_MODULE ? "AF3DN.P" : "ff7_en.exe");
}
DWORD GetTickCount(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (DWORD)(t.tv_sec * 1000ull + t.tv_nsec / 1000000ull); }
ULONGLONG GetTickCount64(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000ull + t.tv_nsec / 1000000ull; }
BOOL QueryPerformanceCounter(LARGE_INTEGER *c) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); c->QuadPart = (LONGLONG)t.tv_sec * 1000000000ll + t.tv_nsec; return TRUE; }
BOOL QueryPerformanceFrequency(LARGE_INTEGER *f) { f->QuadPart = 1000000000ll; return TRUE; }
void Sleep(DWORD ms) { if (ms) usleep(ms * 1000u); else sched_yield(); }
DWORD GetLastError(void) { return t_last_error; }
void SetLastError(DWORD e) { t_last_error = e; }
extern "C" uint32_t ff7_thread_id(void);   /* src/hle/ff7_kernel32.c (ff7_hle.h) */
DWORD GetCurrentThreadId(void) { return (DWORD)ff7_thread_id(); }
DWORD GetCurrentProcessId(void) { return (DWORD)getpid(); }
void OutputDebugStringA(LPCSTR s) { fputs(s, stderr); }
DWORD timeGetTime(void) { return GetTickCount(); }
MMRESULT timeBeginPeriod(UINT) { return 0; }
MMRESULT timeEndPeriod(UINT) { return 0; }
// Multimedia timers, for FFNx code that calls timeSetEvent/timeKillEvent (mmsystem.h). FFNx's
// sources set none today: sfx.cpp's only call is a timeKillEvent of the game's own sfx timer
// handle, which the game made through the guest's winmm shim (src/hle/ff7_winmm.c), not here.
// timeKillEvent with an id this table does not own is forwarded to that shim (it used to be a
// silent no-op, leaving the game's timer running). Kept for upstream code that sets one: a
// detached thread per timer that calls back on schedule (periodic or once) until killed. Ids start
// at MM_OWN_ID_BASE so they never equal a guest timer's (1..16).
// g_timer_threads counts the threads still running, so the teardown (ff7_ffnx_teardown below)
// can wait for them to end.
struct mm_timer { UINT id, delay; LPTIMECALLBACK cb; DWORD_PTR user; UINT flags; volatile bool alive; };
static std::mutex g_timer_lock;
static mm_timer *g_timers[64];
static std::atomic<int> g_timer_threads;
static constexpr UINT MM_OWN_ID_BASE = 0x1000;
extern "C" uint32_t ff7_winmm_kill_timer(uint32_t id);   // src/hle/ff7_winmm.c
static void *mm_timer_thread(void *arg) {
    mm_timer *t = static_cast<mm_timer *>(arg);
    do {
        usleep(t->delay * 1000u);
        if (!t->alive) break;
        ff7_trail_name("ffnx timer");
        {
            Ff7TrailScope trail("ffnx:timer callback");   // FF7_TRAIL (none run today: FFNx sets no timer)
            t->cb(t->id, 0, t->user, 0, 0);
        }
    } while (t->alive && (t->flags & TIME_PERIODIC));
    g_timer_threads--;
    return nullptr;
}
MMRESULT timeSetEvent(UINT delay, UINT, LPTIMECALLBACK cb, DWORD_PTR user, UINT flags) {
    std::lock_guard<std::mutex> lk(g_timer_lock);
    for (UINT i = 0; i < 64; i++) if (!g_timers[i]) {
        mm_timer *t = new mm_timer{ MM_OWN_ID_BASE + i, delay ? delay : 1, cb, user, flags, true };
        g_timers[i] = t;
        g_timer_threads++;
        pthread_t th;
        if (pthread_create(&th, nullptr, mm_timer_thread, t) != 0) { g_timer_threads--; g_timers[i] = nullptr; delete t; return 0; }
        pthread_detach(th);
        return t->id;
    }
    return 0;
}
MMRESULT timeKillEvent(UINT id) {
    {
        std::lock_guard<std::mutex> lk(g_timer_lock);
        if (id >= MM_OWN_ID_BASE && id < MM_OWN_ID_BASE + 64 && g_timers[id - MM_OWN_ID_BASE]) {
            g_timers[id - MM_OWN_ID_BASE]->alive = false;   // the thread exits on its next wake; the record is leaked deliberately
            g_timers[id - MM_OWN_ID_BASE] = nullptr;
            return 0;
        }
    }
    // not FFNx's: the game's own timer (made through ff7_winmm), e.g. sfx.cpp's kill of the game's sfx timer.
    // Logged once per timer id (ids 0-63; the guest's are 1-16): sfx.cpp may kill the same timer often, and a
    // line each time would flood the log. Ids from 64 up share one line.
    const uint32_t rc = ff7_winmm_kill_timer(id);
    static std::atomic<uint64_t> g_kill_logged{0};
    static std::atomic<bool> g_kill_logged_high{false};
    const bool first = id < 64 ? !(g_kill_logged.fetch_or(1ull << id) & (1ull << id)) : !g_kill_logged_high.exchange(true);
    if (first)
        fprintf(stderr, "[winmm] timeKillEvent(%u): not an FFNx timer, forwarded to the guest's timers -> %s (%u)%s\n",
                id, rc == 0 ? "killed" : "no such guest timer", rc,
                id < 64 ? " (logged once per timer id)" : " (ids from 64 up: logged once in all)");
    return rc;
}

// FF7Recomp: the FFNx half of the host's teardown (src/host/ff7_boot.c's ff7_teardown, on the game thread).
// The timers first: their callbacks reach FFNx's sfx, which the cleanup takes down. Every timer is killed and
// its thread awaited (it ends on its next wake), at most 1 s; then FFNx's cleanup, once (patches/ffnx/nx-0009):
// ff7sound.cfg, the audio engine, the renderer (bgfx::shutdown joins bgfx's render thread).
struct game_obj;
extern "C++" void common_cleanup(struct game_obj *game_object);   // FFNx common.cpp (the driver's cleanup; C++ linkage)
extern "C++" const char *ff7r_movie_open();         // FFNx video/movies.cpp (patches/ffnx nx-0014), movies_no_ffmpeg.cpp
extern "C++" void ff7_release_movie_objects();       // FFNx movies.cpp: the game's movie release
extern "C" void ff7_ffnx_teardown(void) {
    int killed = 0;
    {
        std::lock_guard<std::mutex> lk(g_timer_lock);
        for (mm_timer *&t : g_timers)
            if (t) { t->alive = false; t = nullptr; killed++; }
    }
    struct timespec t0, t;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    long ms = 0;
    while (g_timer_threads.load() > 0 && ms < 1000) {
        usleep(1000);
        clock_gettime(CLOCK_MONOTONIC, &t);
        ms = (long)(t.tv_sec - t0.tv_sec) * 1000 + (t.tv_nsec - t0.tv_nsec) / 1000000;
    }
    const int left = g_timer_threads.load();
    if (left > 0)
        fprintf(stderr, "[ffnx] teardown: %d timer(s) killed, %d timer thread(s) still running after %ld ms: left running\n", killed, left, ms);
    else
        fprintf(stderr, "[ffnx] teardown: %d timer(s) killed, every timer thread ended (%ld ms)\n", killed, ms);
    // A movie still open (nobody released it: the quick menu's Quit during a movie, or a leak like Q-M4a-4's, a state
    // loaded during a movie) is released first, while the renderer and the audio engine are up, as the game's WM_CLOSE
    // does (FFNx common.cpp): avcodec_free_context joins its decoder's frame threads, which the Switch's exit would
    // otherwise find running (svcExitProcess and the system's error dialog).
    if (const char *open = ff7r_movie_open()) {
        const std::string name = open;
        ff7_release_movie_objects();
        const char *still = ff7r_movie_open();
        fprintf(stderr, "[ffnx] teardown: a movie was still open (%s): %s\n", name.c_str(),
                still ? "released, but a movie is STILL open" : "released (its decoder threads joined)");
    }
    common_cleanup(nullptr);   // the game object is not used by it
    fprintf(stderr, "[ffnx] teardown: cleanup done (renderer shut down, audio engine closed)\n");
}
void GetLocalTime(LPSYSTEMTIME st) {
    struct timeval tv; gettimeofday(&tv, nullptr); struct tm t; time_t s = tv.tv_sec; localtime_r(&s, &t);
    st->wYear = (WORD)(t.tm_year + 1900); st->wMonth = (WORD)(t.tm_mon + 1); st->wDayOfWeek = (WORD)t.tm_wday; st->wDay = (WORD)t.tm_mday;
    st->wHour = (WORD)t.tm_hour; st->wMinute = (WORD)t.tm_min; st->wSecond = (WORD)t.tm_sec; st->wMilliseconds = (WORD)(tv.tv_usec / 1000);
}
void GetSystemTime(LPSYSTEMTIME st) {
    struct timeval tv; gettimeofday(&tv, nullptr); struct tm t; time_t s = tv.tv_sec; gmtime_r(&s, &t);
    st->wYear = (WORD)(t.tm_year + 1900); st->wMonth = (WORD)(t.tm_mon + 1); st->wDayOfWeek = (WORD)t.tm_wday; st->wDay = (WORD)t.tm_mday;
    st->wHour = (WORD)t.tm_hour; st->wMinute = (WORD)t.tm_min; st->wSecond = (WORD)t.tm_sec; st->wMilliseconds = (WORD)(tv.tv_usec / 1000);
}
#ifndef __SWITCH__
// Free physical pages: sysconf on Linux/Android (and newlib); macOS has no _SC_AVPHYS_PAGES, so
// there it is the kernel's free + inactive page counts.
static long avail_phys_pages() {
#if defined(_SC_AVPHYS_PAGES)
    return sysconf(_SC_AVPHYS_PAGES);
#elif defined(__APPLE__)
    vm_statistics64_data_t v;
    mach_msg_type_number_t n = HOST_VM_INFO64_COUNT;
    if (host_statistics64(mach_host_self(), HOST_VM_INFO64, (host_info64_t)&v, &n) != KERN_SUCCESS) return 0;
    return (long)((uint64_t)(v.free_count + v.inactive_count) * vm_page_size / (uint64_t)sysconf(_SC_PAGE_SIZE));
#else
#error "GlobalMemoryStatusEx: no free-memory query for this platform"
#endif
}
#endif
BOOL GlobalMemoryStatusEx(LPMEMORYSTATUSEX m) {
#ifdef __SWITCH__
    // Horizon has no sysconf memory counts: the process's own total and used memory
    u64 total = 0, used = 0;
    if (R_FAILED(svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0)) ||
        R_FAILED(svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0))) {
        fprintf(stderr, "[ffnx] GlobalMemoryStatusEx: svcGetInfo failed\n");
        total = used = 0;
    }
    const u64 avail = total > used ? total - used : 0;
    m->dwMemoryLoad = total ? (DWORD)(used * 100 / total) : 0;
    m->ullTotalPhys = (DWORDLONG)total; m->ullAvailPhys = (DWORDLONG)avail;
#else
    long pages = sysconf(_SC_PHYS_PAGES), avail = avail_phys_pages(), psz = sysconf(_SC_PAGE_SIZE);
    m->dwMemoryLoad = pages ? (DWORD)(100 - avail * 100 / pages) : 0;
    m->ullTotalPhys = (DWORDLONG)pages * psz; m->ullAvailPhys = (DWORDLONG)avail * psz;
#endif
    m->ullTotalPageFile = m->ullTotalPhys; m->ullAvailPageFile = m->ullAvailPhys;
    m->ullTotalVirtual = 0x80000000ull; m->ullAvailVirtual = 0x70000000ull; m->ullAvailExtendedVirtual = 0;
    return TRUE;
}
int MessageBoxA(HWND, LPCSTR text, LPCSTR caption, UINT) {
    fprintf(stderr, "[ffnx] MessageBox \"%s\": %s\n", caption ? caption : "", text ? text : "");
    return 1;     // IDOK
}
DWORD FormatMessageA(DWORD, LPCVOID, DWORD id, DWORD, LPSTR buf, DWORD n, va_list *) {
    return buf && n ? (DWORD)snprintf(buf, n, "error %u", id) : 0;
}
HLOCAL LocalFree(HLOCAL) { return 0; }

void InitializeCriticalSection(LPCRITICAL_SECTION cs) {
    pthread_mutexattr_t a; pthread_mutexattr_init(&a); pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_t *m = new pthread_mutex_t; pthread_mutex_init(m, &a); cs->impl = m;
}
void DeleteCriticalSection(LPCRITICAL_SECTION cs) { if (cs->impl) { pthread_mutex_destroy((pthread_mutex_t *)cs->impl); delete (pthread_mutex_t *)cs->impl; cs->impl = nullptr; } }
void EnterCriticalSection(LPCRITICAL_SECTION cs) { pthread_mutex_lock((pthread_mutex_t *)cs->impl); }
void LeaveCriticalSection(LPCRITICAL_SECTION cs) { pthread_mutex_unlock((pthread_mutex_t *)cs->impl); }

// ---- windows (the game's window lives in win32hle; FFNx's own window calls are inert)
int ShowCursor(BOOL show) { static int c; c += show ? 1 : -1; return c; }
BOOL MoveWindow(HWND, int, int, int, int, BOOL) { return TRUE; }
LONG SetWindowLongA(HWND, int, LONG) { return 0; }
LONG GetWindowLongA(HWND, int) { return 0; }
BOOL SetWindowTextA(HWND, LPCSTR) { return TRUE; }
SHORT GetKeyState(int) { return 0; }
SHORT GetAsyncKeyState(int) { return 0; }
BOOL SetRectEmpty(LPRECT r) { if (r) memset(r, 0, sizeof *r); return TRUE; }
BOOL PeekMessageA(LPMSG, HWND, UINT, UINT, UINT) { return FALSE; }
BOOL TranslateMessage(const MSG *) { return FALSE; }
LRESULT DispatchMessageA(const MSG *) { return 0; }
LRESULT DefWindowProcA(HWND, UINT, WPARAM, LPARAM) { return 0; }
LRESULT CallWindowProcA(WNDPROC p, HWND w, UINT m, WPARAM wp, LPARAM lp) { return p ? p(w, m, wp, lp) : 0; }
BOOL SetProcessDPIAware(void) { return TRUE; }
BOOL GetMonitorInfoA(HMONITOR, MONITORINFOEXA *mi) {
    // One monitor: the app's surface.
    if (!mi) return FALSE;
    int w = 0, h = 0;
    extern void *ff7_platform_window(int *, int *);
    ff7_platform_window(&w, &h);
    mi->rcMonitor = { 0, 0, w, h }; mi->rcWork = mi->rcMonitor; mi->dwFlags = MONITORINFOF_PRIMARY;
    snprintf(mi->szDevice, sizeof mi->szDevice, "\\\\.\\DISPLAY1");
    return TRUE;
}
LONG ChangeDisplaySettingsExA(LPCSTR, DEVMODEA *, HWND, DWORD, LPVOID) { return DISP_CHANGE_SUCCESSFUL; }
HCURSOR LoadCursorA(HINSTANCE, LPCSTR) { return 1; }
HCURSOR SetCursor(HCURSOR c) { return c; }
BOOL GetCursorPos(LPPOINT p) { if (p) { p->x = 0; p->y = 0; } return TRUE; }
BOOL SetCursorPos(int, int) { return TRUE; }
BOOL ScreenToClient(HWND, LPPOINT) { return TRUE; }
BOOL ClientToScreen(HWND, LPPOINT) { return TRUE; }
BOOL GetClientRect(HWND, LPRECT r) {
    int w = 0, h = 0;
    extern void *ff7_platform_window(int *, int *);
    ff7_platform_window(&w, &h);
    if (r) *r = { 0, 0, w, h };
    return TRUE;
}
HWND GetCapture(void) { return 0; }
HWND SetCapture(HWND) { return 0; }
BOOL ReleaseCapture(void) { return TRUE; }
HWND GetForegroundWindow(void) { return ffnx_game_hwnd(); }
HWND GetActiveWindow(void) { return ffnx_game_hwnd(); }
BOOL IsChild(HWND, HWND) { return FALSE; }
BOOL WaitMessage(void) { sched_yield(); return TRUE; }
LSTATUS RegSetValueExA(HKEY, LPCSTR, DWORD, DWORD, const BYTE *, DWORD) { return ERROR_FILE_NOT_FOUND; }
LSTATUS RegFlushKey(HKEY) { return ERROR_SUCCESS; }
// MOVEFILE_REPLACE_EXISTING replaces the target (Horizon's rename would not); without it the move fails when the target exists, as on Windows.
// The path index is told after a move that succeeded (from gone; to a file or folder as from was).
BOOL MoveFileExA(LPCSTR from, LPCSTR to, DWORD flags) {
    if (to) ff7_probe_skip_written(to);   // the target's folder is probed again from now on
    const int was = from ? ff7_pathindex_lookup(from) : FF7PI_UNKNOWN;
    bool ok;
    if (flags & 0x1) ok = ff7_rename_replace(from, to) == 0;
    else ok = access(to, F_OK) != 0 && rename(from, to) == 0;
    if (ok) ff7_pathindex_note_moved(from, to, was);
    return ok;
}
char *StrStrIA(const char *hay, const char *needle) { return (char *)strcasestr(hay, needle); }
BOOL AdjustWindowRect(LPRECT, DWORD, BOOL) { return TRUE; }

// ---- modules / exceptions: no DLLs to load; crashes are reported by src/host/ff7_crash.c
HMODULE LoadLibraryA(LPCSTR) { return 0; }
FARPROC GetProcAddress(HMODULE, LPCSTR) { return nullptr; }
BOOL FreeLibrary(HMODULE) { return TRUE; }
UINT GetSystemDirectoryA(LPSTR buf, UINT n) { return buf && n ? (UINT)snprintf(buf, n, "/system/lib64") : 0; }
LPTOP_LEVEL_EXCEPTION_FILTER SetUnhandledExceptionFilter(LPTOP_LEVEL_EXCEPTION_FILTER) { return nullptr; }
PVOID AddVectoredExceptionHandler(ULONG, PVECTORED_EXCEPTION_HANDLER) { return nullptr; }
DWORD SetThreadExecutionState(DWORD) { return ES_CONTINUOUS; }   // the activity keeps the screen on
int _setmaxstdio(int n) { return n; }

// ---- registry: absent
LSTATUS RegOpenKeyExA(HKEY, LPCSTR, DWORD, REGSAM, PHKEY out) { if (out) *out = 0; return ERROR_FILE_NOT_FOUND; }
LSTATUS RegQueryValueExA(HKEY, LPCSTR, LPDWORD, LPDWORD, LPBYTE, LPDWORD) { return ERROR_FILE_NOT_FOUND; }
LSTATUS RegCloseKey(HKEY) { return ERROR_SUCCESS; }

// ---- files: FFNx's paths through the game's mapping (ffnx_prelude.h redirects the calls;
// parenthesised names below reach libc itself).

// FF7_PERF: each call timed with its mapping, and whether it found the file (ff7r_perf_file; the game thread's only).
// A read in a probe family that is not there (src/hle/ff7_probe_skip.h) fails with ENOENT before the mapping, without
// the card and without a perf record: it is not an open. A write turns its family's skipping off first.
// After the mapping (the mod overlay included: a mod's file is extracted and noted inside it), a read of a file the
// path index knows is not there fails with ENOENT without the card (FF7_PERF: counted as "absent", not as a failed
// open). A write that succeeded notifies the index.
// A mod's file opened for writing (or deleted) is its copy on the card, never the archive it is read from in place.
static const char *host_path(const char *p, char *buf, unsigned n) { return p ? hle_host_path(p, buf, n) : p; }
static const char *host_path_write(const char *p, char *buf, unsigned n) { return p ? hle_host_path_write(p, buf, n) : p; }
static bool writes(const char *mode) { return mode && (strchr(mode, 'w') || strchr(mode, 'a') || strchr(mode, '+')); }
FILE *ffnx_fopen(const char *path, const char *mode) {
    if (writes(mode)) ff7_probe_skip_written(path);
    else if (ff7_probe_skip(path)) { errno = ENOENT; return nullptr; }
    FF7R_PERF_T0(t0);
    const bool w = writes(mode);
    char b[1024]; const char *h = w ? host_path_write(path, b, sizeof b) : host_path(path, b, sizeof b);
    if (!w && ff7_host_path_absent(h)) {
        FF7R_PERF(ff7r_perf_file(FF7R_PERF_FILE_ABSENT, t0, 0, h));
        errno = ENOENT;
        return nullptr;
    }
    FILE *f = (fopen)(h, mode);
    if (f && w) ff7_pathindex_note(h, FF7PI_CREATED_FILE);   // after the create: it is there now
    if (f) ff7_files_read_buffer(f, mode);   // the LGPs, field chunks, textures, its disk files: before any I/O
    FF7R_PERF(ff7r_perf_file(FF7R_PERF_FILE_FOPEN, t0, f != nullptr, h));
    return f;
}
int ffnx_stat(const char *path, struct stat *st) {
    if (ff7_probe_skip(path)) { errno = ENOENT; return -1; }
    FF7R_PERF_T0(t0);
    char b[1024]; const char *h = host_path(path, b, sizeof b);
    if (ff7_host_path_absent(h)) {
        FF7R_PERF(ff7r_perf_file(FF7R_PERF_FILE_ABSENT, t0, 0, h));
        errno = ENOENT;
        return -1;
    }
    const int r = (stat)(h, st);
    FF7R_PERF(ff7r_perf_file(FF7R_PERF_FILE_STAT, t0, r == 0, h));
    return r;
}
int ffnx_access(const char *path, int mode) {
    if (ff7_probe_skip(path)) { errno = ENOENT; return -1; }
    FF7R_PERF_T0(t0);
    char b[1024]; const char *h = host_path(path, b, sizeof b);
    if (ff7_host_path_absent(h)) {
        FF7R_PERF(ff7r_perf_file(FF7R_PERF_FILE_ABSENT, t0, 0, h));
        errno = ENOENT;
        return -1;
    }
    const int r = (access)(h, mode);
    FF7R_PERF(ff7r_perf_file(FF7R_PERF_FILE_ACCESS, t0, r == 0, h));
    return r;
}

HANDLE CreateFileA(LPCSTR name, DWORD access, DWORD, LPSECURITY_ATTRIBUTES, DWORD disp, DWORD, HANDLE) {
    const char *mode = (disp == CREATE_ALWAYS || disp == CREATE_NEW) ? "wb+" : (access & GENERIC_WRITE) ? "rb+" : "rb";
    FILE *f = name ? fopen(name, mode) : nullptr;
    if (!f && disp == OPEN_ALWAYS && name) f = fopen(name, "wb+");
    if (!f) { t_last_error = ERROR_FILE_NOT_FOUND; return INVALID_HANDLE_VALUE; }
    std::lock_guard<std::mutex> lk(g_fh_lock);
    for (int i = 0; i < FH_MAX; i++) if (!g_fh[i]) { g_fh[i] = f; return FH_BASE + (uint32_t)i; }
    ff7_fclose_written(f);
    return INVALID_HANDLE_VALUE;
}
BOOL ReadFile(HANDLE h, LPVOID buf, DWORD n, LPDWORD got, void *) {
    FILE *f = fh_get(h); size_t r = f ? fread(buf, 1, n, f) : 0; if (got) *got = (DWORD)r; return f != nullptr;
}
BOOL WriteFile(HANDLE h, LPCVOID buf, DWORD n, LPDWORD put, void *) {
    FILE *f = fh_get(h); size_t w = f ? fwrite(buf, 1, n, f) : 0; if (put) *put = (DWORD)w; return f && w == n;
}
DWORD GetFileSize(HANDLE h, LPDWORD high) {
    FILE *f = fh_get(h); if (!f) return 0xFFFFFFFFu;
    struct stat st; fstat(fileno(f), &st); if (high) *high = (DWORD)((uint64_t)st.st_size >> 32); return (DWORD)st.st_size;
}
BOOL CloseHandle(HANDLE h) {
    std::lock_guard<std::mutex> lk(g_fh_lock);
    uint32_t i = h - FH_BASE;
    if (h >= FH_BASE && i < FH_MAX && g_fh[i]) { ff7_fclose_written(g_fh[i]); g_fh[i] = nullptr; return TRUE; }
    return FALSE;
}
BOOL DeleteFileA(LPCSTR name) {
    char b[1024]; const char *h = host_path_write(name, b, sizeof b);
    if (unlink(h) != 0) return FALSE;
    ff7_pathindex_note(h, FF7PI_REMOVED);
    return TRUE;
}
DWORD GetFileAttributesA(LPCSTR path) { struct stat st; if (stat(path, &st)) return INVALID_FILE_ATTRIBUTES; return S_ISDIR(st.st_mode) ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL; }
BOOL CreateDirectoryA(LPCSTR path, LPSECURITY_ATTRIBUTES) {
    ff7_probe_skip_written(path);
    char b[1024]; const char *h = host_path(path, b, sizeof b);
    if (mkdir(h, 0775) != 0) return FALSE;
    ff7_pathindex_note(h, FF7PI_CREATED_DIR);
    return TRUE;
}
// _mkdir (windows.h; FFNx's make_path before a texture dump): as before, its probe family is probed again, and the
// path index is told.
int ffnx_mkdir(const char *path) {
    ff7_probe_skip_written(path);
    const int r = mkdir(path, 0775);
    if (r == 0) ff7_pathindex_note(path, FF7PI_CREATED_DIR);
    return r;
}
UINT GetDriveTypeA(LPCSTR) { return DRIVE_FIXED; }   // no CD drives: the game data is on storage
// Directory searches: their own handle range and table.
static constexpr uint32_t FIND_BASE = 0x00FE0000u;
static find_state *g_find[64];

static BOOL find_next(find_state *fs, LPWIN32_FIND_DATAA data) {
    struct dirent *e;
    while ((e = readdir(fs->d))) {
        if (fnmatch(fs->pat, e->d_name, FNM_CASEFOLD)) continue;
        memset(data, 0, sizeof *data);
        snprintf(data->cFileName, MAX_PATH, "%s", e->d_name);
        data->dwFileAttributes = e->d_type == DT_DIR ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
        return TRUE;
    }
    return FALSE;
}
static HANDLE ff7r_find_first(LPCSTR spec, LPWIN32_FIND_DATAA data, char *where, size_t wn);
HANDLE FindFirstFileA(LPCSTR spec, LPWIN32_FIND_DATAA data) {
    FF7R_PERF_T0(t0);   // FF7_PERF: the listing's start (the mapping, the open, the first match)
    char where[1024];   // FF7_PERF: the mapped folder, named as the game's own listings are (cut to the game folder)
    where[0] = 0;
    HANDLE r = ff7r_find_first(spec, data, t0 ? where : nullptr, sizeof where);
    FF7R_PERF(ff7r_perf_file(FF7R_PERF_FILE_FIND, t0, r != INVALID_HANDLE_VALUE, where[0] ? where : spec));
    return r;
}
static HANDLE ff7r_find_first(LPCSTR spec, LPWIN32_FIND_DATAA data, char *where, size_t wn) {
    find_state *fs = new find_state();
    char mapped[1024];
    snprintf(fs->dir, sizeof fs->dir, "%s", host_path(spec, mapped, sizeof mapped));
    char *slash = strrchr(fs->dir, '/'); char *bs = strrchr(fs->dir, '\\'); if (bs > slash) slash = bs;
    if (slash) { snprintf(fs->pat, sizeof fs->pat, "%s", slash + 1); *slash = 0; }
    else { snprintf(fs->pat, sizeof fs->pat, "%s", fs->dir); snprintf(fs->dir, sizeof fs->dir, "."); }
    if (where) snprintf(where, wn, "%s", fs->dir);   // the folder listed, as the game's FindFirstFileA names it
    if (!strcmp(fs->pat, "*.*")) snprintf(fs->pat, sizeof fs->pat, "*");
    fs->d = opendir(fs->dir);
    if (!fs->d || !find_next(fs, data)) { if (fs->d) closedir(fs->d); delete fs; return INVALID_HANDLE_VALUE; }
    std::lock_guard<std::mutex> lk(g_fh_lock);
    for (uint32_t i = 0; i < 64; i++) if (!g_find[i]) { g_find[i] = fs; return FIND_BASE + i; }
    closedir(fs->d); delete fs;
    return INVALID_HANDLE_VALUE;
}
BOOL FindNextFileA(HANDLE h, LPWIN32_FIND_DATAA data) {
    uint32_t i = h - FIND_BASE;
    return (h >= FIND_BASE && i < 64 && g_find[i]) ? find_next(g_find[i], data) : FALSE;
}
BOOL FindClose(HANDLE h) {
    std::lock_guard<std::mutex> lk(g_fh_lock);
    uint32_t i = h - FIND_BASE;
    if (h < FIND_BASE || i >= 64 || !g_find[i]) return FALSE;
    closedir(g_find[i]->d); delete g_find[i]; g_find[i] = nullptr;
    return TRUE;
}
int MultiByteToWideChar(UINT, DWORD, LPCSTR s, int n, LPWSTR w, int wn) {
    if (n < 0) n = (int)strlen(s) + 1;
    if (!wn) return n;
    int k = n < wn ? n : wn; for (int i = 0; i < k; i++) w[i] = (unsigned char)s[i]; return k;
}
int WideCharToMultiByte(UINT, DWORD, LPCWSTR w, int wn, LPSTR s, int n, LPCSTR, LPBOOL) {
    if (wn < 0) wn = (int)wcslen(w) + 1;
    if (!n) return wn;
    int k = wn < n ? wn : n; for (int i = 0; i < k; i++) s[i] = (char)(w[i] < 256 ? w[i] : '?'); return k;
}

// ---- shlwapi / shlobj
BOOL PathAppendA(LPSTR path, LPCSTR more) {
    if (!path || !more) return FALSE;            // as Windows: FFNx's redirect passes NULL
    size_t n = strlen(path);
    if (n && path[n - 1] != '/' && path[n - 1] != '\\') strcat(path, "/");
    strcat(path, more);
    return TRUE;
}
BOOL PathFileExistsA(LPCSTR path) { return access(path, F_OK) == 0; }
LPSTR PathFindFileNameA(LPCSTR path) { const char *s = strrchr(path, '/'); const char *b = strrchr(path, '\\'); if (b > s) s = b; return (LPSTR)(s ? s + 1 : path); }
BOOL PathRemoveFileSpecA(LPSTR path) { char *s = strrchr(path, '/'); char *b = strrchr(path, '\\'); if (b > s) s = b; if (!s) return FALSE; *s = 0; return TRUE; }
HRESULT SHGetKnownFolderPath(REFKNOWNFOLDERID, DWORD, HANDLE, PWSTR *path) { if (path) *path = nullptr; return E_FAIL; }
void CoTaskMemFree(LPVOID) {}

// ---- WINMM MCI (FFNx's CD audio path): no CD device
MCIERROR mciSendCommandA(MCIDEVICEID, UINT, DWORD_PTR, DWORD_PTR) { return 1; }

#ifndef FF7_HAVE_FFMPEG
// ---- FFmpeg log (placeholder for builds without build/ffmpeg-android)
void av_log_set_level(int) {}
void av_log_set_callback(void (*)(void *, int, const char *, va_list)) {}
void av_log_format_line(void *, int, const char *fmt, va_list vl, char *line, int n, int *) { vsnprintf(line, (size_t)n, fmt, vl); }
#endif

}  // extern "C"

const KNOWNFOLDERID FOLDERID_Documents = { 0xFDD39AD0, 0x238F, 0x46AF, { 0xAD, 0xB4, 0x6C, 0x85, 0x48, 0x03, 0x69, 0xC7 } };
