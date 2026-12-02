/*
 * ff7_audio_out_aaudio.c - ff7_audio_out.h on Android: one AAudio stream, stereo float, low
 * latency, its data callback calling the mixer. (Moved from ff7_dsound.c.)
 */
#include <aaudio/AAudio.h>
#include <stdio.h>
#include "ff7_audio_out.h"

static AAudioStream *g_stream;
static ff7_audio_mix_fn g_mix;

static aaudio_data_callback_result_t mix_cb(AAudioStream *s, void *user, void *audio, int32_t frames) {
    (void)s; (void)user;
    g_mix((float *)audio, (int)frames);
    return AAUDIO_CALLBACK_RESULT_CONTINUE;
}

int ff7_audio_out_open(int rate, ff7_audio_mix_fn mix) {
    if (g_stream) return 0;
    g_mix = mix;
    AAudioStreamBuilder *b;
    if (AAudio_createStreamBuilder(&b) != AAUDIO_OK) return -1;
    AAudioStreamBuilder_setSampleRate(b, rate);
    AAudioStreamBuilder_setChannelCount(b, 2);
    AAudioStreamBuilder_setFormat(b, AAUDIO_FORMAT_PCM_FLOAT);
    AAudioStreamBuilder_setPerformanceMode(b, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
    AAudioStreamBuilder_setUsage(b, AAUDIO_USAGE_GAME);
    AAudioStreamBuilder_setDataCallback(b, mix_cb, NULL);
    aaudio_result_t r = AAudioStreamBuilder_openStream(b, &g_stream);
    AAudioStreamBuilder_delete(b);
    if (r != AAUDIO_OK) { fprintf(stderr, "[dsound] AAudio open failed: %s\n", AAudio_convertResultToText(r)); g_stream = NULL; return -1; }
    AAudioStream_requestStart(g_stream);
    fprintf(stderr, "[audio] AAudio %d Hz stereo float\n", AAudioStream_getSampleRate(g_stream));
    return 0;
}

void ff7_audio_out_pause(int on) {
    if (!g_stream) return;
    if (on) AAudioStream_requestPause(g_stream);
    else AAudioStream_requestStart(g_stream);
}
