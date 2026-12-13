/*
 * LocalStorage - project folders backup to an external drive
 * File:    engine.h
 * Author:  Astor
 * Created: 04.12.2026   Version: 1.1   Modified: 04.12.2026
 */
#pragma once

#include "backupset.h"
#include "throttle.h"
#include "types.h"

#include <QObject>
#include <atomic>

class Manifest;
namespace FolderGuard {
struct CopyInfo;
}
namespace marker {
struct DriveCategory;
}

// Worker living in its own thread: scans, plans, copies and verifies copies.
class Engine : public QObject
{
    Q_OBJECT
public:
    explicit Engine(QObject *parent = nullptr);

    // The job running stops (read by the scanner, planner, copier and verifier). Set it through
    // requestStop(): a job in background mode would notice it only late.
    std::atomic_bool cancelFlag{false};
    // Holds the copier and the verifier between files while set. The app no longer pauses
    // the engine (a category is paused by stopping its job, Controller::pauseSet); kept for
    // the copier and verifier interfaces and their tests.
    std::atomic_bool pauseFlag{false};
    // Any thread: the job running stops as soon as it can (cancelFlag), is not held (pauseFlag)
    // and gets normal priority at once (Throttle::hurry; in background mode a stop may
    // otherwise be noticed minutes late). The next job is not affected: each clears cancelFlag
    // and a check begins in its own mode (Throttle::begin clears the hurry).
    void requestStop();
    // Any thread, right before a job is queued to the engine's thread (Controller): a stop asked
    // from now on is for that job even if it comes before the job begins - the job then does
    // not clear cancelFlag (it would lose the stop). Called directly, without it, a job clears
    // cancelFlag as it begins. A throttle mode set from now on (throttle().setMode) is for that
    // job too, even before it begins; one set before is forgotten (Throttle::clearPendingMode).
    void armJob();

    static QString destRoot(const BackupSet &set, const DriveInfo &drive);
    // While files are copied, the manifest is written to the drive at most this often.
    static constexpr qint64 kManifestSaveMs = 60000;
    // Plan::error of a plan whose scan was cancelled: no result, not an error to show.
    static QString cancelledError() { return QStringLiteral("Скасовано."); }

    // The check of changes, folder by folder: plans each of `sources` (folders of set) on its
    // own and reports it with folderChecked as soon as it is known, so a check stopped half-way
    // keeps what it found. The manifest is read once (at normal priority: Throttle::NormalIo)
    // and the descriptions of other categories on the drive once. mode paces the scan and the
    // plan (Throttle; once per directory and every 256 files). Ends with checkFinished.
    void checkFolders(const BackupSet &set, const DriveInfo &drive, const QStringList &sources,
                      Throttle::Mode mode);
    // only: sync just these folders of the category; the rest of the copy is left as is.
    void prepare(const BackupSet &set, const DriveInfo &drive, const QStringList &only = {});
    // Fails before it writes anything when the list of the copy on the drive is there but
    // cannot be read or is damaged (none yet: the first sync).
    void execute(const BackupSet &set, const DriveInfo &drive, const Plan &plan, bool automatic);
    // only: as in prepare (folders paused by the user are left out of an automatic run).
    // Stopped while it plans: RunResult::Cancelled.
    void runAuto(const BackupSet &set, const DriveInfo &drive, const QStringList &only = {});
    // Verifies the copy on the drive (Verifier::run): quick, or full (deep) with checksums;
    // only: just these folders of the category. Ends with verified().
    void verify(const BackupSet &set, const DriveInfo &drive, bool deep,
                const QStringList &only = {});

    Plan buildPlan(const BackupSet &set, const DriveInfo &drive, const QStringList &only = {});

    // What a plan does in subfolder `label` (files to copy, their size, files to remove, empty
    // folders to make or remove).
    struct FolderCount {
        int files = 0;
        qint64 bytes = 0;
        int removed = 0;
        int dirs = 0;
    };
    static FolderCount countIn(const Plan &p, const QString &label);
    // Files of the copy in subfolders that are neither folders of set nor kept copies: a
    // sync of the whole category removes them (folders taken out of the category).
    static int orphans(const Plan &p, const BackupSet &set);

    // Paces the scan of checkFolders. setMode() may be called from any thread.
    Throttle &throttle() { return m_throttle; }

signals:
    void prepared(const QString &setId, const Plan &plan, const Verdict &verdict);
    void progress(const QString &setId, const Progress &p);
    void finished(const RunResult &result);
    void verified(const RunResult &result);
    // checkFolders: one folder checked (error: it could not be; the counts are then 0). dirs:
    // empty folders a sync makes in the copy or removes from it (FolderCount::dirs).
    void folderChecked(const QString &setId, const QString &source, int files, qint64 bytes,
                       int removed, const QString &error, int dirs);
    // checkFolders ended. cancelled: stopped before all folders were checked; orphans: see
    // orphans() (-1 when unknown); error: the copy could not be read at all.
    void checkFinished(const QString &setId, bool cancelled, int orphans, const QString &error);
    // The check waits for the computer to become idle (Throttle::WhenIdle), or goes on.
    void checkWaiting(const QString &setId, bool waiting);

private:
    // buildPlan on a manifest already read (m: the files of the copy the plan may touch,
    // info: of the whole copy; sharing: marker::sharing of set, read for the run).
    // *cancelled: the scan or the plan was stopped (the plan is no result). exact: the scan
    // asks every file for its size and time (Scanner::Mode::Exact), for a plan that is run;
    // a check, which copies nothing, takes them from the folders' listings.
    Plan planWith(const BackupSet &set, const DriveInfo &drive, const QStringList &only,
                  const Manifest &m, const FolderGuard::CopyInfo &info,
                  const QVector<marker::DriveCategory> &sharing, bool *cancelled,
                  bool exact = true);

    // A job begins: cancelFlag cleared, unless armJob() came first (then a stop asked since
    // stays).
    void startJob();

    Throttle m_throttle;
    QString m_checkSet;   // category of the check running (checkWaiting)
    std::atomic_bool m_armed{false};
};
