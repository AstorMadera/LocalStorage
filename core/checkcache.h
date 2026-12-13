/*
 * LocalStorage - project folders backup to an external drive
 * File:    checkcache.h
 * Author:  Astor
 * Created: 13.12.2026   Version: 1.0   Modified: 13.12.2026
 */
#pragma once

#include <QDateTime>
#include <QHash>
#include <QString>
#include <QStringList>
#include <functional>
#include <optional>

// Results of the background check per category and source folder, kept in a JSON file
// (Config::dataDir()/checks.json) so that a check interrupted by a restart, a cancel or a
// disconnected drive resumes with the folders not checked yet instead of starting over.
//
// Sources are keyed by BackupSet::labelKey(), so "C:\Work\App" and "c:/work/app" are the
// same folder. A result counts (fresh()) only while its signature equals the one the caller
// computes now and it is not older than maxAgeSecs. The signature should cover everything
// that changes the result without touching the source folder: the category's excludes, the
// drive uuid, the subfolder name on the drive, the size+mtime of the manifest on the drive
// (any sync rewrites it). Build it with makeSignature(). Changes inside the source folder
// itself are not detected: that is what maxAgeSecs is for.
//
// The file: {"version": 1, "sets": {"<set id>": {"<labelKey>": {"source", "checkedAt",
// "files", "bytes", "removed", "dirs", "error", "signature"}}}}; "dirs" (empty folders to
// make or remove) is left out when 0 and absent in files of older versions (read as 0).
// Unknown fields are ignored; a missing, unreadable or corrupt file, or another version,
// leaves the cache empty.
//
// Not thread-safe: use one instance from one thread (the controller, GUI thread).
class CheckCache
{
public:
    struct Entry {
        QDateTime checkedAt;       // when the folder was checked
        int pendingFiles = 0;      // files to copy (new or changed)
        qint64 pendingBytes = 0;   // their size
        int pendingRemoved = 0;    // files to delete from the copy (or keep as deleted)
        int pendingDirs = 0;       // empty folders to make in the copy or remove from it
        QString error;             // non-empty: the check of this folder failed
        QString signature;         // see the class comment
        bool hasChanges() const
        {
            return pendingFiles > 0 || pendingRemoved > 0 || pendingDirs > 0;
        }
    };

    // Sum over the sources of a category.
    struct Totals {
        int files = 0;             // sums over fresh entries without an error
        qint64 bytes = 0;
        int removed = 0;
        int dirs = 0;              // empty folders to make or remove
        int fresh = 0;             // sources with a fresh entry (failed ones included)
        QStringList failed;        // sources whose fresh entry has an error
        QStringList toCheck;       // sources without a fresh entry, in the order given
        QDateTime oldest;          // earliest checkedAt among fresh entries; null if none
        bool complete() const { return toCheck.isEmpty(); }
        bool hasChanges() const { return files > 0 || removed > 0 || dirs > 0; }
    };

    explicit CheckCache(const QString &filePath);
    QString filePath() const { return m_path; }

    // Replaces the contents with the file. Returns true when the file was read, or does not
    // exist (empty cache); false when it is unreadable, corrupt or of another version (the
    // cache is empty then and the next save() overwrites the file). Never throws.
    bool load();
    // Writes the whole cache atomically (QSaveFile); creates the folder. False on failure:
    // the previous file is left as it was, no temporary file remains.
    bool save() const;
    // Something changed since load()/save().
    bool isDirty() const { return m_dirty; }

    // Stores (replaces) the result for one folder.
    void put(const QString &setId, const QString &source, const Entry &e);
    // The stored entry whatever its age or signature.
    std::optional<Entry> entry(const QString &setId, const QString &source) const;
    // The entry if it is valid now: same signature, checkedAt not later than now + 60 s
    // (clock moved back = stale) and, when maxAgeSecs >= 0, not older than maxAgeSecs.
    // maxAgeSecs < 0: no age limit.
    std::optional<Entry> fresh(const QString &setId, const QString &source,
                               const QString &signature, const QDateTime &now,
                               int maxAgeSecs) const;
    // Drops one folder, or the whole category when source is empty. True if anything went.
    bool forget(const QString &setId, const QString &source = {});
    // Keeps only the categories (set id -> its sources) that exist. True if anything went.
    bool prune(const QHash<QString, QStringList> &existing);
    void clear();

    // Totals of a category: one signature for all sources, or one per source.
    Totals totals(const QString &setId, const QStringList &sources, const QString &signature,
                  const QDateTime &now, int maxAgeSecs) const;
    Totals totals(const QString &setId, const QStringList &sources,
                  const std::function<QString(const QString &source)> &signatureOf,
                  const QDateTime &now, int maxAgeSecs) const;

    // Number of stored entries: of one category, or of all when setId is empty.
    int count(const QString &setId = {}) const;

    // Short, stable hash (hex) of the parts, in their order: makeSignature({excludes.join,
    // driveUuid, subfolder, manifestSize, manifestMtime}). Sort lists first if their order
    // does not matter.
    static QString makeSignature(const QStringList &parts);

private:
    struct Item {
        QString source;   // as given to put(), for the file and for diagnostics
        Entry e;
    };

    QString m_path;
    QHash<QString, QHash<QString, Item>> m_sets;   // set id -> labelKey -> item
    mutable bool m_dirty = false;
};
