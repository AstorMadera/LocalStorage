/*
 * LocalStorage - project folders backup to an external drive
 * File:    busymap.h
 * Author:  Astor
 * Created: 13.12.2026   Version: 1.0   Modified: 13.12.2026
 */
#pragma once

#include "busyindicator.h"

struct ActivityInfo;
struct RunResult;

// From what the controller says (Controller::activity()) to what the activity indicator of the
// main window shows (BusyActivity). Pure functions and plain classes: no widgets, no clock of
// their own (times come in as arguments), so the tests drive them directly.
namespace busymap {

// How long a Done result is shown before the indicator goes back to idle (BusyIndicator fades
// Done by itself after the same time).
constexpr qint64 kDoneMs = 4000;

// What the window knows besides Controller::activity().
struct Extras {
    double bytesPerSec = 0;   // SpeedMeter of the running job; 0: unknown
    // The job shown last before a Stopping whose job the controller does not name (NoJob).
    BusyActivity::Kind lastJob = BusyActivity::Idle;
    // The folder tree counts folder sizes (SourceTree::sizing): shown only when idle.
    bool sizing = false;
    QString sizingCategory;
    QString sizingFolder;
};

// The indicator's state for `a`. Mapping (ActivityInfo -> BusyActivity):
//   Idle             -> Idle, or Sizing when x.sizing (category/folder from x)
//   Queued           -> queue empty (only work held by pauses): Paused (CategoryPaused,
//                       FolderPaused, pausedSets);
//                       reasons DriveOptimizing / DriveMissing / PlanShown: Waiting, job =
//                       queuedKind (queuedBackground), queued = the other labels;
//                       otherwise Queued, queued = the other labels
//   Checking         -> Checking (background, why)
//   Preparing .. Repairing (Copying, Removing, Finishing, Verifying, VerifyFinishing, Moving)
//                    -> the same kind; bytesPerSec for the kinds measured in bytes
//   Stopping         -> Stopping, job = stoppingKind (stoppingBackground), else x.lastJob
//   Waiting          -> Waiting, job Checking (background), reasons from the blockers
//                       (BlockUser UserActive, BlockCpu CpuBusy, BlockDisk DiskBusy, BlockBattery
//                       OnBattery, BlockFullScreen FullScreen; none known: ComputerBusy) with
//                       idleSecs, cpuPercent, diskPercent
//   Optimizing       -> Optimizing (driveOptimizing)
// Reasons: DriveOptimizing Defragmenting, DriveMissing DriveMissing, PlanShown PlanShown,
// CategoryPaused CategoryPaused, FolderPaused FolderPaused, EngineFinishing EngineBusy,
// ComputerBusy as above, NothingToDo none. Everything else is copied: setName category,
// folder, folders, target, files and bytes, currentFile detail, queue queued, pausedSets.
// Drives, each under its own reason (two different drives are both named): drive =
// driveMissing for DriveMissing; driveOptimizing = driveOptimizing for DriveOptimizing and
// Optimizing. `drive` of an older caller fills an empty one (with both reasons only the drive
// being optimized). No labels are parsed: the jobs come from the controller's kinds.
BusyActivity toBusy(const ActivityInfo &a, const Extras &x = {});

// The indicator's result after a sync or a verification: Done or Failed (job Copying for a
// sync, Verifying for a verification); Idle when there is nothing to show (cancelled, stopped).
BusyActivity resultOf(const RunResult &r);
// ... after a move (Controller::folderMoved); error empty: moved.
BusyActivity moveResult(const QString &fromName, const QString &folder, const QString &toName,
                        const QString &error);
// ... after a repair that failed (Controller::repaired with an error); Idle without one.
BusyActivity repairResult(const QString &setName, const QString &error);

// Whether `a` is a job that hides a result: something runs that the user started or awaits.
// Not jobs: Idle, Done, Failed, Sizing (the folder tree), Paused (held work), Queued and
// Waiting (nothing runs: a drive, the computer, a decision is awaited) and an automatic
// (background) check of changes.
bool isJob(const BusyActivity &a);

// A result kept until it has been shown:
//  - Done for kDoneMs, or until a job (isJob) starts;
//  - Failed until a job of the same category starts or the user acknowledges it (clear(),
//    on a click of the indicator); while a job of another category runs, that job is shown
//    and the failure comes back after it; a newer Done of another category is shown for its
//    kDoneMs and then the failure again.
// Pauses, the queue, waits and background checks never hide a result. The job that ended may
// still be reported a moment after its result (the controller's activity is coalesced): that
// does not count as another job.
class ResultHold
{
public:
    // result: resultOf(); ended: the indicator's state before it (the job that ended); ms: now.
    void set(const BusyActivity &result, const BusyActivity &ended, qint64 ms);
    // What to show at ms instead of `now`; forgets a result as described above.
    BusyActivity apply(const BusyActivity &now, qint64 ms);
    // Whether a result is held at ms (a Done shown long enough expires here, not only in
    // apply()): the window asks this, not active(), before it uses the result's category.
    bool active(qint64 ms);
    // As held now, without expiring (a Done may be stale): prefer active(ms).
    bool active() const { return m_result.kind != BusyActivity::Idle; }
    // The result held (Idle: none); call active(ms) first.
    BusyActivity result() const { return m_result; }
    // When the result shown changes by time alone (a Done expires; a failure held behind it
    // comes back), in the ms of set(); -1: never. The window re-runs apply() then.
    qint64 changesAt() const;
    // The user has seen it (clicked the indicator): forgets the result and any held behind it.
    void clear();

private:
    void expire(qint64 ms);

    BusyActivity m_result;
    BusyActivity m_behind;   // a failure of another category under a newer Done
    BusyActivity m_ended;
    qint64 m_at = 0;
};

// Speed of a job measured in bytes, smoothed (as the progress panel does): a sample every
// 500 ms or more, 0.7 old + 0.3 new; no progress for 3 s: unknown again.
class SpeedMeter
{
public:
    // Bytes done of job `key` at ms; another key, or fewer bytes, starts over. Returns rate().
    double feed(const QString &key, qint64 bytes, qint64 ms);
    // Bytes a second, 0 when unknown.
    double rate() const { return m_rate > 1 ? m_rate : 0; }
    void reset();

private:
    QString m_key;
    qint64 m_bytes = -1;       // at the last sample
    qint64 m_seen = -1;        // the last fed
    qint64 m_at = 0;           // time of the last sample
    qint64 m_movedAt = 0;      // time bytes last grew
    double m_rate = 0;
};

// Kinds whose progress is in bytes (the speed is shown).
bool measuredInBytes(BusyActivity::Kind k);

} // namespace busymap
