/*
 * LocalStorage - project folders backup to an external drive
 * File:    copier.cpp
 * Author:  Astor
 * Created: 04.12.2026   Version: 1.2   Modified: 13.12.2026
 */
#include "copier.h"
#include "planner.h"
#include "platform.h"

#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QSet>
#include <QThread>

#include <algorithm>
#include <condition_variable>
#include <mutex>
#include <thread>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

static void waitWhilePaused(std::atomic_bool *pause, std::atomic_bool *cancel)
{
    while (pause && *pause && !(cancel && *cancel))
        QThread::msleep(100);
}

namespace {

// The helper thread of a Copier: hashes one chunk while the copying thread reads and writes
// the next. One thread for all the files: a thread started per chunk costs about a
// millisecond on Windows, more than the hash of a small file.
class HashThread
{
public:
    ~HashThread()
    {
        {
            const std::lock_guard<std::mutex> lock(m_mutex);
            m_quit = true;
        }
        m_cv.notify_all();
        if (m_thread.joinable())
            m_thread.join();
    }
    // Adds size bytes at data to hash; neither may be touched until wait(). False when the
    // thread could not be started (nothing was done: the caller hashes the chunk itself).
    bool start(QCryptographicHash *hash, const char *data, qint64 size)
    {
        if (!m_thread.joinable()) {
            try {
                if (Copier::threadHook)
                    Copier::threadHook();
                m_thread = std::thread([this] { loop(); });
            } catch (...) {   // std::system_error: no thread to be had now
                return false;
            }
        }
        {
            const std::lock_guard<std::mutex> lock(m_mutex);
            m_hash = hash;
            m_data = data;
            m_size = size;
            m_busy = true;
        }
        m_cv.notify_all();
        return true;
    }
    void wait()
    {
        std::unique_lock<std::mutex> lock(m_mutex);
        m_cv.wait(lock, [this] { return !m_busy; });
    }

private:
    void loop()
    {
        std::unique_lock<std::mutex> lock(m_mutex);
        for (;;) {
            m_cv.wait(lock, [this] { return m_busy || m_quit; });
            if (!m_busy)
                return;
            lock.unlock();
            m_hash->addData(QByteArrayView(m_data, m_size));
            lock.lock();
            m_busy = false;
            m_cv.notify_all();
        }
    }

    std::mutex m_mutex;
    std::condition_variable m_cv;
    QCryptographicHash *m_hash = nullptr;
    const char *m_data = nullptr;
    qint64 m_size = 0;
    bool m_busy = false;
    bool m_quit = false;
    std::thread m_thread;
};

// Waits for the chunk being hashed when it goes out of scope: no return (or exception) leaves
// the thread reading a buffer or a hash that is gone.
struct HashJoin {
    HashThread *thread;
    ~HashJoin()
    {
        if (thread)
            thread->wait();
    }
};

// SHA-256 of the chunks given to add(): in the calling thread, or (piped) in the helper
// thread while the caller goes on, each chunk then from the other of two buffers.
class ChunkHash
{
public:
    ChunkHash(HashThread *piped, QByteArray *buffers) : m_join{piped}, m_buffers(buffers) {}
    // The buffer for the next chunk: free to fill.
    char *buffer()
    {
        QByteArray &b = m_buffers[m_join.thread ? m_next : 0];
        if (b.size() != Copier::kChunk)
            b = QByteArray(Copier::kChunk, Qt::Uninitialized);
        return b.data();
    }
    // n bytes at buffer(), which must not change until the next buffer() is filled and added.
    void add(const char *data, qint64 n)
    {
        if (!m_join.thread) {
            m_hash.addData(QByteArrayView(data, n));
            return;
        }
        m_join.thread->wait();   // the chunk before, in the other buffer
        if (!m_join.thread->start(&m_hash, data, n)) {
            // No helper thread: this chunk and the rest hashed here, in the same order.
            m_join.thread = nullptr;
            m_hash.addData(QByteArrayView(data, n));
            return;
        }
        m_next ^= 1;
    }
    QByteArray result()
    {
        if (m_join.thread)
            m_join.thread->wait();
        return m_hash.result();
    }

private:
    QCryptographicHash m_hash{QCryptographicHash::Sha256};
    HashJoin m_join;   // after m_hash: destroyed (waited for) before it
    QByteArray *m_buffers;
    int m_next = 0;
};

} // namespace

