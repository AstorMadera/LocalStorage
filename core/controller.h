/*
 * LocalStorage - project folders backup to an external drive
 * File:    controller.h
 * Author:  Astor
 * Created: 04.12.2026   Version: 1.1   Modified: 04.12.2026
 */
#pragma once

#include "checkcache.h"
#include "config.h"
#include "drivewatcher.h"
#include "folderguard.h"
#include "engine.h"
#include "verifier.h"

#include <QElapsedTimer>
#include <QHash>
#include <QSet>
#include <QObject>
#include <QThread>
#include <QTimer>

// Runtime state of a set shown in the UI.
struct SetState {
    enum Phase { Idle, Queued, Checking, Preparing, Running, Verifying };
    Phase phase = Idle;
    // The check of changes (state()): totals over the folders whose cached result is fresh
    // (CheckCache), plus files of folders taken out of the category that a sync removes.
    bool checked = false;         // every folder has a fresh result, or checkError
    QString checkError;           // the category could not be checked at all
    int pendingFiles = 0;
    qint64 pendingBytes = 0;
    int pendingRemoved = 0;
    // Empty folders a sync makes in the copy or removes from it (Plan makeDirs, removeDirs):
    // work too, when no file is to be copied or removed.
    int pendingDirs = 0;
    QDateTime checkedAt;          // the oldest of the results
    int checkedFolders = 0;       // folders with a fresh result
    int unchecked = 0;            // folders without one
    QStringList failedFolders;    // "subfolder: why" - folders that could not be checked
    int orphans = 0;              // copy files of folders no longer in the category
    bool idleWait = false;        // the check waits for the computer to become idle
    bool userCheck = false;       // the check running was asked by the user (full speed)
    QString checkWhy;             // ... and why («ви щойно додали цю теку»), if known
    qint64 done = 0, total = 0;
    int files = 0, filesTotal = 0;
    QString current;
    QDateTime remindedAt;

    // What the running job does, by subfolder of the category (Progress).
    int stage = -1;               // Progress::Stage, -1: nothing running
    QString folder;               // subfolder being processed now
    QStringList waiting;          // subfolders with work later in this stage
    QStringList touched;          // subfolders with work in this run
    // All subfolders of the running job (its run: the plan's folders, those asked, or all of
    // the category): stages about the whole run (Compare, Finish) are shown at each of them.
    QStringList runFolders;
    // Result of the last sync or verification in this session, until the next one starts.
    QHash<QString, int> folderErrors;   // subfolder (lower case) -> errors; "" - the category
    QStringList folderDone;             // subfolders synced without errors
    QStringList queued;                 // subfolders whose sync waits in the queue (state())
    // Pause (state()): the category, or some of its folders, paused by the user.
    bool paused = false;                // the category is paused («Продовжити»)
    QStringList pausedFolders;          // subfolders paused
    bool held = false;                  // work stopped or held by a pause waits to go on
    bool heldVerify = false;            // ... a verification among it (it starts over)
    // What the marks of the last result are about, by subfolder (lower case; "" the category).
    enum ResultKind { NoResult, SyncResult, VerifyResult };
    QHash<QString, int> markKind;
    // «Виправити» after a verification: folders still to be synced, and whether all were.
    QStringList repairPending;          // sources
    bool verifyFixed = false;           // repaired and synced: verify again
};

