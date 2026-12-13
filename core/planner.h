/*
 * LocalStorage - project folders backup to an external drive
 * File:    planner.h
 * Author:  Astor
 * Created: 04.12.2026   Version: 1.2   Modified: 13.12.2026
 */
#pragma once

#include "manifest.h"
#include "types.h"

#include <functional>

// Compares the source with the manifest and the copy.
namespace Planner {
constexpr qint64 kTimeToleranceMs = 2000;
constexpr qint64 kFat32Limit = 4294967295LL;

// The copy on the drive is looked at folder by folder: each folder of the copy that holds files
// to look up is listed once (platform::listDir), a file at a time only where a listing cannot
// answer for sure; the plan is the one per-file queries give.
// poll (optional) is called every 256 files of the source and of the copy, never while a
// folder of the copy is open for listing: it may wait (pacing). listPoll (optional) is called
// every 256 entries of a folder listing, with the folder open (in use): it must not wait,
// only check a stop. False from either stops the build. A stopped build returns a plan with
// an error (never valid()) and sets *stopped: it is no plan of anything. *stopped is false
// otherwise.
// A file of the source not in the manifest is taken over (unchanged) when the copy has it
// with the same size and time, asked of the file's own record (platform::fileSizeTime).
Plan build(const QVector<FileEntry> &source, const Manifest &manifest,
           const QString &destRoot, const QString &fsType,
           const std::function<bool()> &poll = {}, bool *stopped = nullptr,
           const std::function<bool()> &listPoll = {});
// Coarse key of a path for finding case-only renames: names Windows takes for one
// (platform::sameFileName) always have the same key; the key alone never decides.
QString caseKey(const QString &path);
// Empty folders: fills p.emptyDirs, p.makeDirs (those missing in the copy) and p.removeDirs
// (folders recorded in the manifest that are no longer among `dirs` and hold no file on the
// drive). emptyDirs and dirs as Scanner::scan lists them for the folders scanned; removals
// outside them are for the caller to filter out (Engine::planWith).
void planDirs(Plan &p, const QStringList &emptyDirs, const QStringList &dirs,
              const Manifest &manifest, const QString &destRoot);
// True when there is a file (of any kind, temps too) in dir or below it.
bool holdsFiles(const QString &dir);
}
