// fs_priority.hpp - a thread's file requests at the console's background priority while a BackgroundFsPriority lives, for the
// big file work of Prepare (S1c Task 16) and of the launcher (its count of the mod cache): with pace_gate.hpp, what keeps the
// console itself going meanwhile.
#pragma once
#if defined(__SWITCH__)
#include <switch.h>
#endif

namespace ff7mods {

// The file priority of this thread's file system requests (S1c Task 16): background while it lives, so the console's own
// file work (the system's, the launcher's screen, sys-ftpd) goes first. fsSetPriority is per thread: libnx keeps it in a
// thread-local (fs.o's g_fsPriority, a TLS variable that every fsp-srv command of the thread sends as its priority:
// fs.h "all filesystem commands issued within the current thread"), so it changes nothing for the process's other
// threads. Before 5.0.0 it does nothing (fs.h: [5.0.0+]). libnx has no getter: the priority this restores is
// FsPriority_Normal, libnx's own initial value, which nothing else in this program changes (no other fsSetPriority call).
// So never one inside another on one thread: the inner one's end would end both. Restored on every way out (a return, an
// exception, a cancel). Nothing on other platforms.
struct BackgroundFsPriority {
    const bool on;
#if defined(__SWITCH__)
    explicit BackgroundFsPriority(bool set) : on(set) { if (on) fsSetPriority(FsPriority_Background); }
    ~BackgroundFsPriority() { if (on) fsSetPriority(FsPriority_Normal); }
#else
    explicit BackgroundFsPriority(bool set) : on(set) {}
    ~BackgroundFsPriority() {}
#endif
    BackgroundFsPriority(const BackgroundFsPriority &) = delete;
    BackgroundFsPriority &operator=(const BackgroundFsPriority &) = delete;
};

}  // namespace ff7mods