// What the program is doing right now, for one indicator of the whole program
// (Controller::activity()). Plain data: Controller::describeActivity() makes it.
struct ActivityInfo {
    enum Kind {
        Idle,             // nothing runs, nothing waits (see reasons: NothingToDo)
        Queued,           // jobs wait but nothing runs: reasons say why
        Checking,         // the check of changes (background: an automatic one)
        Preparing,        // planning a sync (also the scan and compare of a sync)
        Copying,
        Removing,         // removing from the copy files deleted on the computer
        Finishing,        // a sync saves the list of files of the copy
        Verifying,        // verifying the copy on the drive
        VerifyFinishing,  // a verification saves the checksums
        Moving,           // a folder moves to another category
        Repairing,        // the list of files of a damaged copy is corrected
        Stopping,         // a job was asked to stop and the engine has not reported back
        Waiting,          // a background check waits for the computer (blockers)
        Optimizing        // a backup drive is being optimized, nothing else runs or waits
    };
    // Why a job waits or stops, or why nothing runs (flags).
    enum Reason {
        EngineFinishing = 0x01,   // a job asked to stop has not returned yet (stopping, since)
        ComputerBusy = 0x02,      // a background check waits for the computer (blockers)
        DriveOptimizing = 0x04,   // jobs wait for a drive being optimized (drive)
        CategoryPaused = 0x08,    // work of paused categories is held (pausedSets)
        FolderPaused = 0x10,      // syncs of paused folders are held
        DriveMissing = 0x20,      // a job waits for a drive not connected (drive)
        PlanShown = 0x40,         // a verification waits while a plan is shown for a decision
        NothingToDo = 0x80        // idle: nothing runs or waits
    };
    Kind kind = Idle;
    QString setId;            // the category of the job (Moving: the one the folder leaves)
    QString setName;
    QString folder;           // the subfolder being processed now, if any
    QStringList folders;      // the subfolders of the run
    QString target;           // Moving: the category the folder goes to
    bool background = false;  // Checking, Waiting: an automatic check, not asked by the user
    QString why;              // a check the user's action asked for: what the user did
    int filesDone = 0;
    int filesTotal = 0;
    qint64 bytesDone = 0;
    qint64 bytesTotal = 0;
    QString currentFile;
    // What waits in the queue, in order, as short labels: «синхронізація Projects → @Qt»,
    // «фонова перевірка змін Media».
    QStringList queue;
    int reasons = 0;          // Reason flags
    QString stopping;         // Stopping: the job being stopped («синхронізація Projects»)
    QDateTime stoppingSince;  // ... since when
    int blockers = 0;         // ComputerBusy: platform::Blocker flags (0: not known)
    // ComputerBusy: the facts behind the blockers, -1 when not known. Rounded to steps of 5,
    // so that activityChanged does not fire on every small fluctuation.
    int idleSecs = -1;        // seconds since the user's last input
    int cpuPercent = -1;      // CPU used by other programs
    int diskPercent = -1;     // busy share of the disk of the category's backup drive
    // DriveOptimizing, DriveMissing, Optimizing: a drive's name. Kept for older callers: with
    // both reasons it is the drive being optimized; prefer the two fields below.
    QString drive;
    QString driveMissing;     // DriveMissing: the drive (not connected) of the first such job
    QString driveOptimizing;  // DriveOptimizing, Optimizing: the drive being optimized
    int pausedSets = 0;       // CategoryPaused: how many categories hold work
    // What a job is, without parsing labels (stopping, queue).
    enum JobKind {
        NoJob,
        CheckJob,     // a check of changes
        SyncJob,      // a sync: planned, automatic or a plan accepted
        VerifyJob,    // a verification of the copy
        MoveJob,      // a folder moved to another category
        RepairJob     // the list of files of a copy corrected
    };
    JobKind stoppingKind = NoJob;     // Stopping: the job being stopped
    bool stoppingBackground = false;  // ... an automatic check (not asked by the user)
    JobKind queuedKind = NoJob;       // the first job waiting in the queue (queue.first())
    bool queuedBackground = false;    // ... an automatic check (not asked by the user)

    bool operator==(const ActivityInfo &o) const
    {
        return kind == o.kind && setId == o.setId && setName == o.setName && folder == o.folder
               && folders == o.folders && target == o.target && background == o.background
               && why == o.why && filesDone == o.filesDone && filesTotal == o.filesTotal
               && bytesDone == o.bytesDone && bytesTotal == o.bytesTotal
               && currentFile == o.currentFile && queue == o.queue && reasons == o.reasons
               && stopping == o.stopping && stoppingSince == o.stoppingSince
               && blockers == o.blockers && idleSecs == o.idleSecs
               && cpuPercent == o.cpuPercent && diskPercent == o.diskPercent && drive == o.drive
               && driveMissing == o.driveMissing && driveOptimizing == o.driveOptimizing
               && pausedSets == o.pausedSets && stoppingKind == o.stoppingKind
               && stoppingBackground == o.stoppingBackground && queuedKind == o.queuedKind
               && queuedBackground == o.queuedBackground;
    }
    bool operator!=(const ActivityInfo &o) const { return !(*this == o); }
};

// Where an error of a sync report is: the file on this computer and its copy on the drive.
struct ErrorPlace {
    QString folder;   // subfolder of the category, if known
    QString pc;       // path on this computer, if known
    QString drive;    // path on the drive, if known and connected
};

// Application logic: job queue, schedule, drive events, history, reports.
// Defined in controller.cpp and controller_*.cpp, by topic (see the head of each file).
class Controller : public QObject
{
    Q_OBJECT
public:
    explicit Controller(QObject *parent = nullptr);
    ~Controller() override;

    bool init(QString *error);

    const QVector<BackupSet> &sets() const { return m_config.sets; }
    const BackupSet *set(const QString &id) const { return m_config.find(id); }
    SetState state(const QString &id) const;
    DriveInfo driveFor(const BackupSet &s) const { return findDrive(s.driveUuid); }
    QVector<DriveInfo> volumes() const;
    // Tests only: a folder used as a connected backup drive (DriveInfo with root and uuid);
    // it "appears" at once (as a drive plugged in). Never a real volume.
    void addTestDrive(const DriveInfo &d);
    QVector<DriveInfo> markedDrives() const;
    const AppOptions &options() const { return m_config.options; }
    bool busy() const { return m_busy; }
    QString activeSetId() const { return m_busy ? m_current.setId : QString(); }
    bool isQueued(const QString &id) const;
    // Whether work the user sees as "the category is being copied" runs for category id: a
    // sync (planning included), a verification, a repair, or a move of a folder out of it or
    // into it. A check of changes does not count: it can be stopped and goes on later by
    // itself (removeSet stops it). The UI refuses removing a category, dropping or deleting
    // its folders only while this is true.
    bool busyWith(const QString &id) const;
    // Whether only a check of changes of category id runs (busy() for it, busyWith() false).
    bool checkRuns(const QString &id) const;

