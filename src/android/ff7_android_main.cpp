// ff7_android_main.cpp - JNI glue for com.ff7recomp.GameActivity.
//
// The activity hands over its Surface (as an ANativeWindow, for bgfx/Vulkan) and the game
// folder; the lifted game then runs on its own thread via ff7_boot_and_run. stdout/stderr
// are copied to logcat (tag FF7Recomp) and to <files>/ff7.log so a run can be read back
// with adb even after the process is gone.
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <vector>
#include <android/log.h>
#include <android/native_window.h>
#include <android/native_window_jni.h>
#include <jni.h>
#include <pthread.h>
#include <unistd.h>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include "ff7_boot.h"
#include "ff7_pad_common.h"

namespace {

std::mutex g_win_lock;
std::condition_variable g_win_cv;
ANativeWindow *g_window;
int g_width, g_height;
ANativeWindow *g_companion;         // the Thor's bottom screen, if any
int g_cwidth, g_cheight;

// A window the app replaced (its surface was destroyed: the device went to sleep, the app
// went to the background) can still be bgfx's: its Vulkan swap chain re-creates a lost
// surface from the same window. Releasing it at once freed it under bgfx, which crashed in
// libvulkan on the next frame (GitHub #26). Replaced windows are kept until the renderer has
// moved to the new one and a few frames have passed.
struct Retired { ANativeWindow *win; unsigned long frame; };
std::vector<Retired> g_retired;
unsigned long g_frames;             // the renderer's frames (ff7_platform_frame_window)
bool g_renderer_live;               // the renderer draws into g_window
bool g_parked;                      // the game waits for a surface

void retire_locked(ANativeWindow *w) {
    if (w) g_retired.push_back({ w, g_frames });
}

void release_retired_locked() {
    for (size_t i = 0; i < g_retired.size();) {
        if (g_frames - g_retired[i].frame >= 8) {
            ANativeWindow_release(g_retired[i].win);
            g_retired[i] = g_retired.back();
            g_retired.pop_back();
        } else {
            i++;
        }
    }
}

std::string g_game_dir;
FILE *g_logfile;

// stdout+stderr -> pipe -> logcat + file, one line at a time.
void *log_pump(void *arg) {
    int fd = static_cast<int>(reinterpret_cast<intptr_t>(arg));
    char buf[4096];
    std::string line;
    ssize_t n;
    while ((n = read(fd, buf, sizeof buf)) > 0) {
        for (ssize_t i = 0; i < n; i++) {
            if (buf[i] == '\n') {
                __android_log_write(ANDROID_LOG_INFO, "FF7Recomp", line.c_str());
                if (g_logfile) { std::fputs(line.c_str(), g_logfile); std::fputc('\n', g_logfile); }
                line.clear();
            } else {
                line.push_back(buf[i]);
            }
        }
        // once per read, not per line: nearly two thousand lines come at once with some mods' hext
        // files, and each write is a round trip to an SD card (issue #76)
        if (g_logfile) std::fflush(g_logfile);
    }
    return nullptr;
}

void redirect_output(const std::string &log_dir) {
    // the run before stays as ff7.prev.log: a crash's log survives pressing Play again
    // (Report a problem packs both)
    std::rename((log_dir + "/ff7.log").c_str(), (log_dir + "/ff7.prev.log").c_str());
    g_logfile = std::fopen((log_dir + "/ff7.log").c_str(), "w");
    int fds[2];
    if (pipe(fds) != 0) return;
    dup2(fds[1], STDOUT_FILENO);
    dup2(fds[1], STDERR_FILENO);
    setvbuf(stdout, nullptr, _IOLBF, 0);
    setvbuf(stderr, nullptr, _IONBF, 0);
    pthread_t t;
    pthread_create(&t, nullptr, log_pump, reinterpret_cast<void *>(static_cast<intptr_t>(fds[0])));
    pthread_detach(t);
}

void *game_thread(void *) {
    int rc = ff7_boot_and_run(g_game_dir.c_str());
    std::fprintf(stderr, "[ff7] game thread finished with %d\n", rc);
    // The game owns this process (":game"): when it ends, so does the process, and Android
    // shows the launcher again. Give the log pump a moment to write the last lines.
    std::fflush(stderr);
    usleep(300000);
    _exit(0);
}

}  // namespace

extern "C" void *ff7_platform_window(int *width, int *height) {
    std::lock_guard<std::mutex> lk(g_win_lock);
    if (width) *width = g_width;
    if (height) *height = g_height;
    return g_window;
}

// Audio while the game is paused for want of a surface (src/hle/ff7_dsound.c, FFNx's audio).
extern "C" void ff7_dsound_suspend(int on) __attribute__((weak));
extern "C" void ff7r_ffnx_audio_suspend(int on) __attribute__((weak));

