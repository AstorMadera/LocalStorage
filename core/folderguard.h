/*
 * LocalStorage - project folders backup to an external drive
 * File:    folderguard.h
 * Author:  Astor
 * Created: 12.12.2026   Version: 1.0   Modified: 12.12.2026
 */
#pragma once

#include "backupset.h"
#include "drivewatcher.h"
#include "manifest.h"

#include <QSet>
#include <QString>
#include <QVector>

// Decides whether a folder of a category may be synced into its subfolder on the drive.
// A subfolder is identified by where it was copied from (computer + folder path, kept in
// the manifest and in the category descriptions on the drive), never by its name alone:
// two folders named "Project" from different places never share one copy.
namespace FolderGuard {

enum class State {
    New,            // no such subfolder on the drive yet
    Ours,           // synced from this very folder of this computer before
    Adopted,        // the user chose to sync into the existing subfolder
    Unknown,        // exists on the drive, nobody synced it: copied by hand or another program
    OtherOrigin,    // this category synced another folder into it earlier
    OtherCategory,  // used by another category of this computer (deleted, older version)
    OtherComputer,  // used by a category of another computer: never written to
    // The category's manifest is there but cannot be read (no access, damaged, a folder in
    // its place): whose the subfolder is cannot be told. Never written to, adopted or
    // renamed until it can be read again.
    Unreadable,
};

struct Check {
    State state = State::New;
    QString owner;    // who uses the subfolder, for messages; empty for New/Ours
    bool blocks() const;
    bool canAdopt() const { return state == State::Unknown || state == State::OtherOrigin
                                   || state == State::OtherCategory; }
};

// What the manifest says about the subfolders: their origins and which hold files.
struct CopyInfo {
    QHash<QString, Manifest::Origin> origins;   // lower-case subfolder -> origin
    QSet<QString> withFiles;                    // lower-case subfolders with files
    // The manifest is there but could not be read: origins and withFiles say nothing (not
    // "owns nothing"). A missing manifest (no sync yet) is not unreadable.
    bool unreadable = false;
};
CopyInfo copyInfo(const Manifest &m);
// Reads the category manifest on the drive; cached by file size and time. One that cannot be
// read gives unreadable (never cached: read again next time).
CopyInfo copyInfo(const QString &driveRoot, const QString &setId);

// One result per source of set, in the order of set.sources. With info.unreadable a source
// whose subfolder is on the drive or claimed by another category is Unreadable (one of another
// computer stays OtherComputer); one with nothing there and unclaimed is New.
QVector<Check> check(const BackupSet &set, const QString &driveRoot, const CopyInfo &info);
QVector<Check> check(const BackupSet &set, const QString &driveRoot);
// One source (index i of set.sources) with the descriptions of the categories sharing set's
// drive folder already read (marker::sharing(driveRoot, set)): for several folders of one run
// without reading every description again. The same result as check(...)[i] when nothing on
// the drive changed meanwhile.
Check checkOne(const BackupSet &set, int i, const QString &driveRoot, const CopyInfo &info,
               const QVector<marker::DriveCategory> &sharing);

// Why a source is not synced, for the plan and the journal.
QString message(const BackupSet &set, int sourceIndex, const Check &c);

// A subfolder name for a new folder of set that nothing on the drive uses: "base (2)" ...
QString freeName(const BackupSet &set, const QString &driveRoot, const QString &base);

// True when dir holds nothing but "*.lstmp" temps and empty folders: the leftover of a first
// run that never ended. Breadth first, stops at the first real file; past maxDirs folders or
// maxEntries entries it gives up and answers false (taken for someone's copy). A folder in it
// that cannot be listed (access denied) also gives false.
bool onlyTemps(const QString &dir, int maxDirs = 256, int maxEntries = 4096);

bool samePath(const QString &a, const QString &b);
}