    QString addSet(BackupSet s);
    // An edit of a category by the user: `edited` is `before` (the category as it was when
    // the edit began, e.g. before a dialog) with the user's changes. Only what the edit
    // changed is applied, to the category as it is now (mergeEdit): what the controller
    // changed meanwhile (results of runs, subfolders taken over, labels, folders moved in or
    // out) stays. Returns false and *error when the category was deleted meanwhile (the edit
    // is dropped).
    bool updateSet(const BackupSet &edited, const BackupSet &before, QString *error = nullptr);
    // The merge of updateSet: `current` with the changes from `before` to `edited`. Fields the
    // user edits (name, drive, folder on the drive, mode and schedule, enabled, verify,
    // keepDeleted, keepVersions) are taken when the edit changed them; the lists (sources,
    // excludes, keptFolders, adoptFolders) get what the edit added and lose what it removed;
    // labels get the keys the edit set and lose those it dropped. Never from the edit: id,
    // lastRun, lastSuccess, lastStatus, lastVerified, lastVerifyOk, lastVerifyDeep.
    static BackupSet mergeEdit(const BackupSet &current, const BackupSet &before,
                               const BackupSet &edited);
    void removeSet(const QString &id);
    void setOptions(const AppOptions &o);

    // The check of changes of category id. Automatic (force false): only folders without a
    // fresh result, paced by the setting; it yields to any other job. force (the user asked):
    // all folders (or just `only`), at full speed; only a sync, a move, a verification or a
    // repair the user starts goes before it. A user's check of some folders stops an
    // automatic check running (also of this category): it goes on afterwards with what is
    // left. why: what the user did, shown while it runs («ви щойно додали цю теку»).
    void requestCheck(const QString &id, const QStringList &only = {}, bool force = false,
                      const QString &why = {});
    // The category the user looks at (selected in the main window): its automatic checks go
    // first (as those of categories the user has just changed).
    void noteViewed(const QString &id);
    // only: prepare a sync of just these folders of the category. Requests for the same
    // category that have not started yet are joined into one run.
    void requestManual(const QString &id, const QStringList &only = {});
    void startExecute(const QString &id, const Plan &plan);
    // Whether a sync of `source` of category id runs or waits in the queue (a sync of the
    // whole category counts too). An empty source: whether the whole category does.
    bool isPending(const QString &id, const QString &source = {}) const;
    void requestAuto(const QString &id);
    void cancel();

    // Pause of a category: its sync or verification running stops at a file boundary, it and
    // the jobs of the category waiting are held (other categories go on); syncs asked while
    // it is paused are held too. resume() asks for the held work again: syncs are planned
    // anew (files already copied are not copied again), a verification starts over.
    void pauseSet(const QString &id);
    void resume(const QString &id);
    bool isPaused(const QString &id) const { return m_paused.contains(id); }
    // Pause of folders (sources) of a category: they are left out of its syncs; one being
    // synced stops and the sync goes on with the other folders. resumeFolders() syncs those
    // whose sync was stopped or left out meanwhile. Checks and verifications ignore pauses.
    // Pauses last for the session only.
    void pauseFolders(const QString &id, const QStringList &sources);
    void resumeFolders(const QString &id, const QStringList &sources);
    QStringList pausedFolders(const QString &id) const { return m_pausedFolders.value(id); }