struct Copier::Scratch {
    QByteArray buffers[2];   // kChunk each, made when first needed
    QSet<QString> dirs;      // folders mkpath made or found in this run
    QString root;            // run(): the category folder, absolute; folders made below only
    HashThread hasher;       // last: stopped before the buffers go
};

// dir and the folders above it that are missing, made one by one up to root (absolute, clean),
// which must exist and is never made: a drive letter taken by another volume since the run
// began has no category folder, and nothing is written there.
static bool makeBelow(const QString &root, const QString &dir)
{
    if (dir.size() <= root.size())
        return dir.compare(root, Qt::CaseInsensitive) == 0 && QFileInfo(root).isDir();
    if (QFileInfo(dir).isDir())
        return true;
    const QString parent = QFileInfo(dir).absolutePath();
    if (parent.size() >= dir.size())
        return false;
    if (!QDir().mkdir(dir) && !QFileInfo(dir).isDir()) {
        if (!makeBelow(root, parent))
            return false;
        return QDir().mkdir(dir) || QFileInfo(dir).isDir();
    }
    return true;
}

// The folder dir for a file of the copy: made below root only (makeBelow) when root is set and
// holds it, with mkpath as before otherwise (copyFile on its own); never while root is gone.
static bool makeFolder(const QString &root, const QString &dir)
{
    if (root.isEmpty())
        return QDir().mkpath(dir);
    if (dir.startsWith(root + '/', Qt::CaseInsensitive))
        return makeBelow(root, dir);
    return QFileInfo(root).isDir() && QDir().mkpath(dir);
}

Copier::ScratchPtr::ScratchPtr() = default;
Copier::ScratchPtr::ScratchPtr(const ScratchPtr &) {}
Copier::ScratchPtr &Copier::ScratchPtr::operator=(const ScratchPtr &) { return *this; }
Copier::ScratchPtr::~ScratchPtr() = default;

Copier::Scratch &Copier::scratch()
{
    if (!m_scratch.p)
        m_scratch.p = std::make_unique<Scratch>();
    return *m_scratch.p;
}

// The order of a stable sort by topFolder(rel(x)), case ignored: the keys made once each.
template <typename T, typename Rel>
static void sortByTopFolder(QList<T> &list, Rel rel)
{
    QList<QPair<QString, qsizetype>> keys;
    keys.reserve(list.size());
    for (qsizetype i = 0; i < list.size(); ++i)
        keys.append({topFolder(rel(list[i])), i});
    std::stable_sort(keys.begin(), keys.end(), [](const auto &a, const auto &b) {
        return a.first.compare(b.first, Qt::CaseInsensitive) < 0;
    });
    QList<T> sorted;
    sorted.reserve(list.size());
    for (const auto &k : std::as_const(keys))
        sorted.append(std::move(list[k.second]));
    list = std::move(sorted);
}

QString Copier::tempPath(const QString &dst)
{
    const QDir dir(QFileInfo(dst).absolutePath());
    for (;;) {
        const QString name = QString("~%1.lstmp")
                                 .arg(QRandomGenerator::global()->generate(), 8, 16, QChar('0'));
        const QString path = dir.filePath(name);
        const QFileInfo fi(path);
        if (!fi.exists() && !fi.isSymLink())
            return path;
    }
}

// A rename on the same volume: never a copy and delete (QFile::rename falls back to that, and
// MoveFile without flags moves files across volumes); fails when `to` exists.
static bool renameOnly(const QString &from, const QString &to)
{
#ifdef Q_OS_WIN
    const QString a = platform::longPath(from), b = platform::longPath(to);
    return MoveFileExW(reinterpret_cast<const wchar_t *>(a.utf16()),
                       reinterpret_cast<const wchar_t *>(b.utf16()), MOVEFILE_WRITE_THROUGH);
#else
    return !QFileInfo::exists(to) && QDir().rename(from, to);
#endif
}

QString Copier::versionName(const QString &fileName, qint64 mtimeMs, int k)
{
    const qsizetype dot = fileName.lastIndexOf('.');
    const QString ext = dot > 0 ? fileName.mid(dot) : QString();
    return QDateTime::fromMSecsSinceEpoch(mtimeMs).toString("yyyy-MM-dd HH-mm-ss")
           + (k > 1 ? QString(" (%1)").arg(k) : QString()) + ext;
}

