// pace_gate.hpp - the pace of the mod cache's big file work (S1c Task 16): a big removal's (mods.cpp RemovePace) and
// Prepare's extraction's (PaceGate), so the console's file system service gets a break.
//
// Why: the file system service (fsp-srv, and the SD card behind it) is shared by every process. A back-to-back stream of
// requests with no gap stopped the launcher's clock, HOME, ping and FTP for its whole length: the unpaced 22 GB delete of
// Q-S1c-8 boot 1, and Prepare's 3 workers in Q-S1c-8 boot 0 (they kept writing for minutes: the card's file times).
#pragma once
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>

namespace ff7mods {

// The duty cycle: kPaceBurstMs of file work, then kPacePauseMs with none. The one definition (RemovePace's and
// PaceGate's); the launcher's cache_refresh.cpp keeps the same numbers for its own deletes.
constexpr int kPaceBurstMs = 20;
constexpr int kPacePauseMs = 5;

// The rule, with no clock and no lock of its own (the caller passes the time; PaceGate holds the lock; the unit tests
// drive it with a clock of their own). "Busy" is wall time with at least one file operation in flight, whoever's: once
// the busy time since the last break reaches `burst`, no operation starts until `pause` has passed with none in flight
// (the ones in flight end first). A gap of `pause` with none in flight that comes by itself (an entry's unpacking, a
// small file's turn) is a break too: the count starts again. Unpacking (CPU only) is never held back.
class PaceRule {
public:
    PaceRule(int64_t burst_ns, int64_t pause_ns) : burst_(burst_ns), pause_(pause_ns) {}

