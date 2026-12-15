/* nx_services: the system services the launcher needs, opened in launcher mode only (ruling M4b-R4). They are what
 * borealis' switch_wrapper.c userAppInit opens, in its order; that file is not compiled (its userAppInit would run in
 * game mode too). Game mode never calls these, so the game is unaffected. */
#ifndef NX_SERVICES_H
#define NX_SERVICES_H
#ifdef __cplusplus
extern "C" {
#endif

/* On the main thread, before borealis starts: appletLockExit (the system's exit request then reaches the main loop:
 * appletMainLoop returns false; the lock is held until userAppExit), sockets (12 BSD sessions, sb_efficiency 8),
 * romfs, hidsys, inss, pl (User), setsys, set, psm, nifm (User), lbl. Each failure is logged with its result code,
 * then "nx: launcher services: opened (<n> failed)". */
void nx_launcher_services_init(void);

/* After borealis has exited: closes what nx_launcher_services_init opened, in reverse order, except the exit lock,
 * then logs "nx: launcher services: closed ...". The lock is released by this file's userAppExit (libnx's hook, run by
 * the process exit after the atexit handlers: the thread count, the logs' close and the clean-exit marker), so a
 * system exit request cannot end the process before its clean exit is written (ruling M4b-R4/R5 as amended). */
void nx_launcher_services_exit(void);

/* M4b fix round 6, at Play while borealis is still up: closes only the socket service (if open), so bsd lets go of
 * its transfer memory while the launcher can still say why it will not start the game. nx_launcher_services_exit then
 * skips it. Logs "nx: launcher services: socket closed at Play ...". nifm stays open: borealis' status bar asks it
 * for the network state, and it lends no heap. */
void nx_launcher_services_close_sockets(void);

/* L7, at a Play the fail-safe refused (host::play_commit, main thread, borealis up), when nx_reopen_sockets_action
 * (nx_pure.h) says so: opens the socket service again if nx_launcher_services_close_sockets closed it, so the downloads
 * carry on while the launcher stays up; nothing when it is open. nx_launcher_services_exit closes it after borealis, as
 * it does any open service. Logs "nx: launcher services: socket opened again after a refused Play ..." (or the
 * failure, with its result code). Returns 1 when the socket service is open afterwards. */
int nx_launcher_services_reopen_sockets(void);
/* 1 when the socket service is open (nx_launcher_services_init opened it and nothing has closed it since). */
int nx_launcher_services_sockets_open(void);

/* M4b fix round 5, launcher mode only: after nx_launcher_services_exit, before nx_launcher_run returns (so before
 * exit()). Walks the malloc arena (the loader's heap override, which the next load of this NRO reuses at the same
 * addresses) with svcQueryMemory and, at most wait_ms, waits while a block is still lent or IPC-mapped (nx_pure.h,
 * nx_lease_kinds): libnx's tmemClose hands the socket service's transfer memory back to malloc before the service has
 * let go of it. Round 6: the registered threads' stacks (heap that threadCreate mirrored, so lent until threadClose)
 * are taken out of each block first, each one only when its mirror is there to see (round 6 fix: else it counts as a
 * lease, a false alarm rather than a hidden lease); they are never waited for (nx_exit.c's way out deals with every
 * thread). Logs
 * what it found ("nx: launcher exit: heap leases: ..."), how long it waited and what was still held. wait_ms 0 only
 * looks. *checked (may be NULL): 1 when the arena could be walked, 0 when the loader gave no heap override. Returns the
 * number of blocks still waited for at the end (0: none). */
unsigned nx_launcher_heap_leases(unsigned wait_ms, int *checked);
/* The same count, one quiet pass, no wait and no log (the fail-safe's wait for HOME -> Close follows it). */
unsigned nx_launcher_heap_leases_now(void);

/* M4b fix round 6, the lease watch (main thread): around an operation that may lend heap to a service (the sockets'
 * open, audren's open, the system keyboard), begin takes the arena's lent pieces and end takes them again; what is
 * lent after and not before (thread stacks left out) is remembered under what (a string literal: it is kept) and
 * logged as "nx: launcher: lease watch: <what> holds 0x<addr> +0x<size> (<kb> KB) ...". Device-mapped heap new in
 * the watch is logged too ("... <what> device-maps ...: logged only, not waited for"). Watches nest; the outermost
 * one counts. C++ uses NxLeaseWatch (below), so a throw cannot leave a watch open. */
void nx_launcher_lease_watch_begin(void);
void nx_launcher_lease_watch_end(const char *what);

/* M4b fix round 6, at Play while borealis is still up, after the menu sounds and the sockets were closed: waits at
 * most wait_ms while any watched lease is still lent or IPC-mapped. Only the watched ones: with borealis up the arena
 * also holds what it still uses (the GPU driver's transfer memory, the input's), which the teardown gives back and the
 * check after it covers. Logs one line ("nx: launcher: Play check: ..."). *still: the watched leases still held at the
 * end; *bytes: their size. Returns 1 when checked, 0 when the loader gave no heap override (nothing known). */
int nx_launcher_play_leases(unsigned wait_ms, unsigned *still, unsigned long long *bytes);
/* L7 fix round 1, after a refused Play: one quiet pass over the arena. 1 when a lease the watch recorded for "socket"
 * (the socket service's transfer memory) is still lent or IPC-mapped, 0 when not, -1 when unknown (no heap override). */
int nx_launcher_socket_lease_held(void);

/* libnx's weak userAppExit (called by __appExit, inside __libnx_exit), defined here: the game NRO has no other.
 * appletUnlockExit when nx_launcher_services_init's appletLockExit succeeded, else nothing (game mode). A stub-launcher
 * build does not compile this file, so it has no userAppExit, as in M4a. */
void userAppExit(void);

/* Before nx_launcher_services_init: 0 leaves the exit lock out (FF7NX_L_EXITLOCK=0, a launcher A/B switch). */
void nx_launcher_services_set_exit_lock(int on);

#ifdef __cplusplus
}

/* The lease watch for C++ callers, as a scope: begin when made, end when the scope is left, by a return or an
 * exception alike (a throw between begin and end would otherwise leave the watch depth raised, and every later watch
 * would count for nothing). what: a string literal (it is kept). */
class NxLeaseWatch
{
  public:
    explicit NxLeaseWatch(const char *what) : what_(what) { nx_launcher_lease_watch_begin(); }
    ~NxLeaseWatch() { nx_launcher_lease_watch_end(what_); }
    NxLeaseWatch(const NxLeaseWatch &) = delete;
    NxLeaseWatch &operator=(const NxLeaseWatch &) = delete;

  private:
    const char *what_;
};
#endif
#endif
