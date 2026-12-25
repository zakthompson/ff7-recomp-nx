// savestate_ffnx.cpp - what the save states (src/host/ff7_savestate.c) need from FFNx: the
// game's mode, whether this moment can be saved, an on-screen note, and FFNx's texture sets.
//
// Texture sets live in guest memory (the game holds them) but carry host state: GPU texture
// handles, and gl_texture_set's std::maps whose nodes are host memory. A loaded state brings
// back the guest bytes of the sets alive when it was saved, with handles and map pointers
// from that moment (or another process). So: every set FFNx creates is registered here; the
// list is part of the state; before a load the current sets' GPU textures are deleted, and
// after it every saved set gets fresh maps and has each palette it had uploaded again from
// the image data in (restored) guest memory -- FFNx's own common_load_texture.
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <new>
#include <set>
#include <string>
#include <vector>
#include "common.h"
#include "globals.h"
#include "gl.h"
#include "log.h"
#include "renderer.h"
#include "ff7/defs.h"
#include "ff7/field/enter.h"
#include "ff7/widescreen.h"
#include "ff7/battle/camera.h"
#include "ff7/world/renderer.h"
#include "audio.h"
#include "music.h"
#include "ff7_savestate.h"
#include "ff7_text_utf8.h"
#include "movies.h"         // ff7_release_movie_objects, is_movie_bgfield (FFNx movies.cpp)
#include "video/movies.h"   // ff7r_movie_open (patches/ffnx nx-0014; movies_no_ffmpeg.cpp without FFmpeg)
#include <algorithm>
#include <array>

namespace ff7::battle { extern std::array<bool, 16> isNewCameraFunction; }   // ff7/battle/camera.cpp
void stop_music_for_channel(int channel);   // music.cpp
void ff7r_lgp_files_forget();               // ff7/file.cpp (FF7Recomp)
void ff7r_disk_files_each(void (*fn)(uint32_t block, const char *path, const char *mode, long pos, void *ctx), void *ctx);
void ff7r_disk_files_close_all();
bool ff7r_disk_file_reopen(uint32_t block, const char *path, const char *mode, long pos);
// gl/deferred.cpp: queues allocated once from the game heap, kept across frames
extern struct deferred_draw *deferred_draws;
extern uint32_t num_deferred;
extern struct deferred_sorted_draw *deferred_sorted_draws;
extern char *kernel2_sections[20];                          // ff7/kernel.cpp
extern uint32_t kernel2_section_counter;
extern uint32_t num_sorted_deferred;
extern "C" uint32_t universal_buttons_ss_count();          // ff7/universal_buttons.cpp
extern "C" void universal_buttons_ss_get(uint32_t *out);
extern "C" void universal_buttons_ss_set(const uint32_t *in);
namespace ff7::field {                                        // ff7/field/kawai_eyetx.cpp (FF7Recomp)
void ff7r_facial_owned_textures(void (*fn)(uint32_t va, void *ctx), void *ctx);
void ff7r_facial_forget();
void ff7r_facial_unload(uint32_t va);
}

namespace {
std::set<uint32_t> g_sets;                 // live texture sets (guest addresses)
std::vector<uint32_t> g_restored;          // the sets of a state being loaded
}

extern "C" void ffnx_ss_texture_set_created(uint32_t ts) { g_sets.insert(ts); }
extern "C" void ffnx_ss_texture_set_destroyed(uint32_t ts) { g_sets.erase(ts); }

