/*
 * LocalStorage - project folders backup to an external drive
 * File:    restorer.h
 * Author:  Astor
 * Created: 13.12.2026   Version: 1.0   Modified: 13.12.2026
 */
#pragma once

#include "backupset.h"
#include "types.h"

#include <QDateTime>
#include <QHash>
#include <QPair>
#include <QString>
#include <QStringList>
#include <QVector>

#include <atomic>
#include <functional>

// A file of the copy to bring back to the computer.
struct RestoreItem {
    enum State {
        New,        // nothing at the destination yet
        Identical,  // the same size and time (within 2 s): never written again
        PcNewer,    // the file on the computer is newer than the copy
        PcOlder,    // the file on the computer is older than the copy
        Different,  // the same time, another size (or a folder of that name)
    };
    QString src;            // file in the copy on the drive
    QString rel;            // its path in the category folder, '/'
    QString dst;            // place on the computer
    qint64 size = 0;
    qint64 mtime = 0;       // ms since epoch
    State state = New;
    qint64 dstSize = 0;     // what the destination held when the plan was made
    qint64 dstMtime = 0;
    bool dstReadOnly = false;
    bool dstIsDir = false;

    bool conflict() const { return state == PcNewer || state == PcOlder || state == Different; }
};

// Where restored files go.
struct RestoreTarget {
    // Another folder: the tree of the copy (subfolder and below) is recreated under it.
    // Empty: each subfolder goes back to the folder of the computer it was synced from.
    QString folder;
    QHash<QString, QString> places;   // lower-case subfolder -> folder on the computer
    // Nothing is ever written below it (the backup drive); empty: the category folder. Also
    // not through a junction, a symbolic link or, for a whole drive, a mount point.
    QString protectedRoot;
    // File system of the backup drive ("NTFS", "exFAT", "FAT32" ...). On a FAT-family one a
    // file of the copy may show a time one hour off after a summer/winter time change.
    QString driveFs;

    bool original() const { return folder.isEmpty(); }
};

// What to do with a file that already exists on the computer. Identical files are always
// skipped.
enum class RestorePolicy {
    KeepBoth,        // the restored file gets " (з копії <date time>)" before the extension
    Skip,
    ReplaceIfNewer,  // only when the copy is newer than the file on the computer
    ReplaceAll,
};

// Everything a restore would do, made before anything is written.
struct RestorePlan {
    QVector<RestoreItem> items;
    QString categoryRoot;
    RestoreTarget target;
    QStringList unknownPlace;   // subfolders without a known original place; left out
    int unknownFiles = 0;
    QStringList missingRoots;   // destination drives that are not connected; left out
    int missingFiles = 0;
    int duplicates = 0;         // files chosen twice for one place: the newer copy is kept
    // Identical files whose times differ by exactly one hour (a FAT-family drive after a
    // summer/winter time change).
    int hourShifted = 0;
    QStringList readErrors;     // folders of the copy that could not be listed
    // Empty folders of the copy in what was chosen, as places on the computer: made by the
    // run (never in «_Версії», whose folders are named after files).
    QStringList dirs;
    QString error;
    bool cancelled = false;

    bool valid() const { return error.isEmpty() && !cancelled; }
    int count(RestoreItem::State s) const;
    int conflicts() const;
    qint64 bytes() const;
    int toWrite(RestorePolicy p) const;
    qint64 bytesToWrite(RestorePolicy p) const;
    // Files the policy would replace although they are read-only or a folder: reported as
    // errors, never replaced.
    int blocked(RestorePolicy p) const;
    int longPaths() const;      // destinations of 260 characters and longer
    int newDirs() const;        // of dirs, those not on the computer yet
};

// Outcome of Restorer::run().
struct RestoreResult {
    int restored = 0;           // written to the place they had
    int replaced = 0;           // of them, over an older (or any, by policy) file
    int keptBoth = 0;           // written next to an existing file under another name
    int skipped = 0;
    qint64 bytes = 0;
    QVector<QPair<QString, QString>> errors;   // (place on the computer, why)
    QStringList written;
    bool cancelled = false;
    bool sourceLost = false;    // the backup drive went away
    bool destLost = false;      // the destination drive went away
    int dirsMade = 0;           // empty folders made (RestorePlan::dirs)

    int total() const { return restored + keptBoth; }
};

// Brings files of a category's copy back to the computer: a plan first, then a run. Reads the
// drive only; writes on the computer through a temp file replaced in one step, keeps the copy's
// time, never deletes a file of the computer.
class Restorer
{
public:
    using ProgressFn = std::function<void(qint64 done, qint64 total, int index, int count,
                                          const QString &dst)>;
    static constexpr int kChunk = 1 << 20;
    static constexpr qint64 kSameTimeMs = 2000;   // FAT keeps times to 2 s
    static constexpr int kLongPath = 260;
    static constexpr int kMaxName = 255;          // UTF-16 units in a file name (NTFS, exFAT)

    static QString deletedFolder() { return deletedFolderName(); }
    static QString versionsFolder() { return versionsFolderName(); }

    // Folders of the computer by subfolder on the drive, for this category's sources.
    // unknown: subfolders whose content came from elsewhere (left out).
    static QHash<QString, QString> originalPlaces(const BackupSet &set,
                                                  const QStringList &unknown = {});
    // Path in the category folder -> path in the mirror: "_Видалені/<date>/" is dropped;
    // of a version «_Версії/<path of the file>/<date>.<ext>» it is the path of the file (a
    // folder in «_Версії» is a folder of the mirror: "_Версії/" alone is dropped).
    static QString mirrorRel(const QString &rel);
    // When a «_Видалені/<date>/...» entry was moved there; invalid for other paths.
    static QDateTime deletedAt(const QString &rel);
    // Which state of its file a version «_Версії/.../<date>.<ext>» is (its time of change, to
    // the second); invalid for other paths.
    static QDateTime versionAt(const QString &rel);
    // Versions of the file at mirror path rel ("Label/dir/a.txt") in the category folder, newest
    // first (paths in the category folder).
    static QStringList versionsOf(const QString &categoryRoot, const QString &rel);
    // Place on the computer of a path in the category folder; empty when unknown.
    static QString destination(const RestoreTarget &t, const QString &rel);

    // fatDrive: the copy is on a FAT-family drive; the same size an hour off (within 2 s)
    // then counts as Identical too (hourShift()). Never on NTFS.
    static RestoreItem::State classify(qint64 size, qint64 mtime, qint64 dstSize,
                                       qint64 dstMtime, bool fatDrive = false);
    static bool hourShift(qint64 size, qint64 mtime, qint64 dstSize, qint64 dstMtime);
    // "a.txt" -> "a (з копії 2026-12-10 09-30).txt", "(2)" added until the name is free. The
    // name is shortened before the tag so it never exceeds kMaxName.
    static QString keepBothName(const QString &dst, const QDateTime &copyTime);
    static bool writes(const RestoreItem &it, RestorePolicy p);

    // selected: files and folders inside categoryRoot. onFile: files looked at so far.
    static RestorePlan plan(const QString &categoryRoot, const QStringList &selected,
                            const RestoreTarget &target, std::atomic_bool *cancel = nullptr,
                            const std::function<void(int)> &onFile = {});
    // A missing or read-only destination drive or too little free space, as a message for
    // the user; empty when the policy's files fit.
    static QString checkSpace(const RestorePlan &plan, RestorePolicy p);
    static RestoreResult run(const RestorePlan &plan, RestorePolicy p, std::atomic_bool *cancel,
                             const ProgressFn &progress = {});
};