    void refreshDrives() { m_drives.refresh(); }
    bool markDrive(const QString &root, const QString &label, QString *error);
    bool eject(const QString &uuid, QString *error);
    // Runs Windows drive optimization (defrag.exe /O: defragmentation of a hard disk, TRIM
    // of an SSD) on a backup drive, with administrator rights, in a window of its own.
    // Until it ends, syncs to this drive wait in the queue and it cannot be ejected.
    bool optimizeDrive(const QString &uuid, QString *error);
    bool optimizing(const QString &uuid) const { return m_optimizing.contains(uuid); }
    // Categories of other computers on the drive that this computer has not got. Importing one
    // creates an empty category of this computer in the same drive folder; folders of other
    // computers there are never touched.
    QVector<BackupSet> foreignSets(const DriveInfo &d) const;
    void importSets(const QVector<BackupSet> &sets);
    // Categories of this computer described on the drive but missing in its settings (lost,
    // or the program installed anew): by its id, an earlier id of it, or its name with one of
    // the folders there on this computer. Never one deleted in the program (0.20 and later)
    // or one whose drive folder a category here already uses.
    QVector<BackupSet> ownSetsOnDrive(const DriveInfo &d) const;
    // Brings them back as they were: the same id, folders, schedule and copy on the drive.
    // Names of the categories restored.
    QStringList restoreSets(const QVector<BackupSet> &sets, const DriveInfo &d);
    // With no category here: restores this computer's categories from every backup drive
    // connected (first start, settings lost). Names of the categories restored.
    QStringList restoreFromDrives();
    // Restoring categories, this computer's record and the deletion marks act on real drives
    // only once the program allows it (main.cpp); otherwise on drives of addTestDrive only, so
    // that a test never reads or writes a real backup drive connected.
    static void allowRealDrives(bool allow);
    // Other categories (mostly of other computers) using the same drive folder as s.
    QVector<marker::DriveCategory> sharing(const BackupSet &s) const;
    // Whether each folder of s may be synced into its subfolder (empty: drive not connected).
    QVector<FolderGuard::Check> folderChecks(const BackupSet &s) const;
    // A subfolder name for a folder of s that nothing on its drive uses yet.
    QString freeFolderName(const BackupSet &s, const QString &base) const;
    // When an accepted move (moveFolder) is made.
    enum class MoveWhen {
        Now,         // the engine is free: at once
        AfterStop,   // a sync of the folder was asked to stop; right after it stops
        AfterRun     // after the job running now (or moves asked earlier)
    };
    // Moves subfolder `folder` of the drive folder of category fromId into the drive folder of
    // category toId (same drive): a folder of fromId synced from this computer (it is synced in
    // toId from now on), a kept copy or a folder copied by hand. On the drive it is a rename,
    // nothing is copied; its manifest entries and origin move with it, so the next sync of
    // toId copies nothing again. extraExcludes are added to toId (presets for the folder).
    // The move is a job of the queue run in the engine thread, before the syncs waiting there;
    // a sync of the folder running now is stopped and asked again after the move (in toId).
    // Returns `folder` when the move is accepted (*when: how soon), or empty and *error when it
    // is refused. folderMoved reports the end: the subfolder's name in toId or an error.
    QString moveFolder(const QString &fromId, const QString &folder, const QString &toId,
                       const QStringList &extraExcludes, QString *error,
                       MoveWhen *when = nullptr);
    // Whether subfolder `folder` of category id waits to be moved (or is being moved).
    bool moving(const QString &id, const QString &folder) const;
    // The drive and category part of moveFolder: renames the subfolder to `name` in the drive
    // folder of `to`, moves its manifest entries and origin, updates both categories and
    // their descriptions on the drive. A folder no manifest records (copied by hand) is only
    // renamed: no manifest is written. Returns name, or empty and *error. The manifest of
    // `to` is saved before that of `from` (one drive folder for both: the other way round);
    // when one cannot be saved, every file stays in a manifest or, in none, the subfolder is
    // taken over by the next sync of `to` (*adoptLater, name in to.adoptFolders), and
    // *warning says so; a move that cannot keep that is undone (renamed back) and refused.
    static QString moveOnDrive(BackupSet &from, BackupSet &to, const DriveInfo &d,
                               const QString &folder, const QString &name,
                               const QStringList &extraExcludes, const QString &computerName,
                               QString *error, QString *warning = nullptr,
                               bool *adoptLater = nullptr);
    // The Move job, run in the engine thread on copies of the categories: picks the name in
    // `to` and calls moveOnDrive. A folder that is neither a folder of `from`, a kept copy nor
    // on the drive any more is not moved.
    // chosen: the name picked before (startMove, moveTarget); refused if the drive has
    // something of that name in `to` now. Empty: picked here.
    static QString runMove(BackupSet &from, BackupSet &to, const DriveInfo &d,
                           const QString &folder, const QStringList &extraExcludes,
                           const QString &computerName, QString *error, QString *warning,
                           bool *adoptLater = nullptr, const QString &chosen = {});
    // The name `folder` of `from` gets in `to` on drive d: the same in a shared drive folder,
    // else a free one (FolderGuard::freeName). Reads the drive.
    static QString moveTarget(const BackupSet &from, const BackupSet &to, const DriveInfo &d,
                              const QString &folder);
    // The category part of a move made on the drive, on `from` and `to` as they are: moveInSets
    // (adopt: name taken over by the next sync of `to`). Refused when a folder of `to` has
    // `name` as its subfolder now (two folders never share one): the folder then leaves `from`
    // only and *note says what to do. Returns whether it joined `to`.
    static bool applyMove(BackupSet &from, BackupSet &to, const QString &folder,
                          const QString &name, const QString &source,
                          const QStringList &extraExcludes, bool adopt, QString *note);
    // A move recorded by startMove and never ended (the program stopped or its settings were
    // not saved): its guard in to.keptFolders goes and, when drive d shows the move was made
    // (the folder renamed into `to`; one drive folder for both: listed by `to` and no longer by
    // `from`), the categories get it as endMove would have given it. Returns 0: not made on the
    // drive, 1: made, 2: made but the name was taken (see applyMove), -1: a manifest needed to
    // tell cannot be read - nothing changed (the guard stays), *note says so; the move stays
    // pending.
    static int settleMove(BackupSet &from, BackupSet &to, const PendingMove &m,
                          const DriveInfo &d, QString *note = nullptr);
    // A folder renamed on a drive, retried; a failure reported for a rename that happened
    // (source gone, target a folder) counts as done. rename: instead of QDir::rename (tests).
    static bool renameFolderOnDrive(
        const QString &from, const QString &to,
        const std::function<bool(const QString &, const QString &)> &rename = {});
    static void removeAllCi(QStringList &list, const QString &name);
    // Why `folder` of `from` cannot join `to` (the folder or one inside it is there), or empty.
    static QString moveConflict(const BackupSet &from, const BackupSet &to, const QString &folder);
    // The category part of a move: `folder` of `from` becomes `name` of `to` (a synced folder,
    // a kept copy or a folder taken over).
    static void moveInSets(BackupSet &from, BackupSet &to, const QString &folder,
                           const QString &name, const QStringList &extraExcludes);
    // The folder on this computer synced into subfolder `folder` of s, or empty.
    static QString sourceOf(const BackupSet &s, const QString &folder);
    // The name `folder` would get in category toId.
    QString moveName(const QString &fromId, const QString &folder, const QString &toId) const;
    // Where an error (RunResult::errors entry) of a run of category setId is.
    ErrorPlace locate(const QString &setId, const QPair<QString, QString> &error) const;