namespace {

int ss_save(void *, ff7_ss_writer put, void *buf) {
    uint32_t n = (uint32_t)g_sets.size();
    if (put(buf, &n, 4)) return -1;
    for (uint32_t ts : g_sets) if (put(buf, &ts, 4)) return -1;
    return 0;
}

// The running game's sets are about to be replaced: free their GPU textures (their guest
// bytes are about to be overwritten, so read the handles now). Each texture once: with a
// texture mod, the palettes that have no image of their own share one (gl_set's
// default_texture_id, saveload.cpp), and destroying a bgfx handle twice frees whatever got it
// next.
void ss_before_load(void *) {
    ff7r_lgp_files_forget();            // still the running game's heap: its blocks can be read
    ffnx_ss_loads++;                    // guest_abi.h: blocks FFNx keeps in the game heap are gone
    std::set<uint32_t> gone;
    for (uint32_t a : g_sets) {
        struct ff7_texture_set *ts = gva_ptr<struct ff7_texture_set>(a);
        struct gl_texture_set *gl = ts->ogl.gl_set;
        uint32_t *handles = ts->texturehandle;
        if (!gl || !handles) continue;
        for (uint32_t i = 0; i < gl->textures; i++) gone.insert(handles[i]);
        gone.insert(gl->default_texture_id);
        for (auto &kv : gl->additional_textures) gone.insert(kv.second);
        for (auto &kv : gl->animated_textures) gone.insert(kv.second);
    }
    gone.erase(0);
    for (uint32_t t : gone) newRenderer.deleteTexture(t);
    g_sets.clear();
}

void ss_restore(void *, const void *data, size_t n) {
    g_restored.clear();
    if (n < 4) return;
    uint32_t count;
    std::memcpy(&count, data, 4);
    if (n < 4 + 4ull * count) return;
    g_restored.resize(count);
    std::memcpy(g_restored.data(), (const uint8_t *)data + 4, 4ull * count);
}

void ss_after_load(void *) {
    ffnx_ss_loads++;                    // and whatever was made again before the heap was replaced
    int sets = 0, uploads = 0;
    for (uint32_t a : g_restored) {
        struct ff7_texture_set *ts = gva_ptr<struct ff7_texture_set>(a);
        struct gl_texture_set *gl = ts->ogl.gl_set;
        g_sets.insert(a);
        if (!gl) continue;
        // the maps' bytes are another moment's host pointers: start them afresh (leaking
        // whatever they pointed at, which belongs to that moment)
        new (&gl->animated_textures) std::map<std::string, uint32_t>();
        new (&gl->additional_textures) std::map<uint16_t, uint32_t>();
        for (short slot = RendererTextureSlot::TEX_NML; slot < RendererTextureSlot::COUNT; slot++) gl->additional_textures[slot] = 0;
        // the shared stand-in for palettes a texture mod has no image for: freed above (or
        // another process's), so the uploads below must make a new one, not hand this back
        gl->default_texture_id = 0;
        uint32_t *handles = ts->texturehandle;
        struct tex_header *generic = ts->tex_header;
        if (!handles || !generic) continue;
        struct ff7_tex_header *th = (struct ff7_tex_header *)generic;
        const uint32_t keep = th->palette_index;
        std::vector<uint32_t> had;
        for (uint32_t i = 0; i < gl->textures; i++) if (handles[i]) { had.push_back(i); handles[i] = 0; }
        // a mod's image, at the mod's size: the upload below sets this again when the mod is here.
        // Without it (the mod was turned off since) that size would be read from the game's own,
        // smaller image.
        if (!had.empty()) ts->ogl.external = 0;
        for (uint32_t i : had) {
            th->palette_index = i;
            common_load_texture((struct texture_set *)ts, generic, ts->texture_format);
            uploads++;
        }
        th->palette_index = keep;
        sets++;
    }
    g_restored.clear();
    ffnx_info("savestate: %d texture sets rebuilt (%d uploads)\n", sets, uploads);
}

const ff7_savestate_hook g_hook = { "ffnx-textures", nullptr, ss_save, ss_before_load, ss_restore, ss_after_load };

// ---- facial textures (ff7/field/kawai_eyetx.cpp): expression eyes and mouths a mod ships ----
// FFNx loads them through the game and keeps the pointers in a host cache, which it unloads at
// the next field change. After a load those pointers name memory of another moment: unloading
// them freed garbage (GitHub #68: a crash at the next area change; #74: a crash right at the
// load, when it changes the field). The state carries the cache's textures; a load forgets
// the running session's (their memory is gone) and unloads the saved session's, which only
// that cache held. Registered before the scene hook: its KAWAI reset may clear the cache.
std::vector<uint32_t> g_facial;
bool g_facial_have;
int facial_save(void *, ff7_ss_writer put, void *buf) {
    std::vector<uint32_t> v;
    ff7::field::ff7r_facial_owned_textures([](uint32_t va, void *ctx) { static_cast<std::vector<uint32_t> *>(ctx)->push_back(va); }, &v);
    const uint32_t n = (uint32_t)v.size();
    if (put(buf, &n, 4)) return -1;
    return v.empty() ? 0 : put(buf, v.data(), v.size() * 4);
}
void facial_restore(void *, const void *data, size_t n) {
    g_facial.clear();
    uint32_t count = 0;
    if (n >= 4) std::memcpy(&count, data, 4);
    g_facial_have = n >= 4 && n == 4 + 4ull * count;
    if (g_facial_have && count) {
        g_facial.resize(count);
        std::memcpy(g_facial.data(), (const uint8_t *)data + 4, 4ull * count);
    }
}
void facial_after_load(void *) {
    ff7::field::ff7r_facial_forget();
    // a state from before this record: its session's textures stay allocated (a few KB)
    for (uint32_t va : g_facial) ff7::field::ff7r_facial_unload(va);
    if (!g_facial.empty()) ffnx_info("savestate: %u facial textures of the saved moment unloaded\n", (unsigned)g_facial.size());
    g_facial.clear();
    g_facial_have = false;
}
const ff7_savestate_hook g_facial_hook = { "ffnx-facial", nullptr, facial_save, nullptr, facial_restore, facial_after_load };

// ---- the scene around the state: music, and FFNx's per-field host state ------------------
// FFNx sets these up when a scene is entered (the game's own calls), which a load skips: the
// music the state had, and the field caches and widescreen layout FFNx derives from the field.
struct SceneState { uint32_t music_id; uint32_t music_playing; int32_t mode; };
SceneState g_scene_loaded;
bool g_scene_have;

int scene_save(void *, ff7_ss_writer put, void *buf) {
    SceneState s{ nxAudioEngine.currentMusicId(0), nxAudioEngine.isMusicPlaying(0) ? 1u : 0u, ff7_ss_driver_mode() };
    return put(buf, &s, sizeof s);
}
void scene_restore(void *, const void *data, size_t n) {
    g_scene_have = n >= sizeof(SceneState);
    if (g_scene_have) std::memcpy(&g_scene_loaded, data, sizeof g_scene_loaded);
}
void scene_after_load(void *) {
    // the mode the state was saved in: FFNx's cached mode only catches up next frame
    const int mode = g_scene_have ? g_scene_loaded.mode : ff7_ss_driver_mode();
    if (g_scene_have) {
        const SceneState &s = g_scene_loaded;
        const uint32_t was = nxAudioEngine.currentMusicId(0);
        if (s.music_playing && (was != s.music_id || !nxAudioEngine.isMusicPlaying(0))) {
            ff7_play_midi(s.music_id);
            ffnx_info("savestate: music %u -> %u\n", was, s.music_id);
        } else if (!s.music_playing && nxAudioEngine.isMusicPlaying(0)) {
            stop_music_for_channel(0);
            ffnx_info("savestate: music %u stopped\n", was);
        }
        g_scene_have = false;
    }
    if (mode == MODE_FIELD) {          // ff7/field/enter.h, without the game's part
        using namespace ff7::field;
        ff7_handle_KAWAI_reset();
        field_3d_world_pos = {INVALID_VALUE, INVALID_VALUE};
        bg_main_layer_pos = {INVALID_VALUE, INVALID_VALUE};
        bg_layer3_pos = {INVALID_VALUE, INVALID_VALUE};
        bg_layer4_pos = {INVALID_VALUE, INVALID_VALUE};
        field_curr_delta_world_pos = {INVALID_VALUE, INVALID_VALUE};
        cursor_position = {INVALID_VALUE, INVALID_VALUE};
        for (auto &external_data : external_model_data) {
            external_data.moveFrameIndex = 0;
            external_data.rotationMoveFrameIndex = 0;
            external_data.prevCollisionRadius = 0;
        }
        ff7_field_reset_blink_frames();
        if (widescreen_enabled || enable_uncrop) widescreen.initParamsFromConfig();
    }
    ff7::world::worldRenderer.stateLoaded();   // a mod's world mesh: the map, if the state is on it, asks for its own
}
const ff7_savestate_hook g_scene_hook = { "ffnx-scene", nullptr, scene_save, nullptr, scene_restore, scene_after_load };

// ---- button prompts: which game objects FFNx swapped the controller-button atlas into ------
// (ff7/universal_buttons.cpp). Registered after the texture sets: their rebuild comes first.
std::vector<uint32_t> g_prompts;
bool g_prompts_have;
int prompts_save(void *, ff7_ss_writer put, void *buf) {
    std::vector<uint32_t> v(3 * universal_buttons_ss_count());
    universal_buttons_ss_get(v.data());
    return put(buf, v.data(), v.size() * 4);
}
void prompts_restore(void *, const void *data, size_t n) {
    g_prompts.assign(3 * universal_buttons_ss_count(), 0);
    g_prompts_have = n == g_prompts.size() * 4;
    if (g_prompts_have) std::memcpy(g_prompts.data(), data, n);
}
void prompts_after_load(void *) {
    universal_buttons_ss_set(g_prompts_have ? g_prompts.data() : nullptr);
    g_prompts_have = false;
}
const ff7_savestate_hook g_prompts_hook = { "ffnx-prompts", nullptr, prompts_save, nullptr, prompts_restore, prompts_after_load };

// ---- FFNx's draw queues (gl/deferred.cpp): arrays allocated once from the game heap and kept
// across frames (magic effects use them). The state's heap has the arrays its own session had:
// point at those; a state without the record gets new ones (the old pointers would name memory
// the restored heap gives to something else).
uint32_t g_deferred[2];
bool g_deferred_have;
int deferred_save(void *, ff7_ss_writer put, void *buf) {
    uint32_t v[2] = { guest::to_va(deferred_draws), guest::to_va(deferred_sorted_draws) };
    return put(buf, v, sizeof v);
}
void deferred_restore(void *, const void *data, size_t n) {
    g_deferred_have = n == sizeof g_deferred;
    if (g_deferred_have) std::memcpy(g_deferred, data, n);
}
void deferred_after_load(void *) {
    deferred_draws = g_deferred_have ? guest::ptr_of<struct deferred_draw>(g_deferred[0]) : nullptr;
    deferred_sorted_draws = g_deferred_have ? guest::ptr_of<struct deferred_sorted_draw>(g_deferred[1]) : nullptr;
    num_deferred = 0;
    num_sorted_deferred = 0;
    g_deferred_have = false;
}
const ff7_savestate_hook g_deferred_hook = { "ffnx-deferred", nullptr, deferred_save, nullptr, deferred_restore, deferred_after_load };

// ---- the kernel texts (ff7/kernel.cpp): FFNx keeps pointers to the sections it read from
// kernel2.bin into the game heap. Where they are depends on what was allocated before them.
int kernel2_save(void *, ff7_ss_writer put, void *buf) {
    uint32_t v[21] = { kernel2_section_counter };
    for (int i = 0; i < 20; i++) v[1 + i] = ffnx_guest_va(kernel2_sections[i]);
    return put(buf, v, sizeof v);
}
void kernel2_restore(void *, const void *data, size_t n) {
    uint32_t v[21];
    if (n != sizeof v) return;
    std::memcpy(v, data, sizeof v);
    if (v[0] > 20) return;
    kernel2_section_counter = v[0];
    for (int i = 0; i < 20; i++) kernel2_sections[i] = gva_ptr<char>(v[1 + i]);
}
const ff7_savestate_hook g_kernel2_hook = { "ffnx-kernel2", nullptr, kernel2_save, nullptr, kernel2_restore, nullptr };

// ---- files open on disk (ff7/file.cpp, GitHub #91) ----
// A file the game opens outside the LGPs (audio.dat, for the sounds it loads itself) keeps a
// host FILE* in a game-heap block. A state from another launch brings back that launch's
// pointer, and the next read crashed in fseek. The state names each open file (block, mode,
// position, path); a load closes the running game's files and opens the state's again.
struct DiskFile { uint32_t block; std::string path, mode; long pos; };
std::vector<DiskFile> g_files_restored;
bool g_files_record = false;

int files_save(void *, ff7_ss_writer put, void *buf) {
    std::vector<uint8_t> out(4, 0);   // a version word, then the files
    out[0] = 1;
    ff7r_disk_files_each([](uint32_t block, const char *path, const char *mode, long pos, void *ctx) {
        auto &o = *(std::vector<uint8_t> *)ctx;
        uint32_t v[4] = { block, (uint32_t)pos, (uint32_t)std::strlen(mode), (uint32_t)std::strlen(path) };
        o.insert(o.end(), (const uint8_t *)v, (const uint8_t *)(v + 4));
        o.insert(o.end(), mode, mode + v[2]);
        o.insert(o.end(), path, path + v[3]);
    }, &out);
    return put(buf, out.data(), out.size());
}
void files_before_load(void *) {
    ff7r_disk_files_close_all();        // still the running game's heap
    g_files_restored.clear();
    g_files_record = false;
}
void files_restore(void *, const void *data, size_t n) {
    if (n < 4 || ((const uint8_t *)data)[0] != 1) return;
    g_files_record = true;
    const uint8_t *p = (const uint8_t *)data + 4, *end = (const uint8_t *)data + n;
    while (end - p >= 16) {
        uint32_t v[4];
        std::memcpy(v, p, 16); p += 16;
        if (v[2] > 8 || v[3] > 1024 || (size_t)(end - p) < (size_t)v[2] + v[3]) break;
        DiskFile f{ v[0], std::string((const char *)p + v[2], v[3]), std::string((const char *)p, v[2]), (long)v[1] };
        p += v[2] + v[3];
        g_files_restored.push_back(std::move(f));
    }
}
// Before anything is loaded (M3 Task 6 fix round 1): each entry whole, its mode one FFNx records (ff7/file.cpp
// open_file: "rb", "r", "wb", "w+b", "r+b"; a load reopens a 'w' mode as "r+b", never emptying the file), its path
// under the game or save-state folder, and its block inside guest memory (the reopen writes the FILE* there).
int files_refuse(const char *reason, const char **why) {
    static char msg[256];
    std::fprintf(stderr, "[savestate] refused: ffnx-files %s\n", reason);
    std::snprintf(msg, sizeof msg, "damaged (ffnx-files: %s)", reason);
    *why = msg;
    return -1;
}
constexpr uint64_t LGP_FILE_BYTES = 24;   // ff7/file.cpp struct lgp_file (private there) on a 64-bit host
bool ffnx_mode_ok(const std::string &m) { return m == "rb" || m == "r" || m == "wb" || m == "w+b" || m == "r+b"; }
int files_check(void *, const void *data, size_t n, const char **why) {
    const uint8_t *p = (const uint8_t *)data, *end = p + n;
    if (n < 4 || p[0] != 1) return files_refuse("has an unknown version", why);
    p += 4;
    while (p < end) {
        if (end - p < 16) return files_refuse("ends inside an entry", why);
        uint32_t v[4];
        std::memcpy(v, p, 16); p += 16;
        if (v[2] == 0 || v[2] > 7) return files_refuse("has a mode of a bad length", why);
        if (v[3] == 0 || v[3] > 1023) return files_refuse("has an empty or overlong path", why);
        if ((size_t)(end - p) < (size_t)v[2] + v[3]) return files_refuse("has a path past the record's end", why);
        const std::string mode((const char *)p, v[2]), path((const char *)p + v[2], v[3]);
        p += v[2] + v[3];
        if (mode.find('\0') != std::string::npos || path.find('\0') != std::string::npos) return files_refuse("has a NUL inside a mode or path", why);
        if (!ffnx_mode_ok(mode)) return files_refuse("has a mode FFNx does not open files with", why);
        const char *r = nullptr;
        if (!ff7_savestate_file_allowed(path.c_str(), mode.c_str(), &r)) {
            char reason[200];
            std::snprintf(reason, sizeof reason, "names %s (\"%.120s\")", r, path.c_str());
            return files_refuse(reason, why);
        }
        if (!v[0] || !ff7_savestate_guest_range_ok(v[0], LGP_FILE_BYTES)) return files_refuse("has a file block outside guest memory", why);
    }
    return 0;
}
void files_after_load(void *) {
    if (!g_files_record) {
        // A state made before 1.1.60 has no list. The one file FF7 1.02 keeps open all game is
        // audio.dat: sub_00746DC3 seeks the handle at 0xDE644C before loading a sound.
        struct ff7_file *f = *gva_ptr<gptr<struct ff7_file>>(0xDE644Cu);
        if (f && f->name && f->fd && !f->context.use_lgp)
            g_files_restored.push_back({ ffnx_guest_va((struct lgp_file *)f->fd), std::string(f->name), "rb", 0 });
    }
    int ok = 0, failed = 0;
    for (const DiskFile &f : g_files_restored) {
        if (ff7r_disk_file_reopen(f.block, f.path.c_str(), f.mode.c_str(), f.pos)) ok++;
        else { failed++; ffnx_error("savestate: could not open %s again\n", f.path.c_str()); }
    }
    if (ok || failed) ffnx_info("savestate: %d open file(s) opened again%s\n", ok, g_files_record ? "" : " (older state)");
    g_files_restored.clear();
    g_files_record = false;
}
const ff7_savestate_hook g_files_hook = { "ffnx-files", nullptr, files_save, files_before_load, files_restore, files_after_load, files_check };

// ---- a movie open at the load (M4a, Q-M4a-4) ----
// The movie player (video/movies.cpp: FFmpeg's demuxer and decoders, and the video decoder's 3 frame threads) is host
// state the game drives through its movie object in guest memory. States are saved with no movie playing
// (ff7_ss_can_save), and a load replaces that object with the saved one: a movie open at the load (the opening FMV, a
// field movie) is then one the loaded game knows nothing of, so it never releases it. On the console its frame threads
// ran until the exit, and the exit (which waits for every thread) ended in svcExitProcess and the system's error dialog.
// So before the load the movie is released the way the game releases one (ff7_release_movie_objects: its sound stopped,
// the player's objects freed; avcodec_free_context joins the frame threads), and is_movie_bgfield, which only a movie's
// end clears, is cleared: the loaded game has no movie playing.
void movie_before_load(void *) {
    const char *open = ff7r_movie_open();
    if (!open) return;
    const std::string name = open;
    ff7_release_movie_objects();
    is_movie_bgfield = false;
    if (const char *still = ff7r_movie_open())
        std::fprintf(stderr, "[savestate] load: the open movie (%s) was released first, but a movie is still open (%s)\n", name.c_str(), still);
    else
        std::fprintf(stderr, "[savestate] load: the open movie (%s) was released first (the loaded game knows of no movie; its decoder threads are joined)\n",
                     name.c_str());
}
// A state saved between a movie's prepare and its start (the game's flag set, not yet playing) loads with no movie open:
// the game's start then finds none and the movie ends at its first update (ffmpeg_update_movie_sample: no movie loaded).
void movie_after_load(void *) {
    struct movie_obj *m = ff7_externals.movie_object;
    if (m && m->global_movie_flag && !ff7r_movie_open())
        std::fprintf(stderr, "[savestate] load: the state was saved with a movie prepared but not started; none is open now, so it ends when the game starts it\n");
}
const ff7_savestate_hook g_movie_hook = { "ffnx-movie", nullptr, nullptr, movie_before_load, nullptr, movie_after_load };

// ---- the battle camera (ff7/battle/camera.cpp) ----
// FFNx's free camera notes the formation's own view when a battle starts (setupInitialCamera), in
// host memory, and puts the camera there each idle frame, turned and moved as the player has it. A state
// loaded into a session that never started that battle had zeros there: the camera stood on the
// arena's floor, at the enemies' feet. (Upstream 2.0.64 notes the view again from the state's
// formation camera. That is the camera as the player had turned it, which FFNx writes back there
// each frame: R3 and the reset after an action then returned to the turned one.) So the state
// brings the view and the player's part of it. It holds no address.
//
// All this is in the game only with enable_analogue_controls (the launcher's "Analog stick"). Without it
// nobody notes a view, and what this holds is zeros: such a state brings none. Nobody turns the
// formation camera then either, so a load finds the formation's own view there. (The other way round, saved
// with it and loaded without, a state is refused: it names FFNx functions made only with the setting.)
struct CameraRecord {
    uint8_t is_new[16];                        // isNewCameraFunction
    ff7::battle::Camera::ff7r_view view;
};
static_assert(sizeof(CameraRecord) == 16 + 10 * 4);
ff7::battle::Camera::ff7r_view g_camera_view;
bool g_camera_have;
int camera_save(void *, ff7_ss_writer put, void *buf) {
    CameraRecord r;
    for (int i = 0; i < 16; i++) r.is_new[i] = ff7::battle::isNewCameraFunction[i];
    r.view = ff7::battle::camera.ff7r_get_view();
    return put(buf, &r, enable_analogue_controls ? sizeof r : sizeof r.is_new);
}
// The 16 flags alone: saved without the free camera (or by an older build, with FF7_SAVESTATE_ANY_BUILD)
int camera_check(void *, const void *data, size_t n, const char **why) {
    if (n == sizeof CameraRecord::is_new) return 0;
    CameraRecord r;
    bool ok = n == sizeof r;
    if (ok) {
        std::memcpy(&r, data, sizeof r);
        float v[10];
        std::memcpy(v, &r.view, sizeof v);
        for (float x : v) ok = ok && std::fabs(x) < 1e6f;   // the game's places are 16 bits; false for no number
    }
    if (ok) return 0;
    std::fprintf(stderr, "[savestate] refused: ffnx-battle-camera (%zu bytes) is not a camera's place\n", n);
    *why = "damaged (the battle camera)";
    return -1;
}
void camera_before_load(void *) { ff7::battle::isNewCameraFunction.fill(false); g_camera_have = false; }
void camera_restore(void *, const void *data, size_t n) {
    for (size_t i = 0; i < 16 && i < n; i++) ff7::battle::isNewCameraFunction[i] = ((const uint8_t *)data)[i] != 0;
    g_camera_have = n == sizeof(CameraRecord);
    if (g_camera_have) std::memcpy(&g_camera_view, (const uint8_t *)data + offsetof(CameraRecord, view), sizeof g_camera_view);
}
void camera_after_load(void *) {
    ff7::battle::camera.reset();
    struct game_mode *m = getmode();
    if (!m || m->driver_mode != MODE_BATTLE) return;
    if (g_camera_have) ff7::battle::camera.ff7r_set_view(g_camera_view);
    else ff7::battle::camera.setupInitialCamera();
}
const ff7_savestate_hook g_camera_hook = { "ffnx-battle-camera", nullptr, camera_save, camera_before_load, camera_restore, camera_after_load, camera_check };

struct Register {
    Register() { ff7_savestate_register(&g_movie_hook);   // first: the movie goes before the rest is replaced
                 ff7_savestate_register(&g_hook); ff7_savestate_register(&g_facial_hook); ff7_savestate_register(&g_scene_hook); ff7_savestate_register(&g_prompts_hook);
                 ff7_savestate_register(&g_deferred_hook); ff7_savestate_register(&g_kernel2_hook); ff7_savestate_register(&g_files_hook);
                 ff7_savestate_register(&g_camera_hook); }
} g_register;

}  // namespace

