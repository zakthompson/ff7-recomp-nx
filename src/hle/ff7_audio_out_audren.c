/*
 * ff7_audio_out_audren.c - ff7_audio_out.h on Switch 2: audren (opened through aud:u by libounce),
 * 48 kHz, one s16 stereo voice fed from 4 wave buffers of 480 frames (10 ms each, 40 ms queued),
 * the sequence of the platform map's section 2 (Moonlight's AudrenAudioRenderer).
 *
 * audren has no callback: a feeder thread (priority 0x2B, core 2 when the process may use it, else
 * the default core, logged) wakes each audren frame (5 ms), refills every played wave buffer with
 * every source (ff7_audio_out_mix.c: the DirectSound mix and FFNx's SoLoud on its null driver),
 * converts to s16 and queues it. ff7_audio_out_pause stops the voice (its queued buffers are
 * dropped) and stops calling the sources; resume restarts the voice and the feeder refills it.
 * The driver is not thread safe: g_lock guards it between the feeder, pause and close.
 *
 * Every failure is logged with its result code (stderr: ff7.log on the console, src/nx/nx_log.c).
 * A gap in the sound is counted by time (ff7_audio_gap.h). The feeder's own lines (refused wave buffers, underruns, update failures)
 * are rate-limited (the first 5, then every 500th) and written after g_lock is released.
 *
 * Teardown: a normal exit (the game thread returns, nx_main returns, exit()) hands the heap back to
 * the loader and the process lives on, so open registers ff7_audio_out_close with atexit. It runs
 * before the heap restore and the static destructors (both registered earlier): the feeder is
 * stopped and joined first, then the voice, the driver and audren are closed and the mempool freed.
 * svcExitProcess (M2-R22) skips it; the OS reclaims everything there.
 *
 * PROVISIONAL (console check Q-M3-7, docs/NX_CONSOLE_QUEUE.md): the Horizon-only hardening below cannot run on the Mac.
 *   - the feeder waits for audren's frame event in 100 ms slices (ff7_audio_wait.h) and checks g_quit after each timed-out
 *     slice, so a renderer that stops signalling cannot hold the teardown up (audrenWaitFrame has no timeout);
 *   - the output is opened at startup (ff7_dsound_open_output, ff7_boot.c), not at the guest's DirectSoundCreate;
 *   - the soft limiter on the sum (ff7_audio_out_mix.c).
 * Q-M3-7 confirms title music + cursor SFX do not crackle, audio survives HOME / sleep, and nx.log has no timeout lines at rest.
 */
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <switch.h>
#include "ff7_audio_gap.h"
#include "ff7_audio_out_mix.h"
#include "ff7_trail.h"
#include "ff7_audio_wait.h"
#include "../host/ff7_perf.h"

#define AR_RATE    48000
#define AR_FRAMES  480                    /* per wave buffer: 10 ms */
#define AR_NBUF    4                      /* 40 ms queued */
#define FEED_PRIO  0x2B
#define FEED_CORE  2
#define FEED_STACK (128u * 1024)

static const AudioRendererConfig g_cfg = {
    .output_rate = AudioRendererOutputRate_48kHz, .num_voices = 24, .num_effects = 0,
    .num_sinks = 1, .num_mix_objs = 1, .num_mix_buffers = 2,
};
static const u8 g_sink_ch[2] = { 0, 1 };

static AudioDriver g_drv;
static Mutex g_lock;                      /* g_drv, g_wb, g_paused, g_refill_expected (zero is unlocked) */
static s16 *g_pool;                       /* AR_NBUF * AR_FRAMES stereo s16, AUDREN_MEMPOOL_ALIGNMENT */
static size_t g_pool_sz;
static AudioDriverWaveBuf g_wb[AR_NBUF];
static float g_mixbuf[AR_FRAMES * 2], g_scratch[AR_FRAMES * 2];
static Thread g_thread;
static int g_open, g_paused, g_quit, g_atexit;
static int g_refill_expected;              /* after a resume every buffer is Done: not an underrun */
static unsigned g_underruns, g_update_fails, g_refusals;   /* under g_lock */
static ff7_audio_gap g_gap;                /* under g_lock: how long the queued buffers last (system ticks) */