// The renderer, once a frame before presenting (FFNx's Renderer::draw): returns the window
// to draw into. While the app has no surface (asleep, in the background) the game waits
// here, silent, and goes on where it was when a surface comes back (GitHub #26).
extern "C" void *ff7_platform_frame_window(void) {
    std::unique_lock<std::mutex> lk(g_win_lock);
    g_renderer_live = true;
    g_frames++;
    release_retired_locked();
    if (!g_window) {
        g_parked = true;
        g_win_cv.notify_all();
        std::fprintf(stderr, "[ff7] no surface (asleep or in the background): game paused\n");
        if (ff7_dsound_suspend) ff7_dsound_suspend(1);
        if (ff7r_ffnx_audio_suspend) ff7r_ffnx_audio_suspend(1);
        g_win_cv.wait(lk, [] { return g_window != nullptr; });
        if (ff7r_ffnx_audio_suspend) ff7r_ffnx_audio_suspend(0);
        if (ff7_dsound_suspend) ff7_dsound_suspend(0);
        g_parked = false;
        std::fprintf(stderr, "[ff7] surface back (%dx%d): game resumed\n", g_width, g_height);
    }
    return g_window;
}

extern "C" void *ff7_platform_companion_window(int *width, int *height) {
    std::lock_guard<std::mutex> lk(g_win_lock);
    if (width) *width = g_cwidth;
    if (height) *height = g_cheight;
    return g_companion;
}

// ---- controls: GameActivity folds key and motion events into one XInput-style pad.
namespace {
std::mutex g_pad_lock;
ff7_pad_state g_pad{};

// Leave the game (GameActivity: Select+Start held, then Leave): WM_CLOSE to its window on
// the game thread, the way the window's close button ends it on Windows.
std::atomic<bool> g_quit{ false };
}

extern "C" void hle_post_message(uint32_t hwnd, uint32_t message, uint32_t wParam, uint32_t lParam);
extern "C" uint32_t hle_first_hwnd(void);

extern "C" void ff7_platform_pad_autofire(int on) { ff7_pad_set_autofire(on); }

extern "C" void ff7_platform_stats(int *heap_free_mb, int *heap_used_mb, int *threads) {   // the soak is not run on Android
    *heap_free_mb = *heap_used_mb = *threads = -1;
}

extern "C" int ff7_platform_pad_state(unsigned index, ff7_pad_state *out) {
    if (index != 0) return 0;          // the Thor's built-in controls (and any paired pad) are pad 0
    std::lock_guard<std::mutex> lk(g_pad_lock);
    *out = g_pad;
    // the game's button mapping, save-state combos, autofire, injected presses and Customize's
    // waits: src/host/ff7_pad_common.c, shared with the Switch
    ff7_pad_finish(out, 0);
    if (g_quit.exchange(false)) {
        const uint32_t hwnd = hle_first_hwnd();
        std::fprintf(stderr, "[ff7] leaving the game: WM_CLOSE to window 0x%X\n", hwnd);
        if (hwnd) hle_post_message(hwnd, 0x0010u /* WM_CLOSE */, 0, 0);
    }
    return 1;
}

extern "C" JNIEXPORT void JNICALL
Java_com_ff7recomp_GameActivity_nativeQuit(JNIEnv *, jclass) {
    g_quit.store(true);
}

extern "C" void ff7_platform_pad_inject(unsigned short buttons) {
    ff7_pad_set_inject(buttons);
}

extern "C" int ff7_platform_pad_buttons(void) {
    std::lock_guard<std::mutex> lk(g_pad_lock);
    return g_pad.buttons;
}

extern "C" void ff7_platform_pad_rumble(unsigned, unsigned short, unsigned short) {}

// Rumble (src/ffnx_port/rumble.cpp): the game thread posts the latest request, GameActivity's
// rumble thread waits for it in nativeRumbleWait and drives the vibrator. Only the newest
// request matters, so a new one replaces one not yet taken.
namespace {
std::mutex g_rumble_lock;
std::condition_variable g_rumble_cv;
bool g_rumble_pending;
int g_rumble_amp, g_rumble_ms;
}

extern "C" void ff7_platform_rumble(int amplitude, int ms) {
    {
        std::lock_guard<std::mutex> lk(g_rumble_lock);
        g_rumble_amp = amplitude;
        g_rumble_ms = ms;
        g_rumble_pending = true;
    }
    g_rumble_cv.notify_one();
}

// The next request as (ms << 8) | amplitude (amplitude 0: stop), or -1 after timeout_ms
// without one (the thread checks whether it should go on).
extern "C" JNIEXPORT jint JNICALL
Java_com_ff7recomp_GameActivity_nativeRumbleWait(JNIEnv *, jclass, jint timeout_ms) {
    std::unique_lock<std::mutex> lk(g_rumble_lock);
    if (!g_rumble_cv.wait_for(lk, std::chrono::milliseconds(timeout_ms), [] { return g_rumble_pending; })) return -1;
    g_rumble_pending = false;
    return (jint)((g_rumble_ms << 8) | (g_rumble_amp & 0xFF));
}