    // «Перевірити копію»: verifies the copy of category id on its drive (Engine::verify),
    // quick or full (deep); only: just these folders of the category. A Verify job waits
    // behind the syncs and moves in the queue (a sync asked later goes before it too), before
    // the checks; it waits while the drive is optimized. A sync the user starts for the same
    // category stops a verification running (with a notice); scheduled and automatic syncs
    // wait for it to end. A second request while one waits joins it (full wins). The result
    // comes with runFinished (RunResult::kind) and goes to the history. It never changes
    // lastRun, lastSuccess or lastStatus (syncs); see noteVerification.
    // Returns false and *error when it cannot be asked (no drive, already running).
    bool requestVerify(const QString &id, bool deep, const QStringList &only, QString *error);
    // Whether a verification of category id runs or waits.
    bool verifying(const QString &id) const;
    // Whether a sync of category id (some or all of its folders) waits in the queue.
    bool syncWaits(const QString &id) const;
    // «Виправити»: the files verification r found damaged or missing are synced again. Their
    // manifest entries go (Verifier::repair, a Repair job in the engine thread, before the
    // syncs waiting), then a sync of their folders is asked with requestManual, so the plan
    // is shown as usual. A file whose original is gone keeps its entry. repaired() reports.
    bool repair(const RunResult &r, QString *error);

    // What the program is doing right now (describeActivity of the state now); activityChanged
    // tells when the answer changes (coalesced: at most about 10 times a second).
    ActivityInfo activity() const;
    // The plain inputs of activity().
    struct ActivityInput;

signals:
    void setsChanged();
    void stateChanged(const QString &id);
    void planReady(const QString &id, const Plan &plan, const Verdict &verdict);
    void progressChanged(const QString &id);
    void runFinished(const RunResult &result);
    void notify(const QString &title, const QString &text, bool warning);
    void busyChanged(bool busy);
    void drivesChanged();
    // A move asked with moveFolder has ended: name is the subfolder in toId, or empty and
    // error says why it was not moved.
    void folderMoved(const QString &fromId, const QString &folder, const QString &toId,
                     const QString &name, const QString &error);
    // A repair asked with repair() has ended (r.error: nothing was changed).
    void repaired(const QString &id, const Verifier::RepairResult &r);
    // activity() changed.
    void activityChanged();

public:
    // A job of the queue. Public for the queue rules below (and their tests).
    struct Job {
        enum Kind { Check, Prepare, Auto, Execute, Move, Verify, Repair };
        Kind kind = Check;
        QString setId;             // Move: the category the folder leaves
        Plan plan;
        QStringList onlySources;   // Prepare, Verify: just these folders of the category
        // Move:
        QString toId;
        QString folder;            // subfolder of setId
        QString source;            // the folder on this computer synced into it, if any
        QStringList extraExcludes;
        bool syncAfter = false;    // it was being synced or waited for it: synced after the move
        bool deep = false;         // Verify: full, by checksums
        QStringList files;         // Repair: paths inside the category folder
        bool force = false;        // Check: asked by the user (onlySources: the folders)
        QString why;               // Check: what the user did that asked for it (shown)
    };
    static Job job(Job::Kind kind, const QString &setId, const Plan &plan = {},
                   const QStringList &only = {});
    // Work of a category to ask for again after a move: what a stopped or dropped job did.
    struct Redo {
        bool automatic = false;   // requestAuto
        bool whole = false;       // requestManual of the whole category
        QStringList only;         // requestManual of these folders
        bool empty() const { return !automatic && !whole && only.isEmpty(); }
        void add(const Redo &r);
    };
    static Redo redoOf(const Job &j);
    // Whether a job syncs `source` of its category (empty: the whole category).
    static bool covers(const Job &j, const QString &source);
    // Whether a plan does anything in subfolder `folder` (syncs, copies, removes or keeps it).
    static bool touches(const Plan &p, const QString &folder);
    // Whether a plan built earlier still fits s: made for the same drive, folder on the drive
    // and excludes (when recorded: recordPlanFor), its folders are folders of s under the same
    // subfolders and none of them waits to be moved (moving: subfolders).
    static bool planFits(const BackupSet &s, const Plan &p, const QStringList &moving);
    // Notes in p the category it was made for (drive, folder on the drive, excludes).
    static void recordPlanFor(Plan &p, const BackupSet &s);
    static QString excludesKey(const BackupSet &s);
    // Takes subfolder `folder` (synced from `source`, if any) of category setId out of the
    // jobs waiting in queue, before it is moved: it leaves a Prepare of some folders, a
    // prebuilt Execute that touches it is dropped (its other folders go to *redo); a job of
    // the whole category stays, it plans again when it runs. Returns whether the folder was
    // waiting to be synced.
    static bool dropFromQueue(QList<Job> &queue, const QString &setId, const QString &source,
                              const QString &folder, Redo *redo);
    // Whether the running job (in progress stage `stage`, -1: none) is stopped for move `mv`:
    // a Prepare, Execute or Auto of mv's category that syncs the folder, unless it already
    // writes its manifest (Finish) - that one is waited for.
    static bool stopsFor(const Job &running, int stage, const Job &mv);
    // Whether a run asked to stop ended as stopped (cancelled, or failed before doing anything:
    // an automatic run stopped while planning).
    static bool stoppedForMove(const RunResult &r);
    // Where job j goes in queue: moves and repairs first, then syncs, then verifications,
    // then checks; in the order asked within each.
    static int queuePos(const QList<Job> &queue, const Job &j);
    // A finished verification noted in its category: lastVerified, lastVerifyOk and
    // lastVerifyDeep, for a check of the whole category that ran to the end. Never touches
    // the sync fields. Returns whether s changed.
    static bool noteVerification(BackupSet &s, const RunResult &r);

