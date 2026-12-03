// test_winmm_forward.cpp - timeKillEvent (src/ffnx_port/win32_compat.cpp, FFNx's view) with an id the
// FFNx table does not own is forwarded to the guest's multimedia timers (src/hle/ff7_winmm.c): FFNx's
// sfx.cpp kills the game's own sfx timer through it, and before the forward that was a silent no-op.
//   winmm_kill_forwards       a guest timer made through ff7_winmm is killed by timeKillEvent
//   own_timer_not_forwarded   a timer FFNx made itself is killed in win32_compat; a guest timer with the
//                             same number as nothing is untouched
//   unknown_id_reports        an id nobody owns reports failure (not success)
//   kill_logged_once_per_id   the forward's "[winmm] timeKillEvent(N)" line is logged once per timer id
// Host test: win32_compat.cpp and ff7_winmm.c are compiled for real (tools/test_ffnx_abi.sh); the
// symbols they need from the rest of the port are stubbed below.
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <unistd.h>
#include <mmsystem.h>
#include "guest_mem.h"

extern "C" {
uint32_t ff7_winmm_set_timer(uint32_t delay, uint32_t cb, uint32_t user, uint32_t flags);
uint32_t ff7_winmm_kill_timer(uint32_t id);
// stubs for the rest of the port
uint32_t g_eax, g_ecx, g_edx, g_esp, g_ebx, g_esi, g_edi, g_ebp;
uint32_t hle_call_guest(uint32_t, int, const uint32_t *) { return 0; }
uint32_t ff7_thread_id(void) { return 1; }
void *ff7_platform_window(int *, int *) { return nullptr; }
const char *hle_host_path(const char *p, char *, unsigned) { return p; }
}
struct game_obj;
extern "C++" void common_cleanup(struct game_obj *) {}
HWND gameHwnd;

static int g_fail;
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); g_fail++; } } while (0)

static void cb(UINT, UINT, DWORD_PTR, DWORD_PTR, DWORD_PTR) {}

static void winmm_kill_forwards() {
    const uint32_t id = ff7_winmm_set_timer(16, 0x00401000u, 0, 1 /* TIME_PERIODIC */);
    CHECK(id >= 1 && id <= 16);
    CHECK(timeKillEvent(id) == 0);                    // killed through win32_compat's forward
    CHECK(ff7_winmm_kill_timer(id) != 0);             // so it is gone: a second kill finds nothing
}

static void own_timer_not_forwarded() {
    const uint32_t guest_id = ff7_winmm_set_timer(1000, 0x00401000u, 0, 1);
    const UINT own = timeSetEvent(1000, 0, cb, 0, TIME_PERIODIC);
    CHECK(own != 0 && own != guest_id);               // FFNx's ids never collide with the guest's
    CHECK(timeKillEvent(own) == 0);
    CHECK(ff7_winmm_kill_timer(guest_id) == 0);       // the guest timer was still alive: not killed by the FFNx kill
}

static void unknown_id_reports() {
    CHECK(timeKillEvent(9999) != 0);
    CHECK(timeKillEvent(0) != 0);
}

// stderr into a file for the duration of fn; returns how many times needle appears in what was written
template <class F> static int count_in_stderr(F fn, const char *needle) {
    char path[] = "/tmp/ff7_winmm_logXXXXXX";
    const int fd = mkstemp(path);
    if (fd < 0) return -1;
    std::fflush(stderr);
    const int saved = dup(2);
    dup2(fd, 2);
    fn();
    std::fflush(stderr);
    dup2(saved, 2);
    close(saved);
    char text[4096] = {0};
    const ssize_t n = pread(fd, text, sizeof text - 1, 0);
    close(fd);
    unlink(path);
    int k = 0;
    for (const char *p = n > 0 ? text : ""; (p = std::strstr(p, needle)); p++) k++;
    return k;
}

static void kill_logged_once_per_id() {
    // id 12 and 13: no guest timer, so each kill is forwarded; three kills of 12 log one line, 13 its own
    CHECK(count_in_stderr([] { timeKillEvent(12); timeKillEvent(12); timeKillEvent(12); }, "timeKillEvent(12)") == 1);
    CHECK(count_in_stderr([] { timeKillEvent(12); timeKillEvent(13); }, "[winmm] timeKillEvent(") == 1);
}

int main() {
    if (guest_mem_init(0x80000000ull, 0) != 0) { std::fprintf(stderr, "FAIL guest_mem_init\n"); return 1; }
    winmm_kill_forwards();
    own_timer_not_forwarded();
    unknown_id_reports();
    kill_logged_once_per_id();
    if (g_fail) { std::fprintf(stderr, "test_winmm_forward: %d FAILED\n", g_fail); return 1; }
    std::printf("test_winmm_forward: ok\n");
    return 0;
}
