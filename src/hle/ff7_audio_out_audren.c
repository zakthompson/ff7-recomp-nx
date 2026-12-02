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
 * The driver is not thread safe: g_lock guards it between the feeder and pause.
 *
 * Every failure is logged with its result code (stderr: ff7.log on the console, src/nx/nx_log.c).
 * Nothing is torn down at exit: the feeder runs until the process ends and the OS reclaims audren.
 */
#include <malloc.h>
#include <stdio.h>
#include <string.h>
#include <switch.h>
#include "ff7_audio_out_mix.h"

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
static int g_open, g_paused;
static int g_refill_expected;              /* after a resume every buffer is Done: not an underrun */
static unsigned g_underruns, g_update_fails;   /* feeder only */

static void fill(int i) {
    s16 *pcm = g_pool + (size_t)i * AR_FRAMES * 2;
    ff7_audio_mix_all(g_mixbuf, g_scratch, AR_FRAMES);
    ff7_audio_f32_to_s16(g_mixbuf, pcm, (size_t)AR_FRAMES * 2);
    armDCacheFlush(pcm, (size_t)AR_FRAMES * 2 * sizeof(s16));
    if (!audrvVoiceAddWaveBuf(&g_drv, 0, &g_wb[i]))
        fprintf(stderr, "[audio] audren: audrvVoiceAddWaveBuf(%d) refused\n", i);
}

static void feeder(void *arg) {
    (void)arg;
    for (;;) {
        mutexLock(&g_lock);
        if (!g_paused) {
            const Result urc = audrvUpdate(&g_drv);
            if (R_FAILED(urc) && ++g_update_fails <= 5)
                fprintf(stderr, "[audio] audren: audrvUpdate failed 0x%x (failure %u; the first 5 are logged)\n", (unsigned)urc, g_update_fails);
            int refilled = 0;
            for (int i = 0; i < AR_NBUF; i++) {
                const AudioDriverWaveBufState st = g_wb[i].state;
                if (st == AudioDriverWaveBufState_Free || st == AudioDriverWaveBufState_Done) { fill(i); refilled++; }
            }
            if (refilled == AR_NBUF && g_refill_expected) g_refill_expected = 0;
            else if (refilled == AR_NBUF) {   /* every buffer had played: the voice ran dry */
                g_underruns++;
                if (g_underruns <= 5 || g_underruns % 500 == 0)
                    fprintf(stderr, "[audio] audren: underrun %u (all %d wave buffers had played; voice drops %u)\n",
                            g_underruns, AR_NBUF, (unsigned)audrvVoiceGetVoiceDropsCount(&g_drv, 0));
            }
            if (refilled) audrvUpdate(&g_drv);
        }
        mutexUnlock(&g_lock);
        audrenWaitFrame();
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
    mutexLock(&g_lock);
    if (!g_paused) {
        for (int i = 0; i < AR_NBUF; i++) fill(i);
        audrvVoiceStart(&g_drv, 0);
    } else g_refill_expected = 1;
    rc = audrvUpdate(&g_drv);
    mutexUnlock(&g_lock);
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
    return 0;
}

void ff7_audio_out_pause(int on) {
    mutexLock(&g_lock);
    const int was = g_paused;
    g_paused = on ? 1 : 0;
    if (!g_open) {   /* open honours it */
    } else if (on && !was) {
        audrvVoiceStop(&g_drv, 0);        /* queued wave buffers are dropped (Done): refilled on resume */
        audrvUpdate(&g_drv);
        fprintf(stderr, "[audio] audren: paused (voice stopped)\n");
    } else if (!on && was) {
        g_refill_expected = 1;
        audrvVoiceStart(&g_drv, 0);
        audrvUpdate(&g_drv);
        fprintf(stderr, "[audio] audren: resumed (voice restarted; the feeder refills it)\n");
    }
    mutexUnlock(&g_lock);
}