    // --- Checks of changes (rules, pure) ---
    // Whether job `incoming`, asked while `running` runs, stops it: an automatic check yields
    // to every other job and to a user's check; a check the user asked to those the user
    // starts (not to Auto, not to checks).
    static bool preempts(const Job &running, const Job &incoming);
    // The check to queue again after `stopped` was preempted, `done`: folders it checked.
    // An automatic one starts over with the folders still not fresh; a user's with the rest.
    static bool resumeCheck(const Job &stopped, const QStringList &done, Job *again);
    // Queues check j: one automatic and one user's check per category wait at most (a user's
    // goes before the automatic ones); a second request joins the one waiting.
    static void addCheck(QList<Job> &queue, const Job &j);
    // The folders check j still has to do: a user's - all asked; an automatic one - those of
    // t.toCheck (no fresh result).
    static QStringList foldersToCheck(const BackupSet &s, const Job &j,
                                      const CheckCache::Totals &t);
    // How a job is paced: automatic checks by the setting, everything else at full speed.
    static Throttle::Mode throttleFor(const Job &j, Throttle::Mode setting);
    // The order in which an automatic check walks `sources` (in category order): folders never
    // checked (no time in checkedAt) first, then those checked before, the oldest result
    // first; ties in category order.
    static QStringList checkOrder(const QStringList &sources,
                                  const QHash<QString, QDateTime> &checkedAt);
    // The automatic checks waiting in queue, in the order they run: categories the user
    // looked at or changed (touched: when), the latest first, then the others by their
    // oldest result (oldest: per category; none - never checked - first); ties as queued.
    // Other jobs and the user's checks keep their places.
    static void orderAutoChecks(QList<Job> &queue, const QHash<QString, QDateTime> &touched,
                                const QHash<QString, QDateTime> &oldest);
    // The user's edit of a category from `before` to `after` (both with their subfolders
    // fixed): the folders it added or whose subfolder or taking over it changed. They are
    // checked at once, ahead of the automatic checks (a user's check, *why says why).
    static QStringList priorityFolders(const BackupSet &before, const BackupSet &after,
                                       QString *why = nullptr);
    // What tells a cached check result still holds: the manifest of the category on the drive.
    struct ManifestStamp {
        bool known = false;   // false: drive not connected (no result is fresh)
        qint64 size = 0;      // 0, 0: no manifest yet
        qint64 mtime = 0;
        bool operator==(const ManifestStamp &o) const
        {
            return known == o.known && size == o.size && mtime == o.mtime;
        }
    };
    static ManifestStamp manifestStamp(const DriveInfo &d, const QString &setId);
    // Signature of the result of `source` of s (CheckCache::makeSignature): its excludes
    // (sorted), drive, category folder and subfolder on the drive, whether it is taken over
    // into an existing subfolder, and the manifest stamp. Any of them changing - editing the
    // excludes, moving, linking, separating or adopting the folder, another drive, a manifest
    // written by anything else - makes the result stale.
    static QString checkSignature(const BackupSet &s, const QString &source,
                                  const ManifestStamp &m);
    static std::function<QString(const QString &)> checkSigner(const BackupSet &s,
                                                               const ManifestStamp &m);
    // A plan (Prepare) as check results of its folders. Returns the sources noted.
    static QStringList notePlan(CheckCache &c, const BackupSet &s, const Plan &p,
                                const ManifestStamp &m, const QDateTime &now);
    // A finished sync in the cache: folders it synced fully get "0 pending" (stamp after the
    // run), those it changed only in part are forgotten; folderErrors: errors by subfolder
    // (lower case). Returns the sources handled; the others are for resign().
    static QStringList noteRun(CheckCache &c, const BackupSet &s, const RunResult &r,
                               const QHash<QString, int> &folderErrors,
                               const ManifestStamp &after);
    // Results of s signed with stamp `before` are signed with `after` (the manifest was written
    // by this program in a way that does not change them), except `except`. Returns whether
    // anything changed.
    static bool resign(CheckCache &c, const BackupSet &s, const ManifestStamp &before,
                       const ManifestStamp &after, const QStringList &except = {});

