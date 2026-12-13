/*
 * LocalStorage - project folders backup to an external drive
 * File:    throttle.cpp
 * Author:  Astor
 * Created: 13.12.2026   Version: 1.1   Modified: 13.12.2026
 */
#include "throttle.h"

#include <QtGlobal>
#include <algorithm>

static const std::chrono::milliseconds kSlice(100);   // sleep step while blocked

Throttle::Throttle(LoadFn load, const platform::IdlePolicy &policy)
    : m_load(load ? std::move(load) : LoadFn(&platform::systemLoad)), m_policy(policy)
{
}

Throttle::~Throttle()
{
    end();
}

void Throttle::setSampleIntervalMs(int ms)
{
    m_interval = std::chrono::milliseconds(std::max(10, ms));
}

void Throttle::setMode(Mode mode)
{
    m_requested.store(mode);
    m_pending.store(mode);   // for a job that has not begun yet
    if (mode == Fast)
        kick();
}

void Throttle::clearPendingMode()
{
    m_pending.store(-1);
}

void Throttle::hurry()
{
    m_hurry.store(true);
    kick();
}

// Any thread: restores the worker's priorities now if it is in background mode.
void Throttle::kick()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_handle && m_bgNow.load()) {
        platform::boostThread(m_handle);
        m_kicked.store(true);
    }
}

platform::SystemLoad Throttle::lastLoad() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_lastLoad;
}

void Throttle::begin(Mode mode)
{
    if (m_begun)
        end();
    m_begun = true;
    m_thread = std::this_thread::get_id();
    m_applied = Fast;
    m_inBackground = false;
    m_suspended = false;
    m_hurry.store(false);
    m_kicked.store(false);
    m_normalIo = 0;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_handle = platform::openCurrentThread();
    }
    // A mode set since the job was armed (setMode before begin) wins over the one it began
    // with: it was asked later.
    const int pending = m_pending.exchange(-1);
    if (pending >= 0)
        mode = Mode(pending);
    m_requested.store(mode);
    // setMode() may have come between the exchange and the store: it is the later request.
    const int late = m_pending.exchange(-1);
    if (late >= 0) {
        mode = Mode(late);
        m_requested.store(mode);
    }
    apply(mode);
}

void Throttle::end()
{
    if (!m_begun)
        return;
    if (m_inBackground && std::this_thread::get_id() != m_thread)
        qWarning("Throttle::end() called from another thread; the worker thread stays "
                 "in background mode");
    setBackground(false);
    m_suspended = false;
    m_begun = false;
    m_applied = Fast;
    setWaiting(false);
    setBlockers(0);
    std::lock_guard<std::mutex> lock(m_mutex);
    platform::closeThread(m_handle);
    m_handle = 0;
}

Throttle::NormalIo::NormalIo(Throttle &t) : m_t(t)
{
    if (!m_t.m_begun || std::this_thread::get_id() != m_t.m_thread)
        return;
    ++m_t.m_normalIo;
    m_left = m_t.m_inBackground;
    m_t.setBackground(false);
}

Throttle::NormalIo::~NormalIo()
{
    if (!m_t.m_begun || std::this_thread::get_id() != m_t.m_thread || m_t.m_normalIo == 0)
        return;
    if (--m_t.m_normalIo == 0 && m_left && m_t.m_applied != Fast && !m_t.m_suspended)
        m_t.setBackground(true);
}

// Worker thread: enters or leaves Windows background mode.
void Throttle::setBackground(bool on)
{
    if (on && !m_inBackground && m_useBackground && !m_hurry.load() && m_normalIo == 0) {
        m_inBackground = platform::setThreadBackground(true);
        m_bgNow.store(m_inBackground);
        // hurry() may have come between the check and the call: it found the thread not in
        // background mode yet and did nothing, so undo it here.
        if (m_inBackground && m_hurry.load())
            setBackground(false);
    } else if (!on && m_inBackground) {
        m_bgNow.store(false);
        if (std::this_thread::get_id() == m_thread)
            platform::setThreadBackground(false);
        m_inBackground = false;
        m_kicked.store(false);
    }
}

// Worker thread: switches to the mode.
void Throttle::apply(Mode mode)
{
    setBackground(mode != Fast);
    m_suspended = false;
    if (mode == WhenIdle && m_applied != WhenIdle)
        m_sampled = false;   // judge the load afresh
    if (mode != WhenIdle) {
        setWaiting(false);
        setBlockers(0);
    }
    m_applied = mode;
}

void Throttle::setWaiting(bool on)
{
    if (m_waiting.exchange(on) != on && m_onWaiting)
        m_onWaiting(on);
}

void Throttle::setBlockers(platform::Blockers b)
{
    if (m_blockers.exchange(b) != b && m_onBlockers)
        m_onBlockers(b);
}

bool Throttle::pace(const std::atomic_bool *cancel)
{
    if (cancel && cancel->load()) {
        // The cleanup after a cancel runs at normal priority.
        if (m_begun && std::this_thread::get_id() == m_thread && m_inBackground) {
            setBackground(false);
            m_applied = Fast;   // a pace() without cancel applies the mode again
        }
        return false;
    }
    if (!m_begun)
        return true;
    if (m_hurry.load() || m_kicked.load()) {
        // Priorities were restored from outside: leave the mode for real (or go back into
        // it below, when only setMode(Fast) came and was taken back meanwhile).
        setBackground(false);
        if (m_hurry.load()) {
            setWaiting(false);
            setBlockers(0);
            return true;
        }
        m_applied = Fast;
    }
    const Mode want = Mode(m_requested.load());
    if (want != m_applied)
        apply(want);
    if (m_applied != WhenIdle)
        return true;

    Clock::time_point now = Clock::now();
    // Fast path: allowed at the last sample, and it is recent.
    if (m_sampled && m_allowed && !m_suspended && now - m_lastSample < m_interval)
        return true;
    for (;;) {
        if (!m_sampled || now - m_lastSample >= m_interval) {
            const platform::SystemLoad load = m_load();
            const platform::Blockers b = platform::blockers(load, m_policy);
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                m_lastLoad = load;
            }
            m_allowed = b == 0;
            setBlockers(b);
            m_lastSample = now;
            m_sampled = true;
        }
        if (m_allowed) {
            setWaiting(false);
            if (m_suspended) {
                m_suspended = false;
                setBackground(true);
            }
            return true;
        }
        if (!m_suspended) {
            // Only sleeping now: normal priority keeps cancel and setMode() prompt.
            m_suspended = m_inBackground;
            setBackground(false);
        }
        setWaiting(true);
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(
            m_interval - (now - m_lastSample));
        std::this_thread::sleep_for(std::clamp(left, std::chrono::milliseconds(1), kSlice));
        if (cancel && cancel->load()) {
            setWaiting(false);
            setBlockers(0);
            return false;   // still out of background mode: the cleanup runs at once
        }
        if (m_hurry.load()) {
            m_suspended = false;
            setWaiting(false);
            setBlockers(0);
            return true;
        }
        const Mode w = Mode(m_requested.load());
        if (w != m_applied) {
            apply(w);
            if (m_applied != WhenIdle)
                return true;
        }
        now = Clock::now();
    }
}
