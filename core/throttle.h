/*
 * LocalStorage - project folders backup to an external drive
 * File:    throttle.h
 * Author:  Astor
 * Created: 13.12.2026   Version: 1.1   Modified: 13.12.2026
 */
#pragma once

#include "platform.h"

#include <atomic>
#include <chrono>
#include <functional>
#include <mutex>
#include <thread>

// Pacing of a long background job (the check scan) so that it does not slow the computer.
//
// One Throttle serves one worker thread: begin(), pace() and end() are called in that thread
// (Windows background mode can only be set for the calling thread). mode(), setMode() and
// waiting() may be called from any thread.
//
//   Throttle t;                        // or Throttle t(myLoadFn) in tests
//   Throttle::Scope scope(t, Throttle::WhenIdle);
//   for (each folder) {
//       if (!t.pace(&cancel))          // may block in WhenIdle mode
//           return;                    // cancelled
//       ...scan the folder...
//   }                                  // scope end: the thread leaves background mode
//
// Modes:
//   Fast        nothing changes; pace() only checks cancel.
//   Background  begin() puts the thread into Windows background mode (low CPU, disk I/O and
//               memory priority), end() restores it. pace() only checks cancel.
//   WhenIdle    Background, and pace() blocks while platform::mayRunWhenIdle() says no
//               (user active, other programs busy, on battery, full-screen app). While it
//               blocks waiting() is true; the thread leaves background mode while it only
//               sleeps (so cancel stays prompt) and re-enters it before pace() returns true.
//
// pace() is cheap when the job may run: it reads a steady clock and asks the load source at
// most once per sample interval (1 s). While blocked it sleeps in 100 ms slices, checking
// cancel and setMode() each slice, and re-asks the load source once per interval.
//
// Note: when the CPU is fully busy, a thread in background mode may get no CPU for seconds
// (seen: 5-7 s at 100 % CPU; Windows only now and then boosts a starved thread), and its disk
// I/O (very low priority) waits behind every other program's I/O on that disk. Its job slows
// down to almost nothing, which is the point, but a cancel would also be noticed only that
// late. So, when stopping the job, call hurry() right after setting the cancel flag: it gives
// the worker normal CPU, I/O and memory priority at once, from the calling thread, wherever
// the worker is (inside a long call too); its next pace() leaves background mode for good and
// returns at once. pace() also leaves background mode when it sees the cancel flag, so the
// cleanup after a cancel never runs in background mode. Still never wait for the worker on
// the GUI thread.
class Throttle
{
public:
    enum Mode { Fast, Background, WhenIdle };
    using LoadFn = std::function<platform::SystemLoad()>;
    using WaitingFn = std::function<void(bool waiting)>;

    // load: where the system load comes from; empty = platform::systemLoad.
    explicit Throttle(LoadFn load = {}, const platform::IdlePolicy &policy = {});
    // Calls end(); destroy it in the worker thread (or after end() was called there).
    ~Throttle();
    Throttle(const Throttle &) = delete;
    Throttle &operator=(const Throttle &) = delete;

    // Starts pacing in the calling thread. A second begin() without end() ends the first.
    // A mode set with setMode() since the last clearPendingMode() is taken instead of mode.
    void begin(Mode mode);
    // Leaves background mode and stops pacing. Must run in the thread that called begin();
    // from another thread it cannot restore that thread's priority (a warning is logged).
    void end();
    // Call often (once per folder). Returns false if *cancel is set (also while blocked),
    // true when the job may go on. Before begin() it only checks cancel.
    bool pace(const std::atomic_bool *cancel = nullptr);

    // Any thread: switches the mode of a running job; applied by the worker's next pace()
    // (within 100 ms if it is blocked: WhenIdle -> Fast/Background stops the wait at once).
    // Switching to Fast also restores the worker's priorities at once (boostThread), as hurry().
    // Before begin() it is kept for the job about to begin: begin() takes it instead of its
    // own mode (it was asked later), unless clearPendingMode() came after it.
    void setMode(Mode mode);
    // Any thread, when a job is queued (Engine::armJob): a mode set before now was for an
    // earlier job; the next begin() takes its own mode unless setMode() comes in between.
    void clearPendingMode();
    Mode mode() const { return Mode(m_requested.load()); }
    // Any thread: pace() is blocked now, waiting for the computer to become idle.
    bool waiting() const { return m_waiting.load(); }
    // Any thread: the job is being stopped (or must finish quickly): the worker gets normal
    // priorities NOW (even in the middle of a long call), never enters background mode again
    // until the next begin(), and its next pace() leaves the mode for good and does not block.
    // Call it right after setting the job's cancel flag. No effect when nothing runs; the next
    // begin() clears it.
    void hurry();
    bool hurried() const { return m_hurry.load(); }
    // Any thread: why pace() blocks now (platform::Blocker flags); 0 when not waiting.
    platform::Blockers blockers() const { return m_blockers.load(); }
    // Any thread: the load sample of the last decision (WhenIdle), for "why it waits" texts.
    platform::SystemLoad lastLoad() const;

