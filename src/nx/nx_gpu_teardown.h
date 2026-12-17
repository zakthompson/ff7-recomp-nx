/* nx_gpu_teardown.h - after the renderer is shut down, what the GPU driver left open (S1a, Q-S1-2 run 2). */
#ifndef NX_GPU_TEARDOWN_H
#define NX_GPU_TEARDOWN_H
#ifdef __cplusplus
extern "C" {
#endif

/* Switch 1: call once the renderer's shutdown has returned (bgfx's: EGL terminated, bgfx's render thread joined; or
 * borealis' deko3d device, deleted by its Application::exit: the launcher's finish(), S1b P1), on the way out, while
 * the logs are open, before return from main or exit, never in an atexit handler. Logs "nx: gpu teardown (who): ..."
 * lines: whether libnx's nv service (nvdrv) is still open, the vi sessions of libnx's default window (libnx's own exit
 * closes those; only logged), and the blocks of the heap region that are not plain heap (heap RW, no attribute:
 * transfer memory's borrowed source, device-mapped pages, ...; capped). switch-mesa (libdrm_nouveau) and deko3d open
 * nv with nvInitialize, whose 8 MB transfer memory takes heap pages away (perm none, borrowed) while it lives; left
 * open, those pages outlive this NRO in hbloader's process and the next NRO (hbmenu) faults on them. So when nv is
 * still open it is closed here (nvExit until its refcount is 0, capped), and the walk repeats.
 * Returns 0 when nv is closed at the end (or was never open), -1 when it is still open. Switch 2: logs one line and
 * returns 0 (OunceVK's teardown is its own). */
int nx_gpu_teardown(const char *who);

#ifdef __cplusplus
}
#endif
#endif