bool Copier::parseVersionName(const QString &name, QDateTime *at, int *k)
{
    static const QRegularExpression re(
        QStringLiteral("^(\\d{4}-\\d\\d-\\d\\d \\d\\d-\\d\\d-\\d\\d)(?: \\((\\d+)\\))?(?:\\..*)?$"));
    const QRegularExpressionMatch m = re.match(name);
    if (!m.hasMatch())
        return false;
    const QDateTime t = QDateTime::fromString(m.captured(1), "yyyy-MM-dd HH-mm-ss");
    if (!t.isValid())
        return false;
    if (at)
        *at = t;
    if (k)
        *k = m.captured(2).isEmpty() ? 1 : m.captured(2).toInt();
    return true;
}

QString Copier::saveVersion(const QString &file, const QString &dir, QString *error)
{
    const QFileInfo fi(file);
    if (!QDir().mkpath(dir) || !QFileInfo(dir).isDir()) {
        *error = "не вдалося створити теку " + QDir::toNativeSeparators(dir);
        return {};
    }
    const qint64 mtime = fi.lastModified().toMSecsSinceEpoch();
    const QDir d(dir);
    for (int k = 1; k < 100000; ++k) {
        const QString path = d.filePath(versionName(fi.fileName(), mtime, k));
        const QFileInfo vi(path);
        if (vi.exists() || vi.isSymLink())
            continue;
        if (renameOnly(file, path))
            return path;
        if (QFileInfo::exists(path) || QFileInfo(path).isSymLink())
            continue;   // taken meanwhile
        *error = "не вдалося перенести файл";
        return {};
    }
    *error = "забагато версій з однаковим часом";
    return {};
}

void Copier::pruneVersions(const QString &dir, int keep, const QString &kept)
{
    if (keep <= 0)
        return;
    struct Version {
        QString path;
        QDateTime at;
        int k = 1;
    };
    QVector<Version> others;
    const QString keptName = QFileInfo(kept).fileName();
    const QFileInfoList list =
        QDir(dir).entryInfoList(QDir::Files | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot);
    for (const QFileInfo &fi : list) {
        Version v;
        if (fi.isSymLink() || fi.fileName().compare(keptName, Qt::CaseInsensitive) == 0
            || !parseVersionName(fi.fileName(), &v.at, &v.k))
            continue;
        v.path = fi.absoluteFilePath();
        others << v;
    }
    // Newest first: by the time in the name, then the later of two with one time.
    std::sort(others.begin(), others.end(), [](const Version &a, const Version &b) {
        return a.at != b.at ? a.at > b.at : a.k > b.k;
    });
    for (int i = keep - 1; i < others.size(); ++i) {
        const QString &p = others[i].path;
        QFile::setPermissions(p, QFile::permissions(p) | QFile::WriteOwner);
        QFile::remove(p);
    }
}