// No physical keyboard path yet: the game's DirectInput keyboard sees nothing pressed and
// FFNx drives FF7's controls from the pad.
extern "C" int ff7_platform_keyboard_state(unsigned char keys[256]) {
    std::memset(keys, 0, 256);
    return 0;
}

extern "C" JNIEXPORT void JNICALL
Java_com_ff7recomp_GameActivity_nativePad(JNIEnv *, jclass, jint buttons, jint lt, jint rt,
                                          jint lx, jint ly, jint rx, jint ry) {
    std::lock_guard<std::mutex> lk(g_pad_lock);
    g_pad.buttons = (unsigned short)buttons;
    g_pad.left_trigger = (unsigned char)lt;
    g_pad.right_trigger = (unsigned char)rt;
    g_pad.lx = (short)lx; g_pad.ly = (short)ly;
    g_pad.rx = (short)rx; g_pad.ry = (short)ry;
}

extern "C" JNIEXPORT void JNICALL
Java_com_ff7recomp_GameActivity_nativeSetCompanionSurface(JNIEnv *env, jclass, jobject surface, jint w, jint h) {
    std::lock_guard<std::mutex> lk(g_win_lock);
    retire_locked(g_companion);         // bgfx may still hold it: released a few frames later
    g_companion = surface ? ANativeWindow_fromSurface(env, surface) : nullptr;
    g_cwidth = w;
    g_cheight = h;
}

extern "C" JNIEXPORT void JNICALL
Java_com_ff7recomp_GameActivity_nativeSetSurface(JNIEnv *env, jclass, jobject surface, jint w, jint h) {
    std::unique_lock<std::mutex> lk(g_win_lock);
    retire_locked(g_window);            // bgfx may still hold it: released a few frames later
    g_window = surface ? ANativeWindow_fromSurface(env, surface) : nullptr;
    g_width = w;
    g_height = h;
    g_win_cv.notify_all();
    // The surface is going away (surfaceDestroyed): give the game a moment to finish its frame
    // and stop at ff7_platform_frame_window, so it does not present into a destroyed surface.
    // Not forever: a game busy elsewhere (loading) parks at its next frame.
    if (!g_window && g_renderer_live)
        g_win_cv.wait_for(lk, std::chrono::milliseconds(500), [] { return g_parked || g_window != nullptr; });
}

extern "C" JNIEXPORT void JNICALL
Java_com_ff7recomp_GameActivity_nativeStart(JNIEnv *env, jclass, jstring game_dir, jstring log_dir) {
    // Once per process: if Android recreates GameActivity while the game runs (a display-size or
    // font-scale change, ...), the new activity only hands the running game its new surface
    // (nativeSetSurface); a second game thread would re-initialise the allocator under the
    // running game and then quit (GitHub #16).
    static std::atomic<bool> started{ false };
    if (started.exchange(true)) {
        std::fprintf(stderr, "[ff7] nativeStart again (activity recreated): the game keeps running\n");
        return;
    }
    const char *g = env->GetStringUTFChars(game_dir, nullptr);
    const char *l = env->GetStringUTFChars(log_dir, nullptr);
    g_game_dir = g;
    redirect_output(l);
    // Debug switches for the runtime (FF7_PATH_TRACE=1, FF7_TRACE_IMPORTS=1, ...): one
    // KEY=VALUE per line in files/env.txt (pushed with adb; absent normally).
    if (FILE *env = std::fopen((std::string(l) + "/env.txt").c_str(), "r")) {
        char line[256];
        while (std::fgets(line, sizeof line, env)) {
            line[std::strcspn(line, "\r\n")] = 0;
            char *eq = std::strchr(line, '=');
            if (!eq || line[0] == '#') continue;
            *eq = 0;
            setenv(line, eq + 1, 1);
            std::fprintf(stderr, "[ff7] env %s=%s\n", line, eq + 1);
        }
        std::fclose(env);
    }
    env->ReleaseStringUTFChars(game_dir, g);
    env->ReleaseStringUTFChars(log_dir, l);

    // The lifted game wants a deep stack (its own guest stack is separate, but the
    // native recursion of lifted calls is not): 64 MB.
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 64u << 20);
    pthread_t t;
    pthread_create(&t, &attr, game_thread, nullptr);
    pthread_detach(t);
}

// ---- the bottom screen's panels (src/ffnx_port/companion.cpp) ------------------------------
extern "C" int ff7_companion_json(char *out, int cap) __attribute__((weak));
extern "C" void ff7_companion_command(int cmd) __attribute__((weak));

