// test_winmm_forward.cpp - timeKillEvent (src/ffnx_port/win32_compat.cpp, FFNx's view) with an id the
// FFNx table does not own is forwarded to the guest's multimedia timers (src/hle/ff7_winmm.c): FFNx's
// sfx.cpp kills the game's own sfx timer through it, and before the forward that was a silent no-op.
//   winmm_kill_forwards       a guest timer made through ff7_winmm is killed by timeKillEvent
//   own_timer_not_forwarded   a timer FFNx made itself is killed in win32_compat; a guest timer with the
//                             same number as nothing is untouched
//   unknown_id_reports        an id nobody owns reports failure (not success)
//   kill_logged_once_per_id   the forward's "[winmm] timeKillEvent(N)" line is logged once per timer id
//   teardown_releases_open_movie   ff7_ffnx_teardown (M4a, Q-M4a-4) releases a movie still open, with the game's own
//                             release, before FFNx's cleanup, and says so; with none open it releases nothing
//   writes_mapped_as_writes   FFNx's fopen that may write, and its delete, ask for a path that can be written
// Host test: win32_compat.cpp and ff7_winmm.c are compiled for real (tools/test_ffnx_abi.sh); the
// symbols they need from the rest of the port are stubbed below.
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>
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
static int g_map_r, g_map_w;                          // the mappings asked for: to read, to write
const char *hle_host_path(const char *p, char *, unsigned) { g_map_r++; return p; }
const char *hle_host_path_write(const char *p, char *, unsigned) { g_map_w++; return p; }
FILE *ffnx_fopen(const char *path, const char *mode);
void ff7_files_read_buffer(FILE *, const char *) {}   // src/hle/ff7_files.c (ffnx_fopen's read buffer)
int ff7_probe_skip(const char *) { return 0; }        // src/hle/ff7_probe_skip.c (ffnx_fopen/stat/access)
void ff7_probe_skip_written(const char *) {}
int ff7_host_path_absent(const char *) { return 0; }  // src/hle/ff7_paths.c (the path index's "missing", after the mapping)
int ff7_pathindex_lookup(const char *) { return 0; }  // src/hle/ff7_path_index.c (the writes' notes)
void ff7_pathindex_note(const char *, int) {}
void ff7_pathindex_note_moved(const char *, const char *, int) {}
}
struct game_obj;
// A fake movie player: ff7r_movie_open (patches/ffnx nx-0014) names the open movie until ff7_release_movie_objects;
// the order of the release and the cleanup is recorded.
static const char *g_movie;                 // the open movie, or nullptr
static char g_calls[8];                     // 'r' release, 'c' cleanup, in order
static void called(char c) { size_t n = std::strlen(g_calls); if (n + 1 < sizeof g_calls) g_calls[n] = c; }
extern "C++" const char *ff7r_movie_open() { return g_movie; }
extern "C++" void ff7_release_movie_objects() { called('r'); g_movie = nullptr; }
extern "C++" void common_cleanup(struct game_obj *) { called('c'); }
extern "C" void ff7_ffnx_teardown(void);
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

static void writes_mapped_as_writes() {
    char path[] = "/tmp/ff7_winmm_mapXXXXXX";
    const int fd = mkstemp(path);
    if (fd >= 0) close(fd);
    g_map_r = g_map_w = 0;
    for (const char *mode : { "rb", "r" }) if (FILE *f = ffnx_fopen(path, mode)) fclose(f);
    CHECK(g_map_r == 2 && g_map_w == 0);
    for (const char *mode : { "wb", "w+b", "r+b", "rb+", "ab" }) if (FILE *f = ffnx_fopen(path, mode)) fclose(f);
    CHECK(g_map_r == 2 && g_map_w == 5);
    CHECK(DeleteFileA(path) && g_map_r == 2 && g_map_w == 6);
}

static void teardown_releases_open_movie() {
    // none open: nothing released, nothing said
    g_movie = nullptr; g_calls[0] = 0;
    CHECK(count_in_stderr([] { ff7_ffnx_teardown(); }, "a movie was still open") == 0);
    CHECK(std::strcmp(g_calls, "c") == 0);
    // one open (a state loaded during a movie, or Quit during one): released first, then the cleanup
    g_movie = "C:\\FF7\\data\\movies\\opening.avi"; g_calls[0] = 0;
    CHECK(count_in_stderr([] { ff7_ffnx_teardown(); },
                          "[ffnx] teardown: a movie was still open (C:\\FF7\\data\\movies\\opening.avi): released (its decoder threads joined)") == 1);
    CHECK(std::strcmp(g_calls, "rc") == 0);
    CHECK(g_movie == nullptr);
}

int main() {
    if (guest_mem_init(0x80000000ull, 0) != 0) { std::fprintf(stderr, "FAIL guest_mem_init\n"); return 1; }
    winmm_kill_forwards();
    own_timer_not_forwarded();
    unknown_id_reports();
    kill_logged_once_per_id();
    writes_mapped_as_writes();
    teardown_releases_open_movie();
    if (g_fail) { std::fprintf(stderr, "test_winmm_forward: %d FAILED\n", g_fail); return 1; }
    std::printf("test_winmm_forward: ok\n");
    return 0;
}