/* the feeder's rate limit: the first 5, then every 500th */
static int log_due(unsigned n) { return n != 0 && (n <= 5 || n % 500 == 0); }

/* every source into wave buffer i, queued; 0 when the driver refused it (under g_lock, no logging) */
static int fill(int i) {
    s16 *pcm = g_pool + (size_t)i * AR_FRAMES * 2;
    FF7R_PERF_T0(t0);   /* FF7_PERF: the mix of one 10 ms block (voices and music decode run inside it) */
    ff7_audio_mix_all(g_mixbuf, g_scratch, AR_FRAMES);
    FF7R_PERF(ff7r_perf_audio_mix(t0));
    ff7_audio_f32_to_s16(g_mixbuf, pcm, (size_t)AR_FRAMES * 2);
    armDCacheFlush(pcm, (size_t)AR_FRAMES * 2 * sizeof(s16));
    return audrvVoiceAddWaveBuf(&g_drv, 0, &g_wb[i]) ? 1 : 0;
}

/* the frame wait, in slices (ff7_audio_wait.h): audren's frame event, 100 ms at a time */
static int wait_slice(void *ctx, uint64_t timeout_ns, uint32_t *rc) {
    (void)ctx;
    const Result r = eventWait(audrenGetFrameEvent(), timeout_ns);
    if (R_SUCCEEDED(r)) return 0;
    if (R_VALUE(r) == KERNELRESULT(TimedOut)) return 1;
    *rc = (uint32_t)r;
    return -1;
}
static int quit_seen(void *ctx) { (void)ctx; return __atomic_load_n(&g_quit, __ATOMIC_ACQUIRE); }
static unsigned g_stall_events, g_wait_timeouts, g_wait_fails;   /* feeder thread only */
/* the first timed-out slice of a stall, said at once (a stall that never ends still shows); not under g_lock */
static void stall_begins(void *ctx) {
    (void)ctx;
    if (log_due(g_stall_events + 1))
        fprintf(stderr, "[audio] audren: no frame event for %llu ms: stall %u begins (the first 5, then every 500th, are logged)\n",
                (unsigned long long)(FF7_AUDIO_WAIT_SLICE_NS / 1000000ull), g_stall_events + 1);
}