extern "C" int ff7_ss_driver_mode(void) {
    struct game_mode *m = getmode_cached();
    return m ? (int)m->driver_mode : -1;
}

extern "C" int ff7_ss_can_save(const char **why) {
    if (ff7_externals.movie_object && ff7_externals.movie_object->is_playing) { *why = "a movie is playing"; return 0; }
    switch (ff7_ss_driver_mode()) {
    case MODE_FIELD: case MODE_WORLDMAP: case MODE_BATTLE: case MODE_MENU: case MODE_MAIN_MENU:
        return 1;
    default:
        *why = "the game is between scenes";
        return 0;
    }
}

// The title screen and the opening credits run before the game has set up what a game in
// progress has (the game object's field and battle parts): a state saved in a game, loaded
// there, crashed straight away (#21, a fault in 0x00676578's callers). It is refused there;
// quickboot's "resume" first starts the game (Continue or New Game), then loads it.
extern "C" int ff7_ss_can_load(int saved_mode, const char **why) {
    const int now = ff7_ss_driver_mode();
    if ((now == MODE_MAIN_MENU || now == MODE_CREDITS) && saved_mode != now) {
        *why = "the title screen is up: start or continue a game first, then load the state";
        return 0;
    }
    return 1;
}

// Where the game is, for slot lists: the place name the main menu shows. The field script sets
// it (opcode MPNAM, 0x633691 in 1.02 US) in the savemap at +0xF0C: up to 24 characters of FF7
// text (ASCII shifted down by 0x20, 0xFF ends it; MPNAM has already expanded names and
// control codes). Outside fields the mode is named; with no place name yet, the field's own
// name. And the game's play-time counter.
extern "C" void ff7_ss_location(char *out, unsigned n, uint32_t *play_seconds) {
    struct savemap *sm = ff7_externals.savemap;
    *play_seconds = sm ? sm->seconds : 0;
    if (!n) return;
    out[0] = 0;
    char loc[80] = "";
    if (sm) {
        // UTF-8, accented letters kept (#111); whole characters only, so a short out never
        // ends in half of one
        std::string u = ff7text::to_utf8((const char *)sm + 0xF0C, 24, false);
        while (!u.empty() && u.back() == ' ') u.pop_back();
        size_t cap = std::min(sizeof loc - 1, n > 12 ? (size_t)n - 12 : (size_t)0);   // room for "Battle - "
        size_t k = std::min(u.size(), cap);
        while (k && k < u.size() && ((unsigned char)u[k] & 0xC0) == 0x80) k--;
        std::memcpy(loc, u.data(), k);
        loc[k] = 0;
    }
    switch (ff7_ss_driver_mode()) {
    case MODE_BATTLE: std::snprintf(out, n, "Battle%s%s", loc[0] ? " - " : "", loc); return;
    case MODE_WORLDMAP: std::snprintf(out, n, "World map"); return;
    case MODE_MENU: case MODE_MAIN_MENU: std::snprintf(out, n, "Menu%s%s", loc[0] ? " - " : "", loc); return;
    default: break;
    }
    if (loc[0]) std::snprintf(out, n, "%s", loc);
    else if (const char *f = get_current_field_name()) std::snprintf(out, n, "%s", f);
}