bool Copier::copyFile(const PlanItem &it, const QString &dst, std::atomic_bool *cancel,
                      std::atomic_bool *pause, const std::function<void(qint64)> &onChunk,
                      QString *error, QByteArray *sha256, bool *versionSaved)
{
    if (versionSaved)
        *versionSaved = false;
    Scratch &s = scratch();
    // mkpath once per folder: a folder it made or found before is taken to be there. When it
    // is not (removed or replaced by a file since), opening a file in it fails, and mkpath
    // runs then after all: the same outcome and error as with mkpath first for every file.
    const QString dir = QFileInfo(dst).absolutePath();
    bool dirChecked = false;   // mkpath ran for this file
    const auto makeDir = [&] {
        dirChecked = true;
        if (!makeFolder(s.root, dir))
            return false;
        s.dirs.insert(dir);
        return true;
    };
    const auto noDir = [&] {
        *error = "Не вдалося створити теку на диску";
        return false;
    };
    if (!s.dirs.contains(dir) && !makeDir())
        return noDir();
    QFile in(it.src);
    if (!in.open(QIODevice::ReadOnly)) {
        if (!dirChecked && !makeDir())
            return noDir();   // reported first, as when mkpath came first
        *error = "Не вдалося відкрити файл джерела: " + in.errorString();
        return false;
    }
    // Write to a temp file, then replace the old copy atomically:
    // an unplugged drive never leaves a half-written file.
    QString tmp = tempPath(dst);
    QFile out(tmp);
    bool created = out.open(QIODevice::WriteOnly | QIODevice::NewOnly);
    if (!created && !dirChecked) {
        if (!makeDir())
            return noDir();
        tmp = tempPath(dst);
        out.setFileName(tmp);
        created = out.open(QIODevice::WriteOnly | QIODevice::NewOnly);
    }
    if (!created) {
        *error = "Не вдалося створити файл на диску: " + out.errorString();
        return false;
    }
    auto fail = [&](const QString &why) {
        *error = why;
        out.close();
        QFile::remove(tmp);
        return false;
    };

    // Always hashed while read: the manifest keeps it for verifying the copy. A larger file
    // in the helper thread, while the next chunk is read and written.
    HashThread *const piped = it.size > hashInlineMax ? &s.hasher : nullptr;
    ChunkHash hash(piped, s.buffers);
    qint64 read = 0;
    for (;;) {
        waitWhilePaused(pause, cancel);
        if (cancel && *cancel)
            return fail("Скасовано");
        char *const buf = hash.buffer();
        const qint64 n = in.read(buf, kChunk);
        if (n < 0)
            return fail("Помилка читання: " + in.errorString());
        if (n == 0)
            break;
        read += n;
        hash.add(buf, n);   // piped: hashed while it is written
        if (out.write(buf, n) != n)
            return fail("Помилка запису: " + out.errorString());
        if (onChunk)
            onChunk(n);
    }
    if (!out.flush())
        return fail("Помилка запису: " + out.errorString());
    in.close();
    // Changed while it was read (or since the scan): the temp file may hold a mix of old and
    // new data. It is dropped, an older complete copy stays, the next run copies the file.
    const QFileInfo now(it.src);
    if (read != it.size || now.size() != it.size
        || now.lastModified().toMSecsSinceEpoch() != it.mtime)
        return fail("Файл змінився під час копіювання - буде скопійовано наступного разу");
    const QByteArray sha = hash.result();
    // Keep the source mtime so the next run sees the file as unchanged.
    out.setFileTime(QDateTime::fromMSecsSinceEpoch(it.mtime), QFileDevice::FileModificationTime);
    out.close();

    if (verify) {
        // Read back in whole chunks into the same buffers; a larger file hashed beside it.
        QFile chk(tmp);
        ChunkHash h2(piped, s.buffers);
        bool read = chk.open(QIODevice::ReadOnly | QIODevice::Unbuffered);
        while (read) {
            // A big file takes as long to read back as to copy: held and stopped here too.
            if (verifyHook)
                verifyHook(it.rel);
            waitWhilePaused(pause, cancel);
            if (cancel && *cancel) {
                chk.close();
                return fail("Скасовано");
            }
            char *const buf = h2.buffer();
            const qint64 n = chk.read(buf, kChunk);
            if (n <= 0) {
                read = n == 0;
                break;
            }
            h2.add(buf, n);
        }
        const QByteArray sha2 = h2.result();
        chk.close();
        if (!read || sha2 != sha) {
            QFile::remove(tmp);
            *error = "Контрольна сума копії не збігається з оригіналом";
            return false;
        }
    }
    if (stepHook)
        stepHook(Step::TempWritten, it.rel);
    // The old copy becomes a version first (see Copier::Step): it is never overwritten unless
    // it is safe in «_Версії». A copy that already holds the new state (a run that ended
    // after its replace but before its manifest was saved) is no older version.
    QString version;
    const QFileInfo old(dst);
    if (keepVersions > 0 && !versionsRoot.isEmpty() && old.isFile() && !old.isSymLink()
        && !(old.size() == it.size
             && qAbs(old.lastModified().toMSecsSinceEpoch() - it.mtime)
                    <= Planner::kTimeToleranceMs)) {
        QString why;
        version = saveVersion(dst, QDir(versionsRoot).filePath(it.rel), &why);
        if (version.isEmpty()) {
            QFile::remove(tmp);
            *error = QString("Не вдалося зберегти попередню версію в «%1» (%2) - копію не "
                             "замінено, буде повторено наступного разу")
                         .arg(versionsFolderName(), why);
            return false;
        }
        if (stepHook)
            stepHook(Step::VersionSaved, it.rel);
    }
    if (!platform::replaceFile(tmp, dst, error)) {
        QFile::remove(tmp);
        // The old copy goes back in place; if it cannot, it stays a version and the file is
        // copied again by the next sync (the manifest still has the old state).
        if (!version.isEmpty() && !QFileInfo::exists(dst) && renameOnly(version, dst))
            version.clear();
        return false;
    }
    if (stepHook)
        stepHook(Step::Replaced, it.rel);
    if (!version.isEmpty()) {
        pruneVersions(QFileInfo(version).absolutePath(), keepVersions, version);
        if (versionSaved)
            *versionSaved = true;
    }
    // A temp of the old name scheme ("<file>.lstmp", 0.15 and older, or a run stopped before
    // the journal of written folders existed) was taken over by the next copy of its file;
    // it goes away with it now.
    const QString legacy = dst + ".lstmp";
    if (QFileInfo(legacy).isFile())
        QFile::remove(legacy);
    if (sha256)
        *sha256 = sha;
    return true;
}

