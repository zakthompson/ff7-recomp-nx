// ff7nx-bringup: the first Switch 2 NRO with graphics (M2 Task 11). nx_startup (logs, launch check, env.txt, crash
// readback), then bgfx's Vulkan renderer (OunceVK, statically linked) on nwindowGetDefault(), clearing the screen for
// a few seconds or until a button is pressed. Every step goes to sdmc:/ff7-recomp-nx/logs/nx.log.
// Built by tools/nx/build_switch2.sh --bringup into build/nx-bringup/ff7nx-bringup.nro. Task 14 extends it into the
// full console bring-up.
#include <bgfx/bgfx.h>
#include <cinttypes>
#include <cstdarg>
#include <cstdio>

#include <switch.h>

#include "nx_heap.h"
#include "nx_launch.h"
#include "nx_log.h"
#include "nx_startup.h"

// bgfx's Vulkan start-up trace (patches/bgfx/0004, extended to NX by 0011): in release builds the renderer's
// BX_TRACE lines and failed BX_WARN checks go to this in-memory buffer, not to the callback below.
extern "C" const char *ff7_bgfx_vk_trace();

namespace {

constexpr uint32_t kRunSeconds = 5;
constexpr uint32_t kReset = BGFX_RESET_VSYNC;
// One clear colour per second (RGBA), so a photo or a look at the screen shows frames are presented.
constexpr uint32_t kColours[] = {0x2050c0ff, 0xc03020ff, 0x20a040ff, 0xc0a020ff, 0x8020c0ff};

// bgfx's fatal errors to nx.log. A fatal error that is not a debug check ends the program through nx_fatal (logged,
// shown, heap restored) in place of bgfx's abort(), which would leave no trace. traceVargs is called only by a debug
// bgfx (BX_CONFIG_DEBUG=1); this release build's renderer traces are in ff7_bgfx_vk_trace() (log_vk_trace).
struct NxBgfxCallback final : bgfx::CallbackI {
    void fatal(const char *file, uint16_t line, bgfx::Fatal::Enum code, const char *str) override
    {
        nx_logf("bringup: bgfx FATAL 0x%08x at %s:%u: %s", (unsigned)code, file, (unsigned)line, str);
        if (code != bgfx::Fatal::DebugCheck) {
            char msg[256];
            snprintf(msg, sizeof msg, "bgfx fatal error 0x%08x: %s", (unsigned)code, str);
            nx_fatal(msg);
        }
    }
    void traceVargs(const char *file, uint16_t line, const char *format, va_list args) override
    {
        char text[1024];
        vsnprintf(text, sizeof text, format, args);
        nx_logf("bringup: bgfx %s:%u: %s", file, (unsigned)line, text);
    }
    void profilerBegin(const char *, uint32_t, const char *, uint16_t) override {}
    void profilerBeginLiteral(const char *, uint32_t, const char *, uint16_t) override {}
    void profilerEnd() override {}
    uint32_t cacheReadSize(uint64_t) override { return 0; }
    bool cacheRead(uint64_t, void *, uint32_t) override { return false; }
    void cacheWrite(uint64_t, const void *, uint32_t) override {}
    void screenShot(const char *, uint32_t, uint32_t, uint32_t, bgfx::TextureFormat::Enum, const void *, uint32_t,
                    bool) override {}
    void captureBegin(uint32_t, uint32_t, uint32_t, bgfx::TextureFormat::Enum, bool) override {}
    void captureEnd() override {}
    void captureFrame(const void *, uint32_t) override {}
};

NxBgfxCallback g_callback;

// The whole Vulkan start-up trace to nx.log, in one write.
void log_vk_trace(const char *why)
{
    const char *t = ff7_bgfx_vk_trace();
    if (!t || !*t) {
        nx_logf("bringup: bgfx Vulkan trace (%s): empty", why);
        return;
    }
    nx_logf("bringup: bgfx Vulkan trace (%s):\n%s", why, t);
}

// bgfx is running a renderer other than Vulkan (no fallback is asked for, but device loss can switch to Noop):
// the trace says why; then the program ends.
[[noreturn]] void fatal_not_vulkan(const char *when)
{
    nx_logf("bringup: %s: bgfx's renderer is %s, not Vulkan", when, bgfx::getRendererName(bgfx::getRendererType()));
    log_vk_trace(when);
    nx_heap_log_usage();
    nx_fatal("bgfx is not running Vulkan (OunceVK); see nx.log.");
}

void log_window(NWindow *nw, const char *when, uint32_t *w, uint32_t *h)
{
    const Result rc = nwindowGetDimensions(nw, w, h);
    u16 num = 0, den = 0;
    const Result rci = nwindowGetPresentInterval(nw, &num, &den);
    nx_logf("bringup: window %s: nwindowGetDimensions rc=0x%x %ux%u; present interval rc=0x%x %u/%u s", when,
            (unsigned)rc, (unsigned)*w, (unsigned)*h, (unsigned)rci, (unsigned)num, (unsigned)den);
}

}  // namespace