static void feeder(void *arg) {
    (void)arg;
    for (;;) {
        ff7_trail_name("audio feeder");   /* each pass: the trail may come on after the feeder starts */
        /* what to say, decided under the lock, said after it */
        Result urc = 0;
        unsigned upd = 0, refused = 0, under = 0, drops = 0;
        uint64_t dry = 0;
        int refused_id = -1;
        ff7_trail_begin("audio:feed", 0);   /* FF7_TRAIL: the feeder's update and mix, then its wait */
        mutexLock(&g_lock);
        const int quit = g_quit;
        FF7R_PERF(ff7r_perf_beat_mixer());   /* a round, paused or not: what stands still is a round that does not end */
        if (!quit && !g_paused) {
            urc = audrvUpdate(&g_drv);
            if (R_FAILED(urc)) upd = ++g_update_fails;
            int refilled = 0, played = 0, queued = 0;
            const uint64_t block = armGetSystemTickFreq() * AR_FRAMES / AR_RATE;
            for (int i = 0; i < AR_NBUF; i++)
                played += g_wb[i].state == AudioDriverWaveBufState_Free || g_wb[i].state == AudioDriverWaveBufState_Done;
            ff7_audio_gap_look(&g_gap, armGetSystemTick(), AR_NBUF - played, block);
            for (int i = 0; i < AR_NBUF; i++) {
                const AudioDriverWaveBufState st = g_wb[i].state;
                if (st != AudioDriverWaveBufState_Free && st != AudioDriverWaveBufState_Done) continue;
                ff7_trail_begin("audio:fill", (uint32_t)i);
                if (fill(i)) queued++;
                else { refused = ++g_refusals; refused_id = i; }
                ff7_trail_end();
                refilled++;
            }
            dry = ff7_audio_gap_queued(&g_gap, armGetSystemTick(), queued, block);
            if (refilled == AR_NBUF && g_refill_expected) g_refill_expected = 0;
            else if (refilled == AR_NBUF || dry) {   /* the new buffers come after the last one ended: the voice ran dry */
                under = ++g_underruns;
                FF7R_PERF(ff7r_perf_audio_underrun());
                drops = (unsigned)audrvVoiceGetVoiceDropsCount(&g_drv, 0);
            }
            if (refilled) audrvUpdate(&g_drv);
        }
        mutexUnlock(&g_lock);
        ff7_trail_end();
        if (quit) break;
        ff7_audio_mix_limiter_report();   /* after the unlock: it prints */
        if (log_due(upd))
            fprintf(stderr, "[audio] audren: audrvUpdate failed 0x%x (failure %u; the first 5, then every 500th, are logged)\n", (unsigned)urc, upd);
        if (log_due(refused))
            fprintf(stderr, "[audio] audren: audrvVoiceAddWaveBuf(%d) refused (refusal %u; the first 5, then every 500th, are logged)\n", refused_id, refused);
        if (log_due(under))
            fprintf(stderr, "[audio] audren: underrun %u (no sound for %llu ms at least; voice drops %u; the first 5, then every 500th, are logged)\n",
                    under, (unsigned long long)(armTicksToNs(dry) / 1000000), drops);
        unsigned slices = 0;
        uint32_t wrc = 0;
        ff7_trail_begin("audio:wait", 0);
        const int w = ff7_audio_wait_frame(wait_slice, quit_seen, stall_begins, NULL, &slices, &wrc);
        ff7_trail_end();
        if (slices) {
            /* at rest a frame arrives every 5 ms: a timed-out slice means audren stopped signalling (Q-M3-7).
             * Rate-limited by stall events, not slices (a 1 s stall is 10 slices). */
            g_wait_timeouts += slices;
            if (log_due(++g_stall_events))
                fprintf(stderr, "[audio] audren: stall %u ended: no frame event for %u x %llu ms (total %u timed-out slices; the first 5, then every 500th, stalls are logged)\n",
                        g_stall_events, slices, (unsigned long long)(FF7_AUDIO_WAIT_SLICE_NS / 1000000ull), g_wait_timeouts);
        }
        if (w == FF7_AUDIO_WAIT_QUIT) break;
        if (w == FF7_AUDIO_WAIT_FAILED) {
            if (log_due(++g_wait_fails))
                fprintf(stderr, "[audio] audren: frame wait failed 0x%x (failure %u; the first 5, then every 500th, are logged); retrying in 5 ms\n", (unsigned)wrc, g_wait_fails);
            svcSleepThread(5ull * 1000 * 1000);
        }
    }
}

static void fail_cleanup(int created, int initialized) {
    if (created) audrvClose(&g_drv);
    if (initialized) audrenExit();
    free(g_pool);
    g_pool = NULL;
}

