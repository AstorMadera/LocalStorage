/*
 * LocalStorage - project folders backup to an external drive
 * File:    busymap.cpp
 * Author:  Astor
 * Created: 13.12.2026   Version: 1.0   Modified: 13.12.2026
 */
#include "busymap.h"
#include "controller.h"
#include "format.h"
#include "platform.h"
#include "types.h"

namespace busymap {

namespace {
using A = BusyActivity;
using I = ActivityInfo;

int reasonsOf(const ActivityInfo &a)
{
    int r = 0;
    if (a.reasons & I::EngineFinishing)
        r |= A::EngineBusy;
    if (a.reasons & I::DriveOptimizing)
        r |= A::Defragmenting;
    if (a.reasons & I::CategoryPaused)
        r |= A::CategoryPaused;
    if (a.reasons & I::FolderPaused)
        r |= A::FolderPaused;
    if (a.reasons & I::DriveMissing)
        r |= A::DriveMissing;
    if (a.reasons & I::PlanShown)
        r |= A::PlanShown;
    if (a.reasons & I::ComputerBusy) {
        if (a.blockers & platform::BlockUser)
            r |= A::UserActive;
        if (a.blockers & platform::BlockCpu)
            r |= A::CpuBusy;
        if (a.blockers & platform::BlockDisk)
            r |= A::DiskBusy;
        if (a.blockers & platform::BlockBattery)
            r |= A::OnBattery;
        if (a.blockers & platform::BlockFullScreen)
            r |= A::FullScreen;
        if (!(r & (A::UserActive | A::CpuBusy | A::DiskBusy | A::OnBattery | A::FullScreen)))
            r |= A::ComputerBusy;
    }
    return r;
}

// Why queued jobs wait (pauses hold work outside the queue: not a reason of a queued job).
constexpr int kQueueWaits = A::Defragmenting | A::DriveMissing | A::PlanShown;

// The job of a JobKind of the controller (stoppingKind, queuedKind); Idle for NoJob.
A::Kind jobOfKind(I::JobKind k)
{
    switch (k) {
    case I::NoJob:
        break;
    case I::CheckJob:
        return A::Checking;
    case I::SyncJob:
        return A::Copying;
    case I::VerifyJob:
        return A::Verifying;
    case I::MoveJob:
        return A::Moving;
    case I::RepairJob:
        return A::Repairing;
    }
    return A::Idle;
}

// The drive not connected (DriveMissing) and the drive being optimized (DriveOptimizing,
// Optimizing), each named under its own reason. `drive` is the controller's older field: with
// both reasons it is the drive being optimized.
QString missingDriveOf(const ActivityInfo &a)
{
    if (!(a.reasons & I::DriveMissing))
        return {};
    if (!a.driveMissing.isEmpty())
        return a.driveMissing;
    const bool optimizing = (a.reasons & I::DriveOptimizing) || a.kind == I::Optimizing;
    return optimizing ? QString() : a.drive;
}

QString optimizingDriveOf(const ActivityInfo &a)
{
    if (!(a.reasons & I::DriveOptimizing) && a.kind != I::Optimizing)
        return {};
    return !a.driveOptimizing.isEmpty() ? a.driveOptimizing : a.drive;
}
}

bool measuredInBytes(BusyActivity::Kind k)
{
    return k == A::Copying || k == A::Verifying || k == A::Moving || k == A::Repairing;
}

BusyActivity toBusy(const ActivityInfo &a, const Extras &x)
{
    if (a.kind == I::Idle) {
        A s;
        if (x.sizing) {
            s.kind = A::Sizing;
            s.category = x.sizingCategory;
            s.folder = x.sizingFolder;
        }
        return s;
    }
    A b;
    b.category = a.setName;
    b.folder = a.folder;
    b.folders = a.folders;
    b.target = a.target;
    b.background = a.background;
    b.why = a.why;
    b.filesDone = a.filesDone;
    b.filesTotal = a.filesTotal;
    b.bytesDone = a.bytesDone;
    b.bytesTotal = a.bytesTotal;
    b.detail = a.currentFile;
    b.queued = a.queue;
    b.reasons = reasonsOf(a);
    b.idleSecs = a.idleSecs;
    b.cpuPercent = a.cpuPercent;
    b.diskPercent = a.diskPercent;
    b.drive = missingDriveOf(a);
    b.driveOptimizing = optimizingDriveOf(a);
    b.pausedSets = a.pausedSets;
    switch (a.kind) {
    case I::Idle:
        break;
    case I::Queued:
        if (a.queue.isEmpty()) {
            b.kind = A::Paused;   // only work held by pauses waits
            b.reasons &= A::CategoryPaused | A::FolderPaused;
        } else {
            // The first job of the queue is the one that waits; the rest wait after it.
            b.queued = a.queue.mid(1);
            b.reasons &= kQueueWaits;
            if (b.reasons) {
                b.kind = A::Waiting;
                b.job = jobOfKind(a.queuedKind);
                b.background = b.job == A::Checking && a.queuedBackground;
            } else {
                b.kind = A::Queued;
            }
        }
        break;
    case I::Checking:
        b.kind = A::Checking;
        break;
    case I::Preparing:
        b.kind = A::Preparing;
        break;
    case I::Copying:
        b.kind = A::Copying;
        break;
    case I::Removing:
        b.kind = A::Removing;
        break;
    case I::Finishing:
        b.kind = A::Finishing;
        break;
    case I::Verifying:
        b.kind = A::Verifying;
        break;
    case I::VerifyFinishing:
        b.kind = A::VerifyFinishing;
        break;
    case I::Moving:
        b.kind = A::Moving;
        break;
    case I::Repairing:
        b.kind = A::Repairing;
        break;
    case I::Stopping: {
        b.kind = A::Stopping;
        b.job = jobOfKind(a.stoppingKind);
        if (b.job == A::Idle)
            b.job = x.lastJob;
        else
            b.background = b.job == A::Checking && a.stoppingBackground;
        break;
    }
    case I::Waiting:
        b.kind = A::Waiting;
        b.job = A::Checking;
        break;
    case I::Optimizing:
        b.kind = A::Optimizing;
        break;
    }
    if (measuredInBytes(b.kind))
        b.bytesPerSec = x.bytesPerSec;
    return b;
}

BusyActivity resultOf(const RunResult &r)
{
    A b;
    if (r.status == RunResult::Cancelled || r.status == RunResult::Stopped)
        return b;
    b.category = r.setName;
    b.folders = r.folders;
    if (r.verification()) {
        b.job = A::Verifying;
        const int problems = r.damaged + r.missing;
        if (r.status == RunResult::Failed) {
            b.kind = A::Failed;
            b.detail = r.message.isEmpty() ? QString("докладніше - у журналі категорії")
                                           : r.message;
        } else if (problems > 0 || !r.errors.isEmpty()) {
            b.kind = A::Failed;
            QStringList parts;
            if (r.damaged > 0)
                parts << "пошкоджено " + fmt::files(r.damaged);
            if (r.missing > 0)
                parts << "відсутніх файлів: " + QString::number(r.missing);
            if (parts.isEmpty())
                parts << "проблем: " + QString::number(r.errors.size());
            b.detail = parts.join(", ") + " - звіт у журналі категорії";
        } else {
            b.kind = A::Done;
            b.filesDone = r.checked;
        }
        return b;
    }
    b.job = A::Copying;
    switch (r.status) {
    case RunResult::Ok:
    case RunResult::Nothing:
        b.kind = A::Done;
        b.filesDone = r.copied;
        b.bytesDone = r.bytes;
        if (r.copied == 0)
            b.detail = r.removed > 0 ? "прибрано " + fmt::files(r.removed)
                                     : QString("змін не було");
        break;
    case RunResult::Partial:
        b.kind = A::Failed;
        b.detail = QString("не скопійовано: %1 - звіт у журналі категорії")
                       .arg(fmt::files(int(r.errors.size())));
        break;
    default:   // Failed
        b.kind = A::Failed;
        b.detail = r.message.isEmpty() ? QString("докладніше - у журналі категорії")
                                       : r.message;
        break;
    }
    return b;
}

BusyActivity moveResult(const QString &fromName, const QString &folder, const QString &toName,
                        const QString &error)
{
    A b;
    b.kind = error.isEmpty() ? A::Done : A::Failed;
    b.job = A::Moving;
    b.category = fromName;
    b.folder = folder;
    b.target = toName;
    b.detail = error;
    return b;
}

BusyActivity repairResult(const QString &setName, const QString &error)
{
    A b;
    if (error.isEmpty())
        return b;   // a sync of the repaired folders follows
    b.kind = A::Failed;
    b.job = A::Repairing;
    b.category = setName;
    b.detail = error;
    return b;
}

// ---------------------------------------------------------------------------------------------

bool isJob(const BusyActivity &a)
{
    switch (a.kind) {
    case A::Idle:
    case A::Done:
    case A::Failed:
    case A::Sizing:    // the folder tree, not a job
    case A::Paused:    // work held by the user
    case A::Queued:    // waits for its turn: nothing runs
    case A::Waiting:   // waits for a drive, the computer, a decision
        return false;
    case A::Checking:
        return !a.background;   // an automatic check is not something the user started
    default:
        break;
    }
    return true;
}

void ResultHold::set(const BusyActivity &result, const BusyActivity &ended, qint64 ms)
{
    expire(ms);
    if (result.kind != A::Done && result.kind != A::Failed) {
        m_result = A();
        return;
    }
    // A failure of another category is not lost under a newer Done: it comes back after it.
    if (m_result.kind == A::Failed && m_result.category != result.category)
        m_behind = m_result;
    else if (m_behind.category == result.category)
        m_behind = A();
    m_result = result;
    m_ended = ended;
    m_at = ms;
}

void ResultHold::expire(qint64 ms)
{
    if (m_result.kind == A::Done && ms - m_at >= kDoneMs) {
        m_result = m_behind;
        m_behind = A();
    }
}

bool ResultHold::active(qint64 ms)
{
    expire(ms);
    return active();
}

qint64 ResultHold::changesAt() const
{
    return m_result.kind == A::Done ? m_at + kDoneMs : -1;
}

void ResultHold::clear()
{
    m_result = A();
    m_behind = A();
}

BusyActivity ResultHold::apply(const BusyActivity &now, qint64 ms)
{
    expire(ms);
    if (!active())
        return now;
    if (!isJob(now))
        return m_result;   // pauses, the queue, waits, background checks do not hide it
    // The job that ended, reported once more: still the result.
    const bool ended = now.kind == m_ended.kind && now.job == m_ended.job
                       && now.category == m_ended.category;
    if (ended && ms - m_at < 2000)
        return m_result;
    // A job runs. A Done has been seen (it is gone); a failure stays until a job of its own
    // category starts (or the user clicks it): while another category works, that work shows.
    if (m_behind.kind != A::Idle && m_behind.category == now.category)
        m_behind = A();
    if (m_result.kind == A::Done || m_result.category == now.category) {
        m_result = m_behind;
        m_behind = A();
        if (m_result.kind != A::Idle && m_result.category == now.category)
            m_result = A();
    }
    return now;
}

// ---------------------------------------------------------------------------------------------

void SpeedMeter::reset()
{
    m_key.clear();
    m_bytes = m_seen = -1;
    m_at = m_movedAt = 0;
    m_rate = 0;
}

double SpeedMeter::feed(const QString &key, qint64 bytes, qint64 ms)
{
    if (key != m_key || m_bytes < 0 || bytes < m_seen) {
        m_key = key;
        m_bytes = m_seen = bytes;
        m_at = m_movedAt = ms;
        m_rate = 0;
        return 0;
    }
    if (bytes > m_seen) {
        m_seen = bytes;
        m_movedAt = ms;
    }
    if (ms - m_at >= 500) {
        const double inst = 1000.0 * double(bytes - m_bytes) / double(ms - m_at);
        m_rate = m_rate <= 0 ? inst : 0.7 * m_rate + 0.3 * inst;
        m_at = ms;
        m_bytes = bytes;
    }
    if (ms - m_movedAt >= 3000)
        m_rate = 0;   // stalled: no speed rather than a stale one
    return rate();
}

} // namespace busymap
