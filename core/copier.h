/*
 * LocalStorage - project folders backup to an external drive
 * File:    copier.h
 * Author:  Astor
 * Created: 04.12.2026   Version: 1.2   Modified: 13.12.2026
 */
#pragma once

#include "types.h"

#include <QCryptographicHash>

#include <atomic>
#include <functional>
#include <future>
#include <memory>
#include <system_error>

// SHA-256 of a stream of chunks, each hashed in a helper thread while the caller reads (and
// writes) the next one: the hash costs about as much CPU time as a fast drive needs for the
// data, so it runs beside the I/O instead of after it. add() keeps its own reference to the
// chunk (implicit sharing): the caller may reuse its buffer, which then detaches.
class Sha256Pipe
{
public:
    ~Sha256Pipe() { wait(); }
    void add(const QByteArray &chunk)
    {
        wait();
        try {
            m_job = std::async(std::launch::async, [this, chunk]() { m_hash.addData(chunk); });
        } catch (const std::system_error &) {
            m_hash.addData(chunk);   // no thread to be had now: hashed here
        }
    }
    QByteArray result()
    {
        wait();
        return m_hash.result();
    }

private:
    void wait()
    {
        if (m_job.valid())
            m_job.get();
    }
    QCryptographicHash m_hash{QCryptographicHash::Sha256};
    std::future<void> m_job;
};

// Outcome of Copier::run().
struct CopyResult {
    int copied = 0;
    qint64 bytes = 0;
    QStringList removed;
    QVector<QPair<QString, QString>> errors;
    bool cancelled = false;
    bool driveLost = false;
    int versionsSaved = 0;   // old copies moved to «_Версії» (keepVersions)
    QStringList madeDirs;      // Plan::makeDirs made
    QStringList removedDirs;   // Plan::removeDirs removed (or already gone)
};

// Executes a plan: copies new and changed files, removes or moves deleted ones, makes the
// empty folders of the computer and removes empty ones it no longer has. In this order; a
// folder is only ever removed with rmdir, so one holding anything stays.
class Copier
{
public:
    using ProgressFn = std::function<void(qint64, qint64, int, int, const QString &)>;
    using CopiedFn = std::function<void(const PlanItem &)>;

    // Reads every copy back before it replaces the old one and compares the checksums.
    bool verify = false;
    // Called before each file is removed from the copy: index, count, path in the copy.
    std::function<void(int, int, const QString &)> onRemove;
    // Called for each file copied, before onCopied: its SHA-256 (32 bytes), computed from the
    // data written while the source was read, for the manifest.
    std::function<void(const PlanItem &, const QByteArray &)> onCopiedHash;
    static constexpr int kChunk = 1 << 20;
    // Files of up to this many bytes (PlanItem::size) are hashed in the copying thread: a file
    // of one chunk has no next chunk to read while its hash is made, so the helper thread only
    // adds a hand-over. Larger ones are hashed in the helper thread beside the reading and
    // writing. Tests may change it.
    static inline qint64 hashInlineMax = kChunk;

    // Previous versions (BackupSet::keepVersions). With keepVersions > 0 and versionsRoot set
    // («<category folder>/_Версії»), the file a copy replaces is first renamed (on the drive,
    // never copied) to versionsRoot/<rel>/<its mtime>.<ext> (versionName()); then the newest
    // keepVersions of that file are kept. A copy of the drive that already has the size and
    // time of the new state is no older version and is replaced as before.
    int keepVersions = 0;
    QString versionsRoot;

    // The steps of putting a copy in place (copyFile), in this order:
    //   1. the new contents are written to a temp file next to the copy (TempWritten);
    //   2. the old copy is renamed into versionsRoot (VersionSaved; only when it is kept);
    //   3. the temp file replaces / takes the name of the copy (Replaced);
    //   4. the caller records the new state in the manifest (onCopiedHash), saved later.
    // The manifest keeps the old state of the file until 4. A run that dies:
    //   before 2 - the old copy is in place; the next sync copies the file again (and keeps
    //              the old copy as a version then); its temp is removed by the engine;
    //   after 2  - the old copy is a version, the file is missing from the copy; the next
    //              sync sees the source differ from the manifest and copies it (nothing to
    //              keep: no file in place);
    //   after 3  - the new copy is in place, the old one a version; the next sync copies the
    //              file once more, but keeps no version: the copy already has the new state.
    // If 2 fails the copy is not replaced (an error, the next sync tries again); if 3 fails
    // the version is put back in place.
    enum class Step { TempWritten, VersionSaved, Replaced };
    // Tests only: called after each step with the path of the file in the copy; a test makes
    // the run "die" there by throwing.
    static inline std::function<void(Step, const QString &)> stepHook;
    // Tests only. threadHook: called right before the hash thread is started; a throw there is
    // taken as a thread that could not be started (the file is then hashed in the copying
    // thread). verifyHook: called before each chunk read back (verify), with the path of the
    // file in the copy.
    static inline std::function<void()> threadHook;
    static inline std::function<void(const QString &)> verifyHook;

    // "2026-12-10 09-30-05.txt" for file name "a.txt" changed at that time (local); k > 1:
    // "2026-12-10 09-30-05 (2).txt".
    static QString versionName(const QString &fileName, qint64 mtimeMs, int k = 1);
    // Parses a name made by versionName(); false for any other name.
    static bool parseVersionName(const QString &name, QDateTime *at = nullptr, int *k = nullptr);
    // Moves file to dir/versionName(...) (the first free k); the path, or empty and *error.
    static QString saveVersion(const QString &file, const QString &dir, QString *error);
    // Leaves the newest `keep` versions in dir: kept (just saved, always kept) and keep - 1
    // others, newest by name. Failures are ignored (the next version saved tries again).
    static void pruneVersions(const QString &dir, int keep, const QString &kept);

    CopyResult run(const Plan &plan, const QString &destRoot, const QString &trashRoot,
                   std::atomic_bool *cancel, std::atomic_bool *pause,
                   const ProgressFn &progress, const CopiedFn &onCopied);

    // A free name for the temp file of dst, in dst's folder: "~<random>.lstmp". Short, so a
    // file whose name already uses the 255 characters NTFS allows still gets one. Temps are
    // known by the ".lstmp" ending only (scanner, restore, the engine's clean-up of the
    // folders a run wrote into).
    static QString tempPath(const QString &dst);

    // sha256: receives the checksum of the file copied. versionSaved: set when the old copy
    // was kept as a version (keepVersions). Not for two threads at once on one Copier.
    // Within run() the folders of dst are made below destRoot only, never destRoot itself (it
    // must still be there); on its own, as mkpath makes them. A stop (cancel) or a pause is
    // noticed between chunks, also while the copy is read back (verify): a stopped copy
    // leaves no temp file and fails with "Скасовано".
    bool copyFile(const PlanItem &it, const QString &dst, std::atomic_bool *cancel,
                  std::atomic_bool *pause, const std::function<void(qint64)> &onChunk,
                  QString *error, QByteArray *sha256 = nullptr, bool *versionSaved = nullptr);

private:
    // What copyFile keeps from file to file: the buffers, the hash thread, the folders made.
    struct Scratch;
    // A copy of a Copier starts with none of its own.
    struct ScratchPtr {
        ScratchPtr();
        ScratchPtr(const ScratchPtr &);
        ScratchPtr &operator=(const ScratchPtr &);
        ~ScratchPtr();
        std::unique_ptr<Scratch> p;
    };
    ScratchPtr m_scratch;
    Scratch &scratch();
};