    // --- Pause (rules, pure) ---
    // Work of a paused category, asked for again by resume().
    struct Hold {
        Redo redo;
        bool verify = false;
        bool deep = false;
        QStringList verifyOnly;   // empty: the whole category
        bool empty() const { return redo.empty() && !verify; }
        void add(const Job &j);
        void add(const Hold &h);
    };
    // Takes the syncs and verifications of setId out of queue (moves, repairs, checks stay).
    static Hold holdQueued(QList<Job> &queue, const QString &setId);
    // Whether the running job (stage: Progress::Stage, -1 none) stops for a pause of category
    // setId (sources empty) or of these folders of it: a sync covering them, or (category)
    // a verification; not once it writes its manifest (Finish).
    static bool stopsForPause(const Job &running, int stage, const QString &setId,
                              const QStringList &sources);
    // The folders a sync of s asked for `only` (empty: whole) still syncs with `paused` left
    // out; *skipped: the paused ones it would have synced.
    static QStringList unpaused(const BackupSet &s, const QStringList &only,
                                const QStringList &paused, QStringList *skipped);
    // What a busy engine is doing, for refusals: «синхронізація», «перевірка копії»...
    static QString busyWhat(Job::Kind k);
    // Whether the schedule asks for an automatic sync of s now: Scheduled, enabled, due, and
    // some folder is not paused (an all-paused category is not asked again and again).
    static bool autoDue(const BackupSet &s, const QDateTime &now, const QStringList &paused);

    // --- What runs now (rules, pure) ---
    struct ActivityInput {
        bool busy = false;
        Job running;                       // when busy
        SetState runningState;             // state() of its category
        bool stopping = false;             // it was asked to stop and has not reported back
        QDateTime stoppingSince;
        QList<Job> queue;
        QVector<BackupSet> sets;
        QStringList optimizing;            // drive uuids being optimized
        QStringList connected;             // drive uuids connected
        QStringList heldSets;              // paused categories holding work
        QStringList heldFolderSets;        // categories holding syncs of paused folders
        QStringList planShown;             // categories whose plan is being handed out
        int blockers = 0;                  // of the running background check
        // ... and the facts behind them (Throttle::lastLoad; diskBusyPercent: of the drive of
        // its category, -1 unknown), while it waits.
        platform::SystemLoad load;
    };
    static ActivityInfo describeActivity(const ActivityInput &in);
    // The kind of a job for ActivityInfo (stoppingKind, queuedKind).
    static ActivityInfo::JobKind activityKind(const Job &j);
    // A job as a short label: «синхронізація Projects → @Qt», «фонова перевірка змін Media».
    static QString jobLabel(const Job &j, const QVector<BackupSet> &sets);

private:
    // Returns false when the job is refused as one already waiting or running.
    bool enqueue(const Job &j);
    // A plan that no longer fits its category (planFits) is dropped: its folders are planned
    // again (those moved, in their new category), with a notice.
    void replan(const QString &id, const Plan &plan);
    void next();
    // A sync (or a verification, a repair) of a drive being optimized waits; so does a
    // verification of a category whose plan is being handed out.
    bool waits(const Job &j) const;
    void setPhase(const QString &id, SetState::Phase p);
    // The cached check results of category id, as they hold now.
    CheckCache::Totals checkTotals(const BackupSet &s) const;
    void refreshStamp(const QString &id);
    // The manifest of id was written by a job of this program: results still valid are
    // signed anew (except those folders).
    void restamp(const QString &id, const QStringList &except = {});
    void pruneChecks();
    void saveChecksLater();
    // A non-check job is asked while a check runs: the check stops if it yields to it.
    void preemptCheck(const Job &incoming);
    void onFolderChecked(const QString &setId, const QString &source, int files, qint64 bytes,
                         int removed, const QString &error, int dirs);
    void onCheckFinished(const QString &setId, bool cancelled, int orphans, const QString &error);
    void onCheckWaiting(const QString &setId, bool waiting);
    void addHeldFolder(const QString &id, const QString &source);
    // Pauses of folders no longer in category id go.
    void prunePauses(const QString &id);
    void startMove();
    void endMove(Job mv, const QString &name, const QString &error, const QString &warning,
                 bool adopt = false);
    // The running job stopped for a move: its work is asked again after the move.
    void stoppedJob(const Job &j);
    void notifyStopped(const QString &setId, const QString &title);
    void askAgain(const QString &id, const Redo &r);
    QStringList movingFolders(const QString &id) const;
    // Forgets the result marks of these folders (empty: of the whole category).
    void clearMarks(const QString &id, const QStringList &folders);
    void onDriveAppeared(const DriveInfo &d);
    QStringList setIds() const;