extern "C" JNIEXPORT jstring JNICALL
Java_com_ff7recomp_CompanionView_nativeState(JNIEnv *env, jclass) {
    // the tabs' lists (items, materia, enemy details) make it a few KB; the UI thread and the
    // top screen's booster icons both call this
    static thread_local char buf[65536];
    if (!ff7_companion_json || ff7_companion_json(buf, sizeof buf) <= 0) std::snprintf(buf, sizeof buf, "{\"ready\":0}");
    return env->NewStringUTF(buf);
}

extern "C" JNIEXPORT void JNICALL
Java_com_ff7recomp_CompanionView_nativeCommand(JNIEnv *, jclass, jint cmd) {
    if (ff7_companion_command) ff7_companion_command(cmd);
}

// a short button press from the bottom screen (XInput bits), on top of the real pad
extern "C" JNIEXPORT void JNICALL
Java_com_ff7recomp_CompanionView_nativeTap(JNIEnv *, jclass, jint buttons) {
    ff7_platform_pad_inject((unsigned short)buttons);
}

// the bottom screen's battle windows (src/ffnx_port/companion_render.cpp)
extern "C" void ff7_companion_set_area(int top, int bottom) __attribute__((weak));
extern "C" void ff7_companion_battle_tap(float x, float y) __attribute__((weak));
extern "C" void ff7_companion_battle_back() __attribute__((weak));

extern "C" JNIEXPORT void JNICALL
Java_com_ff7recomp_CompanionView_nativeSetArea(JNIEnv *, jclass, jint top, jint bottom) {
    if (ff7_companion_set_area) ff7_companion_set_area(top, bottom);
}

extern "C" JNIEXPORT void JNICALL
Java_com_ff7recomp_CompanionView_nativeBattleTap(JNIEnv *, jclass, jfloat x, jfloat y) {
    if (ff7_companion_battle_tap) ff7_companion_battle_tap(x, y);
}

extern "C" JNIEXPORT void JNICALL
Java_com_ff7recomp_CompanionView_nativeBattleBack(JNIEnv *, jclass) {
    if (ff7_companion_battle_back) ff7_companion_battle_back();
}

// the touch battle menu (src/ffnx_port/battle_menu.cpp): steer the game's cursor to a tapped
// command (1), Change (2), Defend (3), list entry (4), target (5), or Back (6)
extern "C" void ff7_bm_tap(int kind, int a, int b) __attribute__((weak));

extern "C" JNIEXPORT void JNICALL
Java_com_ff7recomp_CompanionView_nativeBattleMenu(JNIEnv *, jclass, jint kind, jint a, jint b) {
    if (ff7_bm_tap) ff7_bm_tap(kind, a, b);
}

// the bottom screen drew the touch battle menu: the top screen leaves the game's windows off
extern "C" void ff7_companion_battle_menu_shown() __attribute__((weak));

extern "C" JNIEXPORT void JNICALL
Java_com_ff7recomp_CompanionView_nativeBattleMenuShown(JNIEnv *, jclass) {
    if (ff7_companion_battle_menu_shown) ff7_companion_battle_menu_shown();
}

// the game's pictures as the mods replace them (src/ffnx_port/companion_render.cpp, #79)
extern "C" int ff7_companion_art_path(const char *name, char *out, unsigned n) __attribute__((weak));
extern "C" bool ff7_companion_art_pixels(const char *path, std::vector<int> &out, int *w, int *h) __attribute__((weak));

extern "C" JNIEXPORT jstring JNICALL
Java_com_ff7recomp_CompanionView_nativeArtPath(JNIEnv *env, jclass, jstring name) {
    const char *n = env->GetStringUTFChars(name, nullptr);
    char buf[2048] = "";
    const bool hit = n && ff7_companion_art_path && ff7_companion_art_path(n, buf, sizeof buf);
    if (n) env->ReleaseStringUTFChars(name, n);
    return hit ? env->NewStringUTF(buf) : nullptr;
}

// width, height, then the pixels; null when it cannot be read
extern "C" JNIEXPORT jintArray JNICALL
Java_com_ff7recomp_CompanionView_nativeArtPixels(JNIEnv *env, jclass, jstring path) {
    const char *p = env->GetStringUTFChars(path, nullptr);
    std::vector<int> px;
    int wh[2] = { 0, 0 };
    const bool ok = p && ff7_companion_art_pixels && ff7_companion_art_pixels(p, px, &wh[0], &wh[1]);
    if (p) env->ReleaseStringUTFChars(path, p);
    if (!ok) return nullptr;
    jintArray a = env->NewIntArray((jsize)px.size() + 2);
    if (!a) return nullptr;
    env->SetIntArrayRegion(a, 0, 2, wh);
    env->SetIntArrayRegion(a, 2, (jsize)px.size(), px.data());
    return a;
}
