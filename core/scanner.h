/*
 * LocalStorage - project folders backup to an external drive
 * File:    scanner.h
 * Author:  Astor
 * Created: 04.12.2026   Version: 1.2   Modified: 13.12.2026
 */
#pragma once

#include "backupset.h"
#include "types.h"

#include <QRegularExpression>
#include <atomic>
#include <functional>

// Wildcard excludes: patterns without '/' match names, with '/' match paths. Case is ignored.
// The usual name patterns ("node_modules", "*.tmp", "build-*", "*.pro.user.*") are compared
// as text; those with '?', '[', ']' or '*' elsewhere, and all path patterns, by a regex.
class ExcludeMatcher
{
public:
    explicit ExcludeMatcher(const QStringList &patterns);
    bool excluded(const QString &name, const QString &rel) const;

private:
    QStringList m_equal;      // the whole name
    QStringList m_suffix;     // "*text"
    QStringList m_prefix;     // "text*"
    QStringList m_contains;   // "*text*"
    QVector<QRegularExpression> m_byName;
    QVector<QRegularExpression> m_byPath;
};

// Lists source files; excluded folders are not entered.
namespace Scanner {
// unreadable: paths inside the category folder ("Label/sub") of folders that could not
// be read, or were gone or could not be read any more half way (Mode::Exact: a file of the
// listing not found while its folder cannot be listed); their files must not be treated as
// deleted. A file whose own record cannot be asked (Mode::Exact) keeps the listing's size and
// time.
// onDir is called for every folder entered: source index, files listed so far, the folder;
// and again for the same folder every 256 entries taken from its listing. It is never called
// while a folder is open for listing (the caller may wait there: pacing); *cancel is checked
// inside big listings too. A scan stopped by *cancel is no listing: its result is incomplete.
// dirs: every folder below the folders of set ("Label/sub", not "Label" itself), unreadable
// ones too; emptyDirs: those of them without a file to copy anywhere below (empty, or with
// excluded content only), which the copy holds as empty folders. Excluded folders are in
// neither.
// mode: Exact (for everything that copies or removes) asks every file found in a folder's
// listing for its size and time once more (platform::fileSizeTime); Fast takes them from the
// listing, which may show an old size and time for a hard link written through another name
// (platform::listDir): only for checks that copy nothing.
enum class Mode { Exact, Fast };
using DirFn = std::function<void(int, int, const QString &)>;
QVector<FileEntry> scan(const BackupSet &set, std::atomic_bool *cancel, QStringList *errors,
                        QStringList *unreadable = nullptr, const DirFn &onDir = {},
                        QStringList *dirs = nullptr, QStringList *emptyDirs = nullptr,
                        Mode mode = Mode::Exact);
// Bytes in dir that a sync copies (temporary .lstmp files counted too); rel is dir's path
// inside its source folder, for path excludes. An excluded subfolder is counted in full on
// its own (no excludes below it) but not added to its parent. Links are not followed. Sizes
// come from the folders' listings (Mode::Fast).
// done(folder, bytes) is called for dir and every folder below it once it is counted; an
// unreadable folder counts 0. Once alive turns false the count stops soon (within 256
// entries) and no more folders are reported; the result is then incomplete.
using SizeFn = std::function<void(const QString &, qint64)>;
qint64 folderSize(const QString &dir, const QString &rel, const ExcludeMatcher *ex,
                  const std::atomic_bool &alive, const SizeFn &done);
}