int main(int argc, char **argv)
{
    (void)argc, (void)argv;
    nx_startup();
    nx_logf("bringup: start (bgfx Vulkan clear, %u s or until a button)", kRunSeconds);

    NWindow *nw = nwindowGetDefault();
    nx_logf("bringup: nwindowGetDefault() = %p, valid %d", (void *)nw, nw ? (int)nwindowIsValid(nw) : 0);
    if (!nw) nx_fatal("No default window (nwindowGetDefault returned NULL).");
    Result rc = nwindowSetModeDimensions(nw, 0, 0, 0, 0);
    nx_logf("bringup: nwindowSetModeDimensions(0x0 handheld, 0x0 docked) rc=0x%x", (unsigned)rc);
    rc = nwindowSetFrameRates(nw, 60, 60, true);
    nx_logf("bringup: nwindowSetFrameRates(60 at 120 Hz, 60 at 60 Hz, vrr) rc=0x%x", (unsigned)rc);
    uint32_t width = 0, height = 0;
    log_window(nw, "before bgfx", &width, &height);
    if (width == 0 || height == 0) {
        width = 1920, height = 1080;
        nx_logf("bringup: the window reports no size; using %ux%u", (unsigned)width, (unsigned)height);
    }

    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    PadState pad;
    padInitializeDefault(&pad);

    // Single-threaded bgfx: renderFrame before init makes the calling thread the render thread.
    const bgfx::RenderFrame::Enum rf = bgfx::renderFrame();
    nx_logf("bringup: bgfx::renderFrame() before init = %d (single-threaded)", (int)rf);

    bgfx::Init init;
    init.type = bgfx::RendererType::Vulkan;
    init.swapChain.nwh = nw;
    init.swapChain.width = width;
    init.swapChain.height = height;
    init.reset = kReset;
    init.callback = &g_callback;
    init.fallback = false;   // a Vulkan failure must fail init, not quietly give the Noop renderer
    nx_logf("bringup: bgfx::init(Vulkan, no fallback, nwh %p, %ux%u, reset 0x%x)", (void *)nw, (unsigned)width, (unsigned)height,
            (unsigned)kReset);
    const u64 freq = armGetSystemTickFreq();
    const u64 t_init = armGetSystemTick();
    if (!bgfx::init(init)) {
        nx_logf("bringup: bgfx::init failed after %" PRIu64 " ms", (armGetSystemTick() - t_init) * 1000 / freq);
        log_vk_trace("bgfx::init failed");
        nx_heap_log_usage();
        nx_fatal("bgfx::init (Vulkan on OunceVK) failed; see nx.log.");
    }
    if (bgfx::getRendererType() != bgfx::RendererType::Vulkan) fatal_not_vulkan("after bgfx::init");
    log_vk_trace("bgfx::init ok");
    const bgfx::Caps *caps = bgfx::getCaps();
    nx_logf("bringup: bgfx::init ok in %" PRIu64 " ms: renderer %s, vendor 0x%04x device 0x%04x, %u GPU(s), "
            "homogeneousDepth %d, originBottomLeft %d, maxTextureSize %u",
            (armGetSystemTick() - t_init) * 1000 / freq, bgfx::getRendererName(bgfx::getRendererType()),
            (unsigned)caps->vendorId, (unsigned)caps->deviceId, (unsigned)caps->numGPUs, (int)caps->homogeneousDepth,
            (int)caps->originBottomLeft, (unsigned)caps->limits.maxTextureSize);
    nx_heap_log_usage();

    bgfx::setViewRect(0, 0, 0, bgfx::BackbufferRatio::Equal);
    const u64 t0 = armGetSystemTick();
    u64 t_sec = t0;
    uint32_t frames = 0, frames_sec = 0, second = 0;
    const char *why = "time up";
    for (;;) {
        if (!appletMainLoop()) {
            why = "the system asked the program to exit";
            break;
        }
        padUpdate(&pad);
        const u64 down = padGetButtonsDown(&pad);
        if (down) {
            nx_logf("bringup: buttons 0x%" PRIx64 " pressed", (uint64_t)down);
            why = "a button was pressed";
            break;
        }
        uint32_t w = 0, h = 0;
        if (R_SUCCEEDED(nwindowGetDimensions(nw, &w, &h)) && w && h && (w != width || h != height)) {
            nx_logf("bringup: window size %ux%u -> %ux%u: bgfx::reset", (unsigned)width, (unsigned)height,
                    (unsigned)w, (unsigned)h);
            width = w, height = h;
            bgfx::SwapChain sc;   // neutral fields keep their value; only the size changes
            sc.width = width;
            sc.height = height;
            bgfx::reset(kReset, &sc);
        }
        bgfx::setViewClear(0, BGFX_CLEAR_COLOR | BGFX_CLEAR_DEPTH, kColours[second % (sizeof kColours / sizeof kColours[0])],
                           1.0f, 0);
        bgfx::touch(0);
        bgfx::frame();
        ++frames, ++frames_sec;

        const u64 now = armGetSystemTick();
        if (now - t_sec >= freq) {
            const bgfx::Stats *st = bgfx::getStats();
            nx_logf("bringup: second %u: renderer %s, %u frames, backbuffer %ux%u, gpu mem used %" PRId64 " of %" PRId64,
                    (unsigned)second, bgfx::getRendererName(bgfx::getRendererType()), (unsigned)frames_sec,
                    (unsigned)st->width, (unsigned)st->height, (int64_t)st->gpuMemoryUsed, (int64_t)st->gpuMemoryMax);
            if (bgfx::getRendererType() != bgfx::RendererType::Vulkan) fatal_not_vulkan("during the clear loop");
            frames_sec = 0;
            t_sec = now;
            ++second;
            if (second >= kRunSeconds) break;
        }
    }
    nx_logf("bringup: loop ended (%s): %u frames in %" PRIu64 " ms", why, (unsigned)frames,
            (armGetSystemTick() - t0) * 1000 / freq);
    nx_log_sync_game();

    bgfx::shutdown();
    nx_logf("bringup: bgfx::shutdown done");
    nx_heap_log_usage();
    nx_logf("bringup: exit 0");
    return 0;
}
