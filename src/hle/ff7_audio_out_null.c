/*
 * ff7_audio_out_null.c - ff7_audio_out.h with no audio device (macOS headless, and the console
 * until its audio output exists): a thread calls the mixer every 10 ms for 10 ms of frames and
 * throws the result away, so the game's sounds still play through, end and loop on time.
 */
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include "ff7_audio_out.h"

static ff7_audio_mix_fn g_mix;
static int g_rate;
static atomic_int g_paused;
static int g_open;

static void *null_thread(void *arg) {
    (void)arg;
    const int frames = g_rate / 100;
    float *buf = malloc(sizeof(float) * 2 * (size_t)frames);
    if (!buf) { fprintf(stderr, "[audio] null output: no memory for its buffer, mixer stopped\n"); return NULL; }
    struct timespec next;
    clock_gettime(CLOCK_MONOTONIC, &next);
    for (;;) {
        next.tv_nsec += 10000000L;
        if (next.tv_nsec >= 1000000000L) { next.tv_nsec -= 1000000000L; next.tv_sec++; }
        struct timespec now;
        clock_gettime(CLOCK_MONOTONIC, &now);
        long long wait = (long long)(next.tv_sec - now.tv_sec) * 1000000000LL + (next.tv_nsec - now.tv_nsec);
        if (wait > 0) {
            struct timespec d = { (time_t)(wait / 1000000000LL), (long)(wait % 1000000000LL) };
            nanosleep(&d, NULL);
        }
        if (!atomic_load(&g_paused)) g_mix(buf, frames);
    }
    return NULL;
}

int ff7_audio_out_open(int rate, ff7_audio_mix_fn mix) {
    if (g_open) return 0;
    if (rate < 100 || !mix) return -1;
    g_mix = mix;
    g_rate = rate;
    pthread_t t;
    if (pthread_create(&t, NULL, null_thread, NULL) != 0) {
        fprintf(stderr, "[audio] null output: cannot start its thread\n");
        return -1;
    }
    pthread_detach(t);
    g_open = 1;
    fprintf(stderr, "[audio] null output\n");
    return 0;
}

void ff7_audio_out_pause(int on) { atomic_store(&g_paused, on ? 1 : 0); }
