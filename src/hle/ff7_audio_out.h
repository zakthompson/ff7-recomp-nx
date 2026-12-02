/*
 * ff7_audio_out.h - the audio output the DirectSound mixer (ff7_dsound.c) plays through.
 *
 * One stereo float stream. The backend owns the thread: it calls `mix` whenever it needs
 * `frames` frames (interleaved L/R, 2 * frames floats) and plays what it gets.
 *   ff7_audio_out_aaudio.c  Android (AAudio, low latency)
 *   ff7_audio_out_null.c    no device: a thread mixes every 10 ms into a discarded buffer, so
 *                           playback positions and looping advance as on a real device
 * cmake/ff7core.cmake picks one (FF7_AUDIO_OUT).
 */
#ifndef FF7_AUDIO_OUT_H
#define FF7_AUDIO_OUT_H

typedef void (*ff7_audio_mix_fn)(float *stereo_out, int frames);
int  ff7_audio_out_open(int rate, ff7_audio_mix_fn mix);   /* 0 ok */
void ff7_audio_out_pause(int on);                          /* 1: stop calling mix, 0: resume */

#endif
