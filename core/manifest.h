/*
 * LocalStorage - project folders backup to an external drive
 * File:    manifest.h
 * Author:  Astor
 * Created: 04.12.2026   Version: 1.1   Modified: 04.12.2026
 */
#pragma once

#include <QByteArray>
#include <QHash>
#include <QPair>
#include <QSet>
#include <QString>

#include <array>
#include <atomic>

// Size, mtime and SHA-256 of every file in the copy, stored on the drive, and where each
// subfolder of the category folder was copied from.
// On the drive (version 3): "files": {"Label/dir/a.txt": [size, mtime, "sha256 hex"]}; the
// hash is left out for files never read by this program (taken over without copying, or
// copied by older versions). Version 2 (no hashes) is read the same way. "dirs" (left out
// when there are none, absent in manifests of older versions): ["Label/dir", ...].
class Manifest
{
public:
    struct Entry {
        qint64 size = 0;
        qint64 mtime = 0;
        std::array<quint8, 32> sha{};   // all zero: no checksum known

        bool hasHash() const;
        QByteArray hash() const;   // 32 bytes, or empty
        void setHash(const QByteArray &sha256);   // 32 bytes; anything else clears it
        void clearHash() { sha.fill(0); }
    };
    // Size recorded by Verifier::repair for a file that must be copied again: no file has it,
    // so the planner sees the file as changed.
    static constexpr qint64 kRecopy = -1;
    // The folder a subfolder of the copy is synced from.
    struct Origin {
        QString path;          // folder on that computer, '/' separators
        QString computerId;
        QString computerName;
        bool operator==(const Origin &o) const;
        bool operator!=(const Origin &o) const { return !(*this == o); }
    };

    // A file that is not there (no sync so far) is an empty list: true. False when it is there
    // but cannot be read (no access, an I/O error, a read broken off; *error: the reason only)
    // or is damaged (*error: "Список файлів копії пошкоджено: ..."): no list at all, never to
    // be taken for an empty one or saved over.
    bool load(const QString &path, QString *error = nullptr);
    // The same, stopped when *cancel is set: checked while the file is read, between reading
    // and parsing, and every 4096 entries (the parse of the text itself is one call that
    // cannot be stopped). A stopped load returns false with *cancelled true and *error left
    // as it was, and leaves the manifest empty: no result - neither the list of the copy nor
    // a damaged one. cancel may be null; *cancelled is set false otherwise.
    bool load(const QString &path, QString *error, const std::atomic_bool *cancel,
              bool *cancelled);
    bool save(const QString &path, QString *error = nullptr) const;

    // Without a checksum.
    void set(const QString &rel, qint64 size, qint64 mtime)
    {
        m_files.insert(rel, {size, mtime, {}});
    }
    void set(const QString &rel, const Entry &e) { m_files.insert(rel, e); }
    // Sets the checksum of a file already recorded; false if it is not.
    bool setHash(const QString &rel, const QByteArray &sha256);
    void remove(const QString &rel) { m_files.remove(rel); }
    bool contains(const QString &rel) const { return m_files.contains(rel); }
    Entry value(const QString &rel) const { return m_files.value(rel); }
    int size() const { return m_files.size(); }
    QList<QString> keys() const { return m_files.keys(); }
    // Subfolders (first path component) that hold files of the copy, lower case.
    QSet<QString> foldersWithFiles() const;
    // The same files (size, time, checksum), origins, folders and names: saving one over the
    // other would change nothing but the time of the save.
    bool sameContent(const Manifest &o) const;

    QHash<QString, Origin> origins;   // subfolder name (lower case) -> origin
    // Empty folders of the copy ("Label/dir") made because the computer has them: a sync
    // removes one only when it is gone from the computer (and empty on the drive). Folders
    // not recorded (made by hand, or by versions before 0.16) are never removed for that.
    QSet<QString> dirs;

    QString setId;
    QString setName;

private:
    QHash<QString, Entry> m_files;
};