// keep: Planner::caseKey of folders ("Label/dir") the computer still has as empty folders.
static void removeEmptyParents(QString dir, const QString &root, const QSet<QString> &keep = {})
{
    const QString stop = QDir::cleanPath(root);
    dir = QDir::cleanPath(dir);
    while (dir.length() > stop.length() && dir.startsWith(stop, Qt::CaseInsensitive)) {
        if (!keep.isEmpty() && keep.contains(Planner::caseKey(dir.mid(stop.length() + 1))))
            break;
        if (!QDir(dir).isEmpty(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System))
            break;
        if (!QDir().rmdir(dir))
            break;
        dir = QFileInfo(dir).absolutePath();
    }
}

// Gives a file of the copy and its folders the case of the new name ("Label/Docs/A.txt" ->
// "Label/docs/a.txt"); the subfolder of the category keeps its name. Failures are harmless:
// the file system finds the file by either name.
static void renameCase(const QDir &dest, const QString &from, const QString &to,
                       QSet<QString> *done)
{
    const QStringList a = from.split('/'), b = to.split('/');
    if (a.size() != b.size())
        return;
    QString path = b.first();
    for (int i = 1; i < a.size(); ++i) {
        const QString next = path + '/' + b[i];
        if (a[i] != b[i] && platform::sameFileName(a[i], b[i]) && !done->contains(next)) {
            done->insert(next);
            QDir().rename(dest.filePath(path + '/' + a[i]), dest.filePath(next));
        }
        path = next;
    }
}

