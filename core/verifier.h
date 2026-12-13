/*
 * LocalStorage - project folders backup to an external drive
 * File:    verifier.h
 * Author:  Astor
 * Created: 13.12.2026   Version: 1.0   Modified: 13.12.2026
 */
#pragma once

#include "backupset.h"
#include "types.h"

#include <atomic>
#include <functional>

// «Перевірити копію»: whether the copy of a category on the drive is still what its manifest
// says. Quick: every file is there with its size and time. Full: its contents too, by the
// SHA-256 kept in the manifest; a file without one is compared with the original on this
// computer if that has not changed, and its checksum is recorded then. Files in the synced
// subfolders that the manifest does not know are reported as extra (information only).
// Nothing in the copy is ever written; only the manifest, with new checksums, at the end.
namespace Verifier {

using ProgressFn = std::function<void(const Progress &)>;

// Problems, as RunResult::errors reasons.
inline const char *const kMissing = "Файла немає на диску";
inline const char *const kWrongSize = "Розмір не збігається зі списком файлів копії";
inline const char *const kWrongTime = "Час зміни не збігається зі списком файлів копії";
inline const char *const kWrongHash = "Вміст пошкоджено: контрольна сума не збігається";
inline const char *const kUnreadable = "Не вдалося прочитати файл: ";
// At most this many notes are kept in a result (the counts are always exact).
constexpr int kMaxNotes = 1000;

// only: folders of set (as in set.sources) to verify; empty: the whole category, kept copies
// included. cancel and pause are polled between files and while reading.
// Status: Ok (no problems), Partial (problems in errors), Cancelled, Failed (no drive, the
// manifest cannot be read, or the drive went away; then nothing is written).
RunResult run(const BackupSet &set, const DriveInfo &drive, bool deep,
              const QStringList &only, std::atomic_bool *cancel, std::atomic_bool *pause,
              const ProgressFn &progress = {});

// The files a repair of verification r works on: its problems with a path.
QStringList problemFiles(const RunResult &r);

struct RepairResult {
    int removed = 0;   // entries taken out of the manifest: synced again as new or changed
    // Entries left with size Manifest::kRecopy: the damaged file on the drive still has the
    // size and time of the original, so without an entry it would be taken over as it is.
    int marked = 0;
    QVector<QPair<QString, QString>> kept;   // (path, why) not touched
    QStringList sources;   // folders of the category to sync now (as in set.sources)
    QString error;         // the manifest could not be read or written; nothing changed
};
// Makes the next sync copy the files again: their manifest entries go (or are marked), the
// damaged files stay until the sync replaces them. A file whose original is gone from this
// computer, or whose folder is not synced from here, keeps its entry: the copy may be the
// only one left. Runs on the drive: call it in the engine thread.
RepairResult repair(const BackupSet &set, const DriveInfo &drive, const QStringList &files);

// Files and bytes recorded in the manifest (in subfolders `folders`, if given): what a full
// verification reads. Reads the manifest.
qint64 bytesInCopy(const QString &driveRoot, const QString &setId,
                   const QStringList &folders = {}, int *files = nullptr);

}