    // Descriptions of the categories on the drive (marker::writeSetCopy) and the subfolder
    // names other computers use there (marker::reservedFolders) are written and read in the
    // engine thread, after the job running, never on this (the GUI) thread: coalesced, a
    // moment after the change.
    QHash<QString, QStringList> m_reserved;    // reservedKey -> names, as last read
    QHash<QString, bool> m_setCopyDue;         // category -> write its description (else read)
    QHash<QString, QStringList> m_unverified;  // category -> sources labelled without the list
    QTimer m_setCopyTimer;
    static QString reservedKey(const BackupSet &s);
    // fixLabels with the names last read for the drive folder of s (no drive access);
    // labelledBefore: label keys s had before. onDrive and never read: the new folders are
    // checked against the drive before any job of s runs (waits()).
    void fixLabelsNoIo(BackupSet &s, const QStringList &labelledBefore, bool onDrive);
    void scheduleSetCopy(const QString &id, bool write);
    void flushSetCopies();
    // This computer on the drive: its earlier ids recorded there are taken (settings lost),
    // its record written; with no category here (restore), its categories brought back.
    void identityOnDrive(const DriveInfo &d);
    void identityRead(const DriveInfo &d, const QStringList &aliases,
                      const QVector<marker::DriveCategory> &cats, bool restore);
    // Descriptions of categories deleted here while the drive was away, marked deleted.
    void markDeletedOnDrive(const DriveInfo &d);
    bool identityAllowed(const DriveInfo &d) const;
    QVector<BackupSet> ownSets(const QVector<marker::DriveCategory> &cats, const DriveInfo &d,
                               QStringList *aliases = nullptr) const;
    void setCopyDone(const BackupSet &snap, const QStringList &reserved,
                     const QStringList &relabel, const QHash<QString, QString> &labels);
    void onPrepared(const QString &id, const Plan &plan, const Verdict &v);
    void onProgress(const QString &id, const Progress &p);
    void onFinished(const RunResult &r);
    void onVerified(const RunResult &result);
    void endRepair(const QString &id, const Verifier::RepairResult &r);
    // A sync of category id was asked by the user: its verification running stops.
    void stopVerification(const QString &id);
    void tick();
    // Saves the settings; a failure is told once and tried again every 15 s until it works
    // (the settings in memory are the ones used meanwhile).
    void save();
    QTimer m_saveRetry;
    bool m_saveFailed = false;
    // Pending moves (Config::pendingMoves) whose categories are on drive driveUuid, now
    // connected: settled (settleMove) before any job of those categories is asked.
    void settleMoves(const QString &driveUuid);

    Config m_config;
    DriveWatcher m_drives;
    QHash<QString, DriveInfo> m_testDrives;   // addTestDrive
    DriveInfo findDrive(const QString &uuid) const;
    bool driveConnected(const QString &uuid) const { return findDrive(uuid).isValid(); }
    QThread m_thread;
    Engine *m_engine = nullptr;
    QList<Job> m_queue;
    Job m_current;
    bool m_busy = false;
    QHash<QString, SetState> m_state;
    QTimer m_timer;
    QElapsedTimer m_uptime;
    QHash<QString, quintptr> m_optimizing;   // drive uuid -> optimization process
    QTimer m_optimizeTimer;
    bool m_stopForMove = false;        // the running job was asked to stop for a move
    bool m_verifyStopped = false;      // the running verification was stopped for a sync
    QStringList m_planFor;             // categories whose plan is being handed out (planReady)
    QHash<QString, Redo> m_redo;       // category -> work to ask for again after its moves
    bool m_closing = false;

    // Checks of changes.
    CheckCache m_checks;                       // results per folder, Config::dataDir()/checks.json
    QTimer m_checkSave;                        // saves m_checks a little later (debounce)
    QHash<QString, ManifestStamp> m_stamp;     // category -> its manifest now
    BackupSet m_jobSet;                        // the category as the running check/prepare saw it
    ManifestStamp m_jobStamp;                  // ... and its manifest
    QStringList m_checkDone;                   // folders the running check has reported
    bool m_checkPreempted = false;             // the running check was stopped for another job

    // Pauses (this session only).
    QSet<QString> m_paused;                    // categories
    QHash<QString, Hold> m_held;               // category -> work held by its pause
    QHash<QString, QStringList> m_pausedFolders;   // category -> paused sources
    QHash<QString, QStringList> m_heldFolders;     // ... whose sync was stopped or left out
    bool m_stopForPause = false;               // the running job was asked to stop for a pause
    QStringList m_skipped;                     // paused subfolders the running job leaves out

    // activity(): when the running job was asked to stop (invalid: it was not).
    QDateTime m_stopSince;
    void stopAsked();
    // Stops the running job (Engine::requestStop: at normal priority at once) and notes it.
    void stopJob();
    QTimer m_activityTimer;                    // coalesces activityChanged
    ActivityInfo m_lastActivity;
    void noteActivity();
    // While a background check waits for the computer: activity() is looked at again about
    // once a second (the reasons shown stay current) and the busy share of its drive's disk is
    // sampled (only then: while a job works, its own I/O would be counted).
    QTimer m_waitTimer;
    QString m_waitDisk;                        // the drive sampled
    int m_diskBusy = -1;                       // its last sample, -1 unknown
    void sampleWait();

    // Order of the automatic checks: when the user last looked at or changed each category.
    QHash<QString, QDateTime> m_touched;
    void touch(const QString &id);
    // The oldest check result of s (invalid: a folder never checked).
    QDateTime oldestCheck(const BackupSet &s) const;
};