int ff7_audio_out_open(int rate, ff7_audio_mix_fn mix) {
    if (g_open) return 0;
    if (!mix) return -1;
    if (rate != AR_RATE) {
        fprintf(stderr, "[audio] audren: the output runs at %d Hz only, asked for %d Hz: not opened\n", AR_RATE, rate);
        return -1;
    }
    g_pool_sz = ((size_t)AR_NBUF * AR_FRAMES * 2 * sizeof(s16) + (AUDREN_MEMPOOL_ALIGNMENT - 1)) & ~(size_t)(AUDREN_MEMPOOL_ALIGNMENT - 1);
    g_pool = memalign(AUDREN_MEMPOOL_ALIGNMENT, g_pool_sz);
    if (!g_pool) { fprintf(stderr, "[audio] audren: no memory for the %zu-byte mempool\n", g_pool_sz); return -1; }
    memset(g_pool, 0, g_pool_sz);
    armDCacheFlush(g_pool, g_pool_sz);

    Result rc = audrenInitialize(&g_cfg);
    if (R_FAILED(rc)) { fprintf(stderr, "[audio] audren: audrenInitialize failed 0x%x\n", (unsigned)rc); fail_cleanup(0, 0); return -1; }
    rc = audrvCreate(&g_drv, &g_cfg, 2);
    if (R_FAILED(rc)) { fprintf(stderr, "[audio] audren: audrvCreate failed 0x%x\n", (unsigned)rc); fail_cleanup(0, 1); return -1; }
    const int mp = audrvMemPoolAdd(&g_drv, g_pool, g_pool_sz);
    if (mp < 0 || !audrvMemPoolAttach(&g_drv, mp)) {
        fprintf(stderr, "[audio] audren: mempool add/attach failed (id %d)\n", mp); fail_cleanup(1, 1); return -1;
    }
    const int sink = audrvDeviceSinkAdd(&g_drv, AUDREN_DEFAULT_DEVICE_NAME, 2, g_sink_ch);
    if (sink < 0) { fprintf(stderr, "[audio] audren: audrvDeviceSinkAdd(%s) failed (%d)\n", AUDREN_DEFAULT_DEVICE_NAME, sink); fail_cleanup(1, 1); return -1; }
    /* the mempool and sink reach the renderer before it starts (libnx's audren-simple sample does this) */
    rc = audrvUpdate(&g_drv);
    fprintf(stderr, "[audio] audren: audrvUpdate before start: 0x%x%s\n", (unsigned)rc, R_FAILED(rc) ? " (FAILED; starting anyway)" : "");
    rc = audrenStartAudioRenderer();
    if (R_FAILED(rc)) { fprintf(stderr, "[audio] audren: audrenStartAudioRenderer failed 0x%x\n", (unsigned)rc); fail_cleanup(1, 1); return -1; }
    if (!audrvVoiceInit(&g_drv, 0, 2, PcmFormat_Int16, AR_RATE)) {
        fprintf(stderr, "[audio] audren: audrvVoiceInit(2 ch, s16, %d Hz) failed\n", AR_RATE); fail_cleanup(1, 1); return -1;
    }
    audrvVoiceSetDestinationMix(&g_drv, 0, AUDREN_FINAL_MIX_ID);
    audrvVoiceSetMixFactor(&g_drv, 0, 1.0f, 0, 0);
    audrvVoiceSetMixFactor(&g_drv, 0, 0.0f, 0, 1);
    audrvVoiceSetMixFactor(&g_drv, 0, 0.0f, 1, 0);
    audrvVoiceSetMixFactor(&g_drv, 0, 1.0f, 1, 1);
    for (int i = 0; i < AR_NBUF; i++) {
        memset(&g_wb[i], 0, sizeof g_wb[i]);
        g_wb[i].data_raw = g_pool;
        g_wb[i].size = g_pool_sz;
        g_wb[i].start_sample_offset = i * AR_FRAMES;
        g_wb[i].end_sample_offset = (i + 1) * AR_FRAMES;
    }

    ff7_audio_mix_set_primary(mix);
    /* 40 ms of pre-roll (the sources' first blocks), then the voice starts; paused before open:
     * the resume starts it */
    int preroll_refused = 0;
    mutexLock(&g_lock);
    g_quit = 0;
    if (!g_paused) {
        for (int i = 0; i < AR_NBUF; i++) if (!fill(i)) preroll_refused++;
        audrvVoiceStart(&g_drv, 0);
    } else g_refill_expected = 1;
    rc = audrvUpdate(&g_drv);
    mutexUnlock(&g_lock);
    if (preroll_refused) fprintf(stderr, "[audio] audren: %d of %d pre-roll wave buffers refused\n", preroll_refused, AR_NBUF);
    if (R_FAILED(rc)) fprintf(stderr, "[audio] audren: first audrvUpdate failed 0x%x (the feeder keeps trying)\n", (unsigned)rc);

    /* The feeder's core: 2 when the process's core mask has it, else the default core, said so. */
    u64 mask = 0;
    const Result mrc = svcGetInfo(&mask, InfoType_CoreMask, CUR_PROCESS_HANDLE, 0);
    int core = FEED_CORE;
    if (R_FAILED(mrc) || !(mask & (1ull << FEED_CORE))) {
        fprintf(stderr, "[audio] audren: core %d is not in the core mask (0x%llx, rc 0x%x): the feeder runs on the default core (-2)\n",
                FEED_CORE, (unsigned long long)mask, (unsigned)mrc);
        core = -2;
    }
    rc = threadCreate(&g_thread, feeder, NULL, NULL, FEED_STACK, FEED_PRIO, core);
    if (R_FAILED(rc) && core != -2) {
        fprintf(stderr, "[audio] audren: threadCreate(prio 0x%x, core %d) failed 0x%x: the feeder runs on the default core (-2)\n",
                FEED_PRIO, core, (unsigned)rc);
        core = -2;
        rc = threadCreate(&g_thread, feeder, NULL, NULL, FEED_STACK, FEED_PRIO, core);
    }
    if (R_FAILED(rc)) {
        fprintf(stderr, "[audio] audren: threadCreate(prio 0x%x, core %d) failed 0x%x: no sound\n", FEED_PRIO, core, (unsigned)rc);
        audrvVoiceStop(&g_drv, 0); fail_cleanup(1, 1); return -1;
    }
    rc = threadStart(&g_thread);
    if (R_FAILED(rc)) {
        fprintf(stderr, "[audio] audren: threadStart failed 0x%x: no sound\n", (unsigned)rc);
        threadClose(&g_thread); audrvVoiceStop(&g_drv, 0); fail_cleanup(1, 1); return -1;
    }
    mutexLock(&g_lock);
    g_open = 1;
    if (g_paused) { audrvVoiceStop(&g_drv, 0); audrvUpdate(&g_drv); }   /* paused while opening */
    mutexUnlock(&g_lock);
    fprintf(stderr, "[audio] audren %d Hz s16 stereo: %d wave buffers x %d frames, feeder priority 0x%x core %d (core mask 0x%llx)\n",
            AR_RATE, AR_NBUF, AR_FRAMES, FEED_PRIO, core, (unsigned long long)mask);
    if (!g_atexit) {
        g_atexit = 1;
        if (atexit(ff7_audio_out_close) != 0)
            fprintf(stderr, "[audio] audren: atexit(ff7_audio_out_close) failed: a normal exit leaves the feeder and audren running\n");
    }
    return 0;
}

