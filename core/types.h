/*
 * LocalStorage - project folders backup to an external drive
 * File:    types.h
 * Author:  Astor
 * Created: 04.12.2026   Version: 1.1   Modified: 04.12.2026
 */
#pragma once

#include <QDateTime>
#include <QMetaType>
#include <QPair>
#include <QString>
#include <QStringList>
#include <QVector>

// A source file; rel uses '/' and starts with the source label.
struct FileEntry {
    QString rel;
    QString abs;
    qint64 size = 0;
    qint64 mtime = 0;
};

// A file to copy.
struct PlanItem {
    QString rel;
    QString src;
    qint64 size = 0;
    qint64 mtime = 0;
};

// What a run will copy, remove and keep.
struct Plan {
    QVector<PlanItem> copyNew;
    QVector<PlanItem> copyChanged;
    QStringList remove;
    QVector<PlanItem> unchanged;
    QVector<PlanItem> tooLarge;
    QStringList scanErrors;
    QStringList missingSources;   // folders not found; their copy is left as it is
    QStringList conflicts;        // folders not synced: their subfolder belongs to another origin
    QVector<QPair<QString, QString>> origins;   // (subfolder, folder) synced in this run
    // (name in the copy, name now): renamed only in case, the same file on the drive
    QVector<QPair<QString, QString>> caseRenamed;
    QStringList onlySources;      // this run syncs only these folders of the category
    QStringList onlyFolders;      // their subfolders on the drive
    int adopting = 0;             // folders taken over into an existing subfolder (to record)
    int keptInCopy = 0;           // copy files not removed: missing, unreadable or kept folders
    qint64 bytesNew = 0;
    qint64 bytesChanged = 0;
    int manifestCount = 0;
    QString error;
    QStringList pausedFolders;    // subfolders left out of a whole-category run: paused
    int keepVersions = 0;         // BackupSet::keepVersions: changed files keep their old copy
    // Empty folders ("Label/dir"; Planner::planDirs). emptyDirs: those of the computer in the
    // folders scanned (recorded in the manifest); makeDirs: of them, missing in the copy;
    // removeDirs: recorded ones gone from the computer and without files on the drive.
    QStringList emptyDirs;
    QStringList makeDirs;
    QStringList removeDirs;
    // The category as the plan was made for it (set by Controller when the plan arrives;
    // Controller::planFits): a plan made before the drive, the folder on the drive or the
    // excludes changed is not executed. Not recorded (forCategory false): not compared.
    bool forCategory = false;
    QString forDrive;             // BackupSet::driveUuid
    QString forFolderOnDrive;     // BackupSet::folderOnDrive()
    QString forExcludes;          // the excludes, sorted, one per line

    bool valid() const { return error.isEmpty(); }
    // No file to copy or remove (empty folders aside).
    bool isEmpty() const { return copyNew.isEmpty() && copyChanged.isEmpty() && remove.isEmpty(); }
    // Something to do: files to copy or remove, a taken-over subfolder to record, or empty
    // folders to make or remove.
    bool hasWork() const
    {
        return !isEmpty() || adopting > 0 || !caseRenamed.isEmpty() || !makeDirs.isEmpty()
               || !removeDirs.isEmpty();
    }
    qint64 bytesToCopy() const { return bytesNew + bytesChanged; }
    int filesToCopy() const { return copyNew.size() + copyChanged.size(); }
};

// Safety check result.
struct Verdict {
    bool ok = true;
    bool needConfirm = false;
    QStringList reasons;
};

// A writable volume; uuid is set for marked backup drives.
struct DriveInfo {
    QString uuid;
    QString label;
    QString root;
    QString volumeName;
    QString fsType;      // NTFS, exFAT, FAT32 ...
    qint64 bytesFree = 0;
    qint64 bytesTotal = 0;
    bool removable = false;

    bool marked() const { return !uuid.isEmpty(); }
    bool isValid() const { return !root.isEmpty(); }
};

// Result of one sync run, or of a verification of the copy (kind).
struct RunResult {
    enum Status { Ok, Partial, Failed, Cancelled, Nothing, Stopped };
    enum Kind {
        Sync,          // a sync: copied, removed, unchanged and errors
        VerifyQuick,   // the copy checked by size and time of every file
        VerifyFull     // ... and by the SHA-256 of its contents
    };
    QString setId;
    QString setName;
    QDateTime started;
    QDateTime finished;
    bool automatic = false;
    Status status = Ok;
    int copied = 0;
    int removed = 0;
    int unchanged = 0;
    qint64 bytes = 0;
    QVector<QPair<QString, QString>> errors;
    QString message;
    QStringList adopted;          // subfolders taken over in this run (BackupSet::adoptFolders)
    QString folder;               // subfolders when only some were synced, for display
    QStringList folders;          // the same as a list (not kept in the history)

    // A verification (kind != Sync): errors are the problems found (path inside the category
    // folder, reason); notes are information only (extra files, files not checked by content).
    Kind kind = Sync;
    int checked = 0;              // files of the manifest looked at
    int damaged = 0;              // wrong size, time or contents, or unreadable
    int missing = 0;              // not on the drive
    int unverifiable = 0;         // contents not checked: no checksum and the original changed
    int extra = 0;                // on the drive but not in the manifest
    QVector<QPair<QString, QString>> notes;
    QStringList synced;           // sync: subfolders it synced (plan origins); not in history
    int versionsSaved = 0;        // sync: old copies of changed files moved to «_Версії»
    bool verification() const { return kind != Sync; }
};

// What a running job does now. Reported often while it runs.
struct Progress {
    enum Stage {
        Scan,      // listing files on this computer
        Compare,   // comparing them with the copy on the drive
        Copy,      // copying new and changed files
        Remove,    // removing (or moving to «_Видалені») files deleted on this computer
        Finish,    // writing the manifest and the category description to the drive
        Verify     // verifying the copy on the drive against the manifest (Engine::verify)
    };
    Stage stage = Scan;
    QString folder;     // subfolder of the category being processed; empty: the whole category
    qint64 done = 0, total = 0;   // bytes (Copy; Verify when it reads the files)
    int files = 0;      // files done (Copy, Remove, Verify) or listed so far (Scan)
    int filesTotal = 0;
    QString current;    // file or folder being processed
    QStringList work;   // first report of Copy, Remove, Verify: subfolders with work in it
};

// The subfolder of the category a path on the drive ("Label/dir/file") belongs to.
inline QString topFolder(const QString &rel)
{
    return rel.section('/', 0, 0);
}

// Service folders of the program at the top of a category folder on the drive. Never a synced
// subfolder: not scanned, planned, removed, verified or taken for someone's copy.
inline QString deletedFolderName() { return QStringLiteral("_Видалені"); }   // keepDeleted
inline QString versionsFolderName() { return QStringLiteral("_Версії"); }    // keepVersions
inline QStringList serviceFolders() { return {deletedFolderName(), versionsFolderName()}; }
// name: a subfolder of the category folder (or a path in it: its first component counts).
inline bool isServiceFolder(const QString &name)
{
    return serviceFolders().contains(topFolder(name), Qt::CaseInsensitive);
}

Q_DECLARE_METATYPE(Plan)
Q_DECLARE_METATYPE(Verdict)
Q_DECLARE_METATYPE(DriveInfo)
Q_DECLARE_METATYPE(RunResult)
Q_DECLARE_METATYPE(Progress)