    // An operation is about to start at `now`: 0, it may (it is in flight from now on, until leave); else the ns to wait
    // before asking again (it is not in flight).
    int64_t enter(int64_t now) {
        if (!stopped_) {
            if (!pausing_) {
                if (in_flight_ == 0 && quiet_seen_ && now - quiet_since_ >= pause_) busy_ = 0;   // a break came by itself
                const int64_t busy = busy_ + (in_flight_ ? now - busy_since_ : 0);
                if (busy >= burst_) { pausing_ = true; pause_at_ = now; }
            }
            if (pausing_) {
                if (in_flight_) return pause_;                  // those in flight end first (PaceGate: leave wakes)
                const int64_t left = quiet_since_ + pause_ - now;
                if (left > 0) return left;
                end_pause(now);
            }
        }
        start(now);
        return 0;
    }
    // In flight at once, whatever the rule says (an operation inside one this thread already has in flight: waiting for
    // none in flight would wait for itself)
    void enter_now(int64_t now) { start(now); }
    void leave(int64_t now) {
        if (in_flight_ > 0 && --in_flight_ == 0) {
            busy_ += now - busy_since_;
            quiet_since_ = now;
            quiet_seen_ = true;
        }
    }
    // Never holds anything back again (the run stops: a cancel, a stop): a pause under way ends now
    void stop(int64_t now) {
        if (pausing_) end_pause(now);
        stopped_ = true;
    }
    bool pausing() const { return pausing_; }
    bool stopped() const { return stopped_; }
    int in_flight() const { return in_flight_; }
    unsigned long long pauses() const { return pauses_; }
    // Wall time the rule held file work back with none in flight (each pause from its start, or from the end of the last
    // operation in flight when it started, whichever is later, to its end)
    int64_t paused_ns() const { return paused_; }

private:
    void start(int64_t now) {
        if (in_flight_++ == 0) busy_since_ = now;
    }
    void end_pause(int64_t now) {
        const int64_t from = quiet_since_ > pause_at_ ? quiet_since_ : pause_at_;
        if (now > from) paused_ += now - from;
        pausing_ = false;
        busy_ = 0;
        pauses_++;
    }
    const int64_t burst_, pause_;
    int in_flight_ = 0;
    int64_t busy_since_ = 0, busy_ = 0, quiet_since_ = 0, pause_at_ = 0, paused_ = 0;
    bool quiet_seen_ = false, pausing_ = false, stopped_ = false;
    unsigned long long pauses_ = 0;
};

// The rule shared by Prepare's workers (the caller's thread one of them). Its mutex is held only to update the counts,
// never across a file operation (that would put the workers in single file: not the point); a worker held back waits on
// a condition variable for at most the time the rule names (woken early when the last operation in flight ends during a
// pause, when a pause ends, and at stop), so no worker waits forever: a pause ends `pause` after the last operation in
// flight ends, and stop() ends every wait. Off (FF7_PREPARE_PACE=0): enter and leave do nothing.
// No deadlock, on one rule: no thread waits for a lock while it holds an op in flight that a thread waiting for the
// gate can hold (an Op's scope takes none of Prepare's locks; the path index's own lock, inside some, is never held
// across a gate wait), so the ops in flight always drain and a pause always ends. The other way round is allowed:
// Prepare's mkdirs waits for the gate while it holds dir_mu (mods.cpp), safe because no Op takes dir_mu; taking dir_mu
// (or any lock held across a gate wait) inside an Op would deadlock.
class PaceGate {
public:
    using Clock = int64_t (*)();   // nanoseconds, any origin (the unit tests' own clock)
    static int64_t steady_now() {
        return (int64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }
    explicit PaceGate(bool on, Clock now = steady_now, int burst_ms = kPaceBurstMs, int pause_ms = kPacePauseMs)
        : on_(on), now_(now), rule_((int64_t)burst_ms * 1000000, (int64_t)pause_ms * 1000000) {}
    PaceGate(const PaceGate &) = delete;
    PaceGate &operator=(const PaceGate &) = delete;

    bool on() const { return on_; }
    // Before a file operation: returns once it may start (the ns this thread waited)
    int64_t enter() {
        if (!on_) return 0;
        int64_t waited = 0;
        std::unique_lock<std::mutex> l(mu_);
        ops_++;
        if (depth() > 0) {
            rule_.enter_now(now_());
        } else {
            const unsigned long long pauses0 = rule_.pauses();
            for (;;) {
                const int64_t t = now_();
                const int64_t wait = rule_.enter(t);
                if (wait == 0) break;
                cv_.wait_for(l, std::chrono::nanoseconds(wait));
                waited += now_() - t;
            }
            if (rule_.pauses() != pauses0) cv_.notify_all();   // this one ended the pause: the others go too
        }
        depth()++;
        return waited;
    }
    // After it (every enter has its leave: Op)
    void leave() {
        if (!on_) return;
        depth()--;
        std::lock_guard<std::mutex> l(mu_);
        rule_.leave(now_());
        if (rule_.pausing() && rule_.in_flight() == 0) cv_.notify_all();
    }
    // The run stops: nothing is held back again, and every waiter goes now
    void stop() {
        if (!on_) return;
        std::lock_guard<std::mutex> l(mu_);
        rule_.stop(now_());
        cv_.notify_all();
    }
    long long paused_ms() const {
        std::lock_guard<std::mutex> l(mu_);
        return (long long)(rule_.paused_ns() / 1000000);
    }
    unsigned long long pauses() const {
        std::lock_guard<std::mutex> l(mu_);
        return rule_.pauses();
    }
    // the file operations that went through it (0 when off)
    unsigned long long ops() const {
        std::lock_guard<std::mutex> l(mu_);
        return ops_;
    }

    // One file operation (or a few back to back), RAII: entered at construction (waited: the ns it was held back, which
    // the caller keeps out of its own timers), left at destruction, on every way out. A null gate: not paced.
    struct Op {
        PaceGate *g;
        int64_t waited;
        explicit Op(PaceGate *gate) : g(gate), waited(gate ? gate->enter() : 0) {}
        ~Op() { if (g) g->leave(); }
        Op(const Op &) = delete;
        Op &operator=(const Op &) = delete;
    };

private:
    // this thread's operations in flight (on any gate: a thread uses one gate at a time). A function-local thread_local
    // int: constant-initialised, no destructor (the console's exit path).
    static int &depth() {
        static thread_local int d = 0;
        return d;
    }
    const bool on_;
    const Clock now_;
    mutable std::mutex mu_;
    std::condition_variable cv_;
    PaceRule rule_;
    unsigned long long ops_ = 0;
};

}  // namespace ff7mods