// The settings whose FFNx patches a state depends on: "120 FPS (x8 battles), 16:9".
extern "C" void ff7_ss_config(char *out, unsigned n) {
    static const char *const fps[] = { "original", "original", "30 FPS", "60 FPS", "120 FPS" };
    const char *ar = aspect_ratio == 0 ? "4:3" : aspect_ratio == 2 ? "16:9" : aspect_ratio == 3 ? "16:10" : "other aspect";
    std::snprintf(out, n, "%s (x%d battles), %s%s", ff7_fps_limiter >= 0 && ff7_fps_limiter <= 4 ? fps[ff7_fps_limiter] : "?",
                  battle_frame_multiplier, ar, (widescreen_enabled || enable_uncrop) ? " widescreen" : "");
}

// The popup is bgfx's debug text (FFNx Renderer::printText): one glyph a byte, from the VGA font, code page 437. The
// notes are UTF-8 (a language refused by name, M4b-R45: "Français", "Español"), so the accented letters the font has
// are mapped to its own codes and any other character to '?'; FFNx.log keeps the UTF-8.
static void popup_cp437(const char *s, char *out, size_t n) {
    static constexpr struct { uint16_t cp; uint8_t c; } k437[] = {
        {0xC7, 0x80}, {0xFC, 0x81}, {0xE9, 0x82}, {0xE2, 0x83}, {0xE4, 0x84}, {0xE0, 0x85}, {0xE5, 0x86}, {0xE7, 0x87},
        {0xEA, 0x88}, {0xEB, 0x89}, {0xE8, 0x8A}, {0xEF, 0x8B}, {0xEE, 0x8C}, {0xEC, 0x8D}, {0xC4, 0x8E}, {0xC5, 0x8F},
        {0xC9, 0x90}, {0xF4, 0x93}, {0xF6, 0x94}, {0xF2, 0x95}, {0xFB, 0x96}, {0xF9, 0x97}, {0xD6, 0x99}, {0xDC, 0x9A},
        {0xE1, 0xA0}, {0xED, 0xA1}, {0xF3, 0xA2}, {0xFA, 0xA3}, {0xF1, 0xA4}, {0xD1, 0xA5}, {0xBF, 0xA8}, {0xA1, 0xAD},
        {0xDF, 0xE1},
    };
    size_t o = 0;
    for (const unsigned char *p = (const unsigned char *)s; *p && o + 1 < n;) {
        if (*p < 0x80) { out[o++] = (char)*p++; continue; }
        uint32_t cp = 0;
        if ((*p & 0xE0) == 0xC0 && (p[1] & 0xC0) == 0x80) { cp = ((p[0] & 0x1Fu) << 6) | (p[1] & 0x3Fu); p += 2; }
        else { p++; while ((*p & 0xC0) == 0x80) p++; }   // a longer or broken sequence: one '?'
        char c = '?';
        for (const auto &k : k437)
            if (k.cp == cp) c = (char)k.c;
        out[o++] = c;
    }
    out[o] = 0;
}

extern "C" void ff7_ss_notify(const char *msg) {
    ffnx_info("savestate: %s\n", msg);
    char text[512];
    popup_cp437(msg, text, sizeof text);
    show_popup_msg(TEXTCOLOR_LIGHT_BLUE, "%s", text);
}