    // Worker thread or before begin().
    void setPolicy(const platform::IdlePolicy &policy) { m_policy = policy; }
    platform::IdlePolicy policy() const { return m_policy; }
    // How often the load source is asked, ms (default 1000, minimum 10).
    void setSampleIntervalMs(int ms);
    // Whether Background/WhenIdle use Windows background mode (default true). Off: Background
    // is the same as Fast and WhenIdle only waits for idle. Set before begin().
    void setUseBackgroundMode(bool on) { m_useBackground = on; }
    // Called in the worker thread when waiting() changes. Set before begin().
    void setWaitingCallback(WaitingFn fn) { m_onWaiting = std::move(fn); }
    // Called in the worker thread when blockers() changes (also to 0 when the wait ends).
    // Set before begin().
    void setBlockersCallback(std::function<void(platform::Blockers)> fn)
    {
        m_onBlockers = std::move(fn);
    }

    // RAII: begin() in the constructor, end() in the destructor (same thread).
    class Scope
    {
    public:
        Scope(Throttle &t, Mode mode) : m_t(t) { m_t.begin(mode); }
        ~Scope() { m_t.end(); }
        Scope(const Scope &) = delete;
        Scope &operator=(const Scope &) = delete;

    private:
        Throttle &m_t;
    };

    // RAII, worker thread: normal priority for a stretch that reads the backup drive (the
    // manifest, the stats of the planner). On a USB HDD very low I/O priority means one request
    // at a time behind every other program's I/O; such a stretch can take minutes and cannot
    // be interrupted. Leaves background mode in the constructor, re-enters it in the destructor
    // if the job is still in Background/WhenIdle mode and not hurried. Nests; no-op before
    // begin() and in Fast mode.
    class NormalIo
    {
    public:
        explicit NormalIo(Throttle &t);
        ~NormalIo();
        NormalIo(const NormalIo &) = delete;
        NormalIo &operator=(const NormalIo &) = delete;

    private:
        Throttle &m_t;
        bool m_left = false;
    };

private:
    using Clock = std::chrono::steady_clock;

    void apply(Mode mode);
    void setBackground(bool on);
    void setWaiting(bool on);
    void setBlockers(platform::Blockers b);
    void kick();

    LoadFn m_load;
    platform::IdlePolicy m_policy;
    WaitingFn m_onWaiting;
    std::function<void(platform::Blockers)> m_onBlockers;
    std::chrono::milliseconds m_interval{1000};
    std::atomic<int> m_requested{Fast};
    std::atomic<int> m_pending{-1};       // setMode() for the next begin(); -1: none
    std::atomic_bool m_waiting{false};
    std::atomic_bool m_hurry{false};
    std::atomic_bool m_kicked{false};     // priorities restored from outside; re-sync in pace()
    std::atomic_bool m_bgNow{false};      // m_inBackground, readable from other threads
    std::atomic<int> m_blockers{0};
    mutable std::mutex m_mutex;           // m_handle (begin/end vs. kick) and m_lastLoad
    quintptr m_handle = 0;                // the worker thread, for platform::boostThread
    platform::SystemLoad m_lastLoad;
    // Worker-thread state.
    Mode m_applied = Fast;
    bool m_begun = false;
    bool m_useBackground = true;
    bool m_inBackground = false;   // the thread is in Windows background mode
    bool m_suspended = false;      // left background mode to wait; re-enter on resume
    int m_normalIo = 0;            // NormalIo scopes open
    std::thread::id m_thread;
    bool m_sampled = false;
    bool m_allowed = true;
    Clock::time_point m_lastSample;
};