void ff7_audio_out_close(void) {
    mutexLock(&g_lock);
    const int was_open = g_open;
    g_open = 0;                           /* pause only records its flag from here on */
    g_quit = 1;
    mutexUnlock(&g_lock);
    if (!was_open) return;
    /* audren is still started, so audrenWaitFrame keeps ticking and the feeder sees g_quit within a frame (or, if audren stopped signalling, within one 100 ms wait slice). The wait is
     * bounded (1 s): this runs inside exit, and a feeder stuck elsewhere must not hang it. The exit then sees the
     * feeder alive and ends the process instead of returning to the loader (src/nx/nx_exit.c, M2-R32). */
    const Result jrc = svcWaitSynchronizationSingle(g_thread.handle, 1000ull * 1000 * 1000);
    if (R_FAILED(jrc)) {
        /* the feeder may still be in the driver: closing it under the feeder would be worse */
        fprintf(stderr, "[audio] audren: close: the feeder did not stop within 1 s (wait 0x%x): the feeder and audren are left running\n", (unsigned)jrc);
        return;
    }
    threadClose(&g_thread);
    audrvVoiceStop(&g_drv, 0);
    const Result urc = audrvUpdate(&g_drv);
    audrvClose(&g_drv);
    audrenExit();
    free(g_pool);
    g_pool = NULL;
    fprintf(stderr, "[audio] audren closed: feeder joined, voice stopped (update 0x%x), driver closed, audren exited\n", (unsigned)urc);
}

void ff7_audio_out_pause(int on) {
    const char *said = NULL;
    mutexLock(&g_lock);
    const int was = g_paused;
    g_paused = on ? 1 : 0;
    if (!g_open) {   /* open honours it */
    } else if (on && !was) {
        audrvVoiceStop(&g_drv, 0);        /* queued wave buffers are dropped (Done): refilled on resume */
        audrvUpdate(&g_drv);
        said = "paused (voice stopped)";
    } else if (!on && was) {
        g_refill_expected = 1;
        ff7_audio_gap_reset(&g_gap);
        audrvVoiceStart(&g_drv, 0);
        audrvUpdate(&g_drv);
        said = "resumed (voice restarted; the feeder refills it)";
    }
    mutexUnlock(&g_lock);
    if (said) fprintf(stderr, "[audio] audren: %s\n", said);
}