CopyResult Copier::run(const Plan &plan, const QString &destRoot, const QString &trashRoot,
                       std::atomic_bool *cancel, std::atomic_bool *pause,
                       const ProgressFn &progress, const CopiedFn &onCopied)
{
    CopyResult res;
    QVector<PlanItem> items = plan.copyNew;
    items += plan.copyChanged;
    // One subfolder after another, so progress goes through each folder once.
    sortByTopFolder(items, [](const PlanItem &i) -> const QString & { return i.rel; });
    scratch().dirs.clear();   // folders made by an earlier run may be gone
    const qint64 total = plan.bytesToCopy();
    const int count = items.size();
    qint64 done = 0;
    const QDir dest(destRoot);
    if (!QDir().mkpath(destRoot)) {
        res.driveLost = true;
        return res;
    }
    // From now on folders are made below destRoot only: if it is gone, so is the drive.
    struct RootScope {
        QString &root;
        ~RootScope() { root.clear(); }
    } rootScope{scratch().root};
    rootScope.root = QDir::cleanPath(QFileInfo(destRoot).absoluteFilePath());
    QSet<QString> renamed;
    for (const auto &c : plan.caseRenamed)
        renameCase(dest, c.first, c.second, &renamed);

    for (int k = 0; k < count; ++k) {
        const PlanItem &it = items[k];
        if (cancel && *cancel) {
            res.cancelled = true;
            break;
        }
        if (!dest.exists()) {
            res.driveLost = true;
            break;
        }
        if (progress)
            progress(done, total, k, count, it.rel);
        const qint64 before = done;
        QString err;
        QByteArray sha;
        bool versioned = false;
        const bool ok = copyFile(it, dest.filePath(it.rel), cancel, pause,
                                 [&](qint64 n) {
                                     done += n;
                                     if (progress)
                                         progress(done, total, k, count, it.rel);
                                 },
                                 &err, &sha, &versioned);
        res.versionsSaved += versioned;
        if (ok) {
            ++res.copied;
            res.bytes += it.size;
            done = before + it.size;
            if (onCopiedHash)
                onCopiedHash(it, sha);
            if (onCopied)
                onCopied(it);
        } else if (cancel && *cancel) {
            res.cancelled = true;
            break;
        } else {
            done = before + it.size;
            if (!dest.exists()) {
                res.driveLost = true;
                break;
            }
            res.errors.append({it.rel, err});
        }
    }
    if (progress)
        progress(done, total, count, count, QString());   // copying is over

    // Empty folders the computer still has are never removed as emptied parents.
    QSet<QString> keepDirs;
    for (const QString &rel : plan.emptyDirs)
        keepDirs.insert(Planner::caseKey(rel));
    if (!res.cancelled && !res.driveLost) {
        QStringList removals = plan.remove;
        sortByTopFolder(removals, [](const QString &rel) -> const QString & { return rel; });
        for (int k = 0; k < removals.size(); ++k) {
            const QString &rel = removals[k];
            if (onRemove)
                onRemove(k, removals.size(), rel);
            if (isServiceFolder(rel))
                continue;   // «_Версії», «_Видалені»: never a file of the mirror (the planner
                            // never lists them; kept in the manifest if ever there)
            const QString src = dest.filePath(rel);
            if (!QFileInfo::exists(src)) {
                res.removed << rel;
                continue;
            }
            // Mirror mode: the copy keeps only the current state of the source.
            if (trashRoot.isEmpty()) {
                QFile::setPermissions(src, QFile::permissions(src) | QFile::WriteOwner);
                if (QFile::remove(src)) {
                    res.removed << rel;
                    removeEmptyParents(QFileInfo(src).absolutePath(), destRoot, keepDirs);
                } else {
                    res.errors.append({rel, "Не вдалося видалити застарілий файл з копії"});
                }
                continue;
            }
            const QString dst = QDir(trashRoot).filePath(rel);
            QDir().mkpath(QFileInfo(dst).absolutePath());
            if (QFile::rename(src, dst)) {
                res.removed << rel;
                removeEmptyParents(QFileInfo(src).absolutePath(), destRoot, keepDirs);
            } else {
                res.errors.append({rel, QString("Не вдалося перенести у «%1»")
                                            .arg(deletedFolderName())});
            }
        }
    }
    if (!res.cancelled && !res.driveLost && !(cancel && *cancel)) {
        for (const QString &rel : plan.makeDirs) {
            if (isServiceFolder(rel))
                continue;
            const QString path = dest.filePath(rel);
            if (makeFolder(rootScope.root, QDir::cleanPath(QFileInfo(path).absoluteFilePath()))
                && QFileInfo(path).isDir())
                res.madeDirs << rel;
            else if (!dest.exists())
                res.driveLost = true;
            else
                res.errors.append({rel, "Не вдалося створити порожню теку в копії"});
            if (res.driveLost)
                break;
        }
    }
    if (!res.cancelled && !res.driveLost && !(cancel && *cancel)) {
        // Deepest first, so a folder emptied by the removal of its subfolders goes too.
        QStringList gone = plan.removeDirs;
        std::sort(gone.begin(), gone.end(), [](const QString &a, const QString &b) {
            const auto da = a.count('/'), db = b.count('/');
            return da != db ? da > db : a < b;
        });
        for (const QString &rel : std::as_const(gone)) {
            if (isServiceFolder(rel) || keepDirs.contains(Planner::caseKey(rel)))
                continue;
            const QString path = dest.filePath(rel);
            const QFileInfo fi(path);
            if (!fi.exists() && !fi.isSymLink()) {
                res.removedDirs << rel;
                continue;
            }
            // Something put there since the plan stays, and so does the folder.
            if (!fi.isDir() || fi.isSymLink() || fi.isJunction() || Planner::holdsFiles(path))
                continue;
            // Empty folders inside it (made by hand: not recorded) go first, then it; each
            // with rmdir, which never removes a folder that holds anything.
            QStringList inner;
            bool linked = false;   // a link or junction inside: left alone
            QDirIterator it(path, QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System,
                            QDirIterator::Subdirectories);
            while (it.hasNext() && !linked) {
                const QFileInfo in = it.nextFileInfo();
                linked = in.isSymLink() || in.isJunction();
                inner << in.filePath();
            }
            if (linked)
                continue;
            std::sort(inner.begin(), inner.end(), [](const QString &a, const QString &b) {
                return a.size() > b.size();
            });
            for (const QString &d : std::as_const(inner))
                QDir().rmdir(d);
            if (QDir().rmdir(path)) {
                res.removedDirs << rel;
                removeEmptyParents(fi.absolutePath(), destRoot, keepDirs);
            }
        }
    }
    return res;
}
