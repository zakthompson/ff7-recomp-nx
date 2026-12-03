/*
 * ff7_audio_out_null.c - ff7_audio_out.h with no audio device (macOS headless): a thread calls
 * every source (ff7_audio_out_mix.c: the DirectSound mixer and, with FFNx, SoLoud on its null
 * driver) every 10 ms for 10 ms of frames, sums them and throws the result away, so the game's
 * sounds and music still play through, end and loop on time. The last block is kept for tests
 * (ff7_audio_out_null_last). The thread is joinable: ff7_audio_out_close (atexit) stops and joins
 * it before the static destructors run, so no source is called into a torn-down FFNx.
 */
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "ff7_audio_out_mix.h"

static int g_rate;
static atomic_int g_paused;
static atomic_int g_quit;
static int g_open, g_atexit;
static pthread_t g_thread;
static pthread_mutex_t g_last_lock = PTHREAD_MUTEX_INITIALIZER;
static float *g_last;          /* the thread's mix buffer: the last block, under g_last_lock */
static int g_last_frames;

static void *null_thread(void *arg) {
    (void)arg;
    const int frames = g_rate / 100;
    float *buf = malloc(sizeof(float) * 2 * (size_t)frames);
    float *scratch = malloc(sizeof(float) * 2 * (size_t)frames);
    if (!buf || !scratch) { fprintf(stderr, "[audio] null output: no memory for its buffers, mixer stopped\n"); return NULL; }
    g_last = buf;
    struct timespec next;
    clock_gettime(CLOCK_MONOTONIC, &next);
    while (!atomic_load(&g_quit)) {
        next.tv_nsec += 10000000L;
        if (next.tv_nsec >= 1000000000L) { next.tv_nsec -= 1000000000L; next.tv_sec++; }
        struct timespec now;
        clock_gettime(CLOCK_MONOTONIC, &now);
        long long wait = (long long)(next.tv_sec - now.tv_sec) * 1000000000LL + (next.tv_nsec - now.tv_nsec);
        if (wait > 0) {
            struct timespec d = { (time_t)(wait / 1000000000LL), (long)(wait % 1000000000LL) };
            nanosleep(&d, NULL);
        }
        if (atomic_load(&g_paused) || atomic_load(&g_quit)) continue;
        pthread_mutex_lock(&g_last_lock);
        ff7_audio_mix_all(buf, scratch, frames);
        g_last_frames = frames;
        pthread_mutex_unlock(&g_last_lock);
        ff7_audio_mix_limiter_report();
    }
    pthread_mutex_lock(&g_last_lock);
    g_last = NULL;
    g_last_frames = 0;
    pthread_mutex_unlock(&g_last_lock);
    free(buf);
    free(scratch);
    return NULL;
}

int ff7_audio_out_open(int rate, ff7_audio_mix_fn mix) {
    if (g_open) return 0;
    if (rate < 100 || !mix) return -1;
    ff7_audio_mix_set_primary(mix);
    g_rate = rate;
    atomic_store(&g_quit, 0);
    if (pthread_create(&g_thread, NULL, null_thread, NULL) != 0) {
        fprintf(stderr, "[audio] null output: cannot start its thread\n");
        return -1;
    }
    g_open = 1;
    if (!g_atexit) {
        g_atexit = 1;
        if (atexit(ff7_audio_out_close) != 0)
            fprintf(stderr, "[audio] null output: atexit(ff7_audio_out_close) failed: its thread is not stopped at exit\n");
    }
    fprintf(stderr, "[audio] null output (%d Hz; every source mixed and discarded each 10 ms)\n", rate);
    return 0;
}

void ff7_audio_out_pause(int on) { atomic_store(&g_paused, on ? 1 : 0); }

void ff7_audio_out_close(void) {
    if (!g_open) return;
    g_open = 0;
    atomic_store(&g_quit, 1);
    const int rc = pthread_join(g_thread, NULL);
    fprintf(stderr, "[audio] null output closed (thread %s)\n", rc == 0 ? "joined" : "join FAILED");
}

int ff7_audio_out_null_last(float *stereo_out, int n) {
    pthread_mutex_lock(&g_last_lock);
    const int frames = g_last_frames < n ? g_last_frames : n;
    if (frames > 0) memcpy(stereo_out, g_last, sizeof(float) * 2 * (size_t)frames);
    pthread_mutex_unlock(&g_last_lock);
    return frames > 0 ? frames : 0;
}
