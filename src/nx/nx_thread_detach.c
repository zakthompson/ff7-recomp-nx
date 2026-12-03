/* pthread_detach on the Switch (M3 task 1). devkitA64's libsysbase pthread_detach tail-calls the weak
 * __syscall_thread_detach when something defines it, else returns ENOSYS (88): libounce defines none, so
 * std::thread::detach() threw and aborted. This is that hook. pthread_t is the libnx Thread* libounce's
 * __syscall_thread_create made (platform map E.1), the key of the thread registry (nx_exit.c).
 *
 * Detach only marks the registry entry: the thread still runs on that Thread's stack, so nothing is closed or freed
 * here. The main thread's pump joins the thread once it has ended (nx_exit_reap_detached): the join returns at once,
 * closes the handle and frees the struct, and the wrapped threadClose drops the entry, so detached threads neither
 * leak nor fill the registry (256 would force svcExitProcess at the exit).
 *
 * The signature is PROVISIONAL, inferred from the tail call (the argument and the result pass straight through);
 * console check Q-M3-1 confirms it.
 *
 * The object must be named at the link (a weak reference pulls no archive member in): the NRO executables list
 * $<TARGET_OBJECTS:nx_thread_detach>. The bring-up NRO has no registry: nx_exit_mark_detached is then absent (weak)
 * and the detach only returns 0. */
#include <pthread.h>

int nx_exit_mark_detached(void *thread) __attribute__((weak));   /* nx_exit.c, the game NRO only */
int __syscall_thread_detach(pthread_t t);

int __syscall_thread_detach(pthread_t t)
{
    if (nx_exit_mark_detached) nx_exit_mark_detached((void *)t);
    return 0;
}
