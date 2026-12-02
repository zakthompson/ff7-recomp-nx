// movies_no_ffmpeg.cpp - FFNx's FFmpeg movie player (video/movies.cpp) and the renderer half of its
// NTSC-J gamut code (video/ntscj.cpp) in a build without FFmpeg (cmake/ffnx.cmake: every build
// but Android's with tools/build_ffmpeg_android.sh run). Those files are not compiled; FFNx's
// renderer, gl and movie glue still reference them. Defined from FFNx's own declarations, so the
// symbols are right on every platform (int64_t is `long` on Linux/Android/the Switch and
// `long long` on macOS).
//
// Ruling M2-R14: only movie playback stops the run. What runs without a movie playing -- renderer
// init (gamut, post-processing program, LUTs), FFNx's movie_init, releasing/stopping movie
// objects (the game does it on mode changes and WM_CLOSE) -- does what upstream does when no movie
// was ever opened, with the colour gamut fixed at sRGB: the NTSC-J gamut LUTs are the FFmpeg
// half's, so enable_ntscj_gamut_mode is reported and ignored.
//
// If tools/ffnx_link_stubs.py is ever re-run on a census taken without FFmpeg, it will list
// these again: drop them from its output.
#include <cstdio>
#include <cstdlib>
#include "renderer.h"
#include "cfg.h"
#include "log.h"
#include "video/movies.h"
#include "video/ntscj.h"

[[noreturn]] static void ffnx_no_ffmpeg(const char *what) {
    std::fprintf(stderr, "[ffnx] STOP: called %s, which plays a movie: needs FFmpeg (not in this build)\n", what);
    std::abort();
}

// ---- no movie playing: benign

void ffmpeg_movie_init() {
    ffnx_warning("FFmpeg is not in this build: movies cannot play (playing one stops the run)\n");
}
void ffmpeg_release_movie_objects() {}   // nothing was ever allocated
void ffmpeg_stop_movie() {}              // nothing can be playing (preparing one stops the run)

ColorGamutType ntscj_get_overall_color_gamut() {
    static bool said = false;
    if (enable_ntscj_gamut_mode && !said) {
        said = true;
        ffnx_warning("enable_ntscj_gamut_mode: needs the FFmpeg build (its gamut LUTs); using sRGB\n");
    }
    return COLORGAMUT_SRGB;
}

// upstream (video/ntscj.cpp), unchanged: picks the program from the gamut state
void Renderer::setPostprocessingBackend() {
    if (internalState.bIsOverallColorGamut == COLORGAMUT_NTSCJ) backendProgram = RendererProgram::POSTPROCESSING_NTSCJ;
    else backendProgram = RendererProgram::POSTPROCESSING;
}
void Renderer::setYUVMovieBackend() {
    if (internalState.bIsOverallColorGamut == COLORGAMUT_NTSCJ) backendProgram = RendererProgram::YUVMOVIE_TRUECOLOR;
    else backendProgram = RendererProgram::YUVMOVIE;
}

// upstream's sRGB path: no LUT is used outside NTSC-J mode, which this build never enters
void Renderer::AssignGamutLUT() {}
void Renderer::prepareGamutLUTs() {
    if (bgfx::isValid(GLUTHandleNTSCJtoSRGB)) bgfx::destroy(GLUTHandleNTSCJtoSRGB);
    if (bgfx::isValid(GLUTHandleInverseNTSCJtoSRGB)) bgfx::destroy(GLUTHandleInverseNTSCJtoSRGB);
    if (bgfx::isValid(GLUTHandleInverseNTSCJtoSMPTEC)) bgfx::destroy(GLUTHandleInverseNTSCJtoSMPTEC);
    GLUTHandleNTSCJtoSRGB = GLUTHandleInverseNTSCJtoSRGB = GLUTHandleInverseNTSCJtoSMPTEC = BGFX_INVALID_HANDLE;
}

// ---- movie playback: named stops

uint32_t ffmpeg_prepare_movie(const char *, bool) { ffnx_no_ffmpeg("ffmpeg_prepare_movie(char const*, bool)"); }
uint32_t ffmpeg_prepare_movie_from_io(const char *, void *, int (*)(void *, uint8_t *, int),
                                      int64_t (*)(void *, int64_t, int), void (*)(void *), bool) {
    ffnx_no_ffmpeg("ffmpeg_prepare_movie_from_io(...)");
}
uint32_t ffmpeg_update_movie_sample(bool) { ffnx_no_ffmpeg("ffmpeg_update_movie_sample(bool)"); }
void ffmpeg_draw_current_frame() { ffnx_no_ffmpeg("ffmpeg_draw_current_frame()"); }
void ffmpeg_loop() { ffnx_no_ffmpeg("ffmpeg_loop()"); }
uint32_t ffmpeg_get_movie_frame() { ffnx_no_ffmpeg("ffmpeg_get_movie_frame()"); }
short ffmpeg_get_fps_ratio() { ffnx_no_ffmpeg("ffmpeg_get_fps_ratio()"); }
void draw_yuv_frame(uint32_t) { ffnx_no_ffmpeg("draw_yuv_frame(unsigned int)"); }
