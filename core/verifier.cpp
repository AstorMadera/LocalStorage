/*
 * LocalStorage - project folders backup to an external drive
 * File:    verifier.cpp
 * Author:  Astor
 * Created: 13.12.2026   Version: 1.0   Modified: 13.12.2026
 */
#include "verifier.h"
#include "copier.h"
#include "drivewatcher.h"
#include "folderguard.h"
#include "format.h"
#include "manifest.h"
#include "planner.h"

#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QSet>
#include <QThread>

#include <algorithm>

namespace Verifier {

namespace {

const char *const kNotCompared = "Не перевірено за вмістом: у списку файлів копії ще немає "
                                 "контрольної суми, а файл на комп'ютері змінився або його вже "
                                 "немає";
const char *const kNotSynced = "Не перевірено за вмістом: у списку файлів копії ще немає "
                               "контрольної суми, а тека не синхронізується з цього комп'ютера";
const char *const kSourceUnreadable = "Не перевірено за вмістом: не вдалося прочитати файл "
                                      "на комп'ютері";
const char *const kRecopyNote = "Не перевірено: файл позначено для повторного копіювання, його "
                                "замінить наступна синхронізація";
const char *const kExtra = "Зайвий файл: його немає в списку файлів копії";

bool sameTime(qint64 a, qint64 b)
{
    return qAbs(a - b) <= Planner::kTimeToleranceMs;
}

void waitWhilePaused(std::atomic_bool *pause, std::atomic_bool *cancel)
{
    while (pause && *pause && !(cancel && *cancel))
        QThread::msleep(100);
}

enum class Read { Ok, Failed, Cancelled };

// SHA-256 of a file read in chunks; onChunk gets the bytes of each chunk.
Read hashFile(const QString &path, QByteArray *sha, QString *error, std::atomic_bool *cancel,
              std::atomic_bool *pause, const std::function<void(qint64)> &onChunk)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        *error = f.errorString();
        return Read::Failed;
    }
    Sha256Pipe h;   // hashed beside the reading
    QByteArray buf(Copier::kChunk, Qt::Uninitialized);
    for (;;) {
        waitWhilePaused(pause, cancel);
        if (cancel && *cancel)
            return Read::Cancelled;
        const qint64 n = f.read(buf.data(), buf.size());
        if (n < 0) {
            *error = f.errorString();
            return Read::Failed;
        }
        if (n == 0)
            break;
        h.add(n == buf.size() ? buf : buf.left(n));
        if (onChunk)
            onChunk(n);
    }
    *sha = h.result();
    return Read::Ok;
}

// A file of the manifest to verify.
struct Item {
    QString rel;
    Manifest::Entry entry;
    QString source;   // the original on this computer, for a file without a checksum
    QString folder;   // subfolder of the category (topFolder), lower case: the order
};

// Subfolder (lower case) -> index in set.sources of the folder synced into it from this
// computer, for the subfolders that really are that folder's copy (FolderGuard: Ours).
QHash<QString, int> ownFolders(const BackupSet &set, const QString &driveRoot, const Manifest &m)
{
    QHash<QString, int> out;
    const QStringList labels = set.sourceLabels();
    const QVector<FolderGuard::Check> checks =
        FolderGuard::check(set, driveRoot, FolderGuard::copyInfo(m));
    for (int i = 0; i < set.sources.size() && i < checks.size(); ++i)
        if (checks[i].state == FolderGuard::State::Ours)
            out.insert(labels[i].toLower(), i);
    return out;
}

// The original on this computer of a file in subfolder source i ("Label/dir/a.txt").
QString originalOf(const BackupSet &set, int i, const QString &rel)
{
    return QDir::cleanPath(set.sources[i]) + rel.mid(topFolder(rel).size());
}

void addNote(RunResult &r, const QString &path, const QString &why)
{
    if (r.notes.size() < kMaxNotes)
        r.notes.append({path, why});
}

} // namespace

RunResult run(const BackupSet &set, const DriveInfo &drive, bool deep, const QStringList &only,
              std::atomic_bool *cancel, std::atomic_bool *pause, const ProgressFn &progress)
{
    RunResult r;
    r.kind = deep ? RunResult::VerifyFull : RunResult::VerifyQuick;
    r.setId = set.id;
    r.setName = set.name;
    r.started = QDateTime::currentDateTime();
    auto failed = [&r](const QString &why) {
        r.status = RunResult::Failed;
        r.message = why;
        r.finished = QDateTime::currentDateTime();
        return r;
    };
    if (!drive.isValid())
        return failed("Диск для копій не підключено.");

    // The folders to verify (subfolder names), or all of the manifest.
    const QStringList labels = set.sourceLabels();
    QStringList scope;
    for (const QString &src : only) {
        const int i = set.sources.indexOf(src);
        if (i >= 0 && !scope.contains(labels[i], Qt::CaseInsensitive))
            scope << labels[i];
    }
    if (!only.isEmpty()) {
        if (scope.isEmpty())
            return failed(only.size() == 1 ? "Цієї теки вже немає в категорії."
                                           : "Цих тек уже немає в категорії.");
        r.folders = scope;
        r.folder = scope.join(", ");
        r.setName = set.name + " / " + r.folder;
    }
    auto inScope = [&scope](const QString &rel) {
        return scope.isEmpty() || scope.contains(topFolder(rel), Qt::CaseInsensitive);
    };

    const QString manPath = marker::manifestPath(drive.root, set.id);
    Manifest m;
    QString err;
    if (!m.load(manPath, &err))
        return failed("Не вдалося прочитати список файлів копії на диску: " + err);
    const QString root = QDir(drive.root).filePath(set.folderOnDrive());
    const QHash<QString, int> own = ownFolders(set, drive.root, m);

    QVector<Item> items;
    qint64 total = 0;
    for (const QString &rel : m.keys()) {
        if (!inScope(rel))
            continue;
        Item it{rel, m.value(rel), {}, topFolder(rel).toLower()};
        if (deep && it.entry.size >= 0) {
            total += it.entry.size;
            const auto src = own.constFind(topFolder(rel).toLower());
            if (!it.entry.hasHash() && src != own.cend()) {
                // Only an original still as it was copied tells the copy's contents.
                it.source = originalOf(set, *src, rel);
                const QFileInfo si(it.source);
                if (si.isFile() && si.size() == it.entry.size
                    && sameTime(si.lastModified().toMSecsSinceEpoch(), it.entry.mtime))
                    total += it.entry.size;
                else
                    it.source.clear();
            }
        }
        items << it;
    }
    // One subfolder after another, so progress goes through each folder once.
    std::sort(items.begin(), items.end(), [](const Item &a, const Item &b) {
        return a.folder != b.folder ? a.folder < b.folder : a.rel < b.rel;
    });
    // Subfolders whose files are listed on the drive to find extra ones: those synced from
    // this computer, never kept copies, folders of other computers or copied by hand, nor
    // the service folders («_Видалені», «_Версії»: files the manifest never records).
    QStringList walk;
    for (const QString &label : labels)
        if (own.contains(label.toLower()) && inScope(label + '/') && !isServiceFolder(label))
            walk << label;

    QStringList work;
    for (int i = 0; i < items.size(); ++i)
        if (i == 0 || items[i].folder != items[i - 1].folder)
            work << topFolder(items[i].rel);
    for (const QString &label : std::as_const(walk))
        if (!work.contains(label, Qt::CaseInsensitive))
            work << label;

    QElapsedTimer tick;
    tick.start();
    QString lastFolder;
    qint64 done = 0;
    int index = 0;
    auto report = [&](const QString &folder, const QString &current, bool force) {
        if (!progress || (!force && tick.elapsed() < 120 && folder == lastFolder))
            return;
        Progress p;
        p.stage = Progress::Verify;
        p.folder = folder;
        p.files = index;
        p.filesTotal = items.size();
        p.done = done;
        p.total = total;
        p.current = current;
        progress(p);
        lastFolder = folder;
        tick.restart();
    };
    if (progress) {
        Progress p;
        p.stage = Progress::Verify;
        p.filesTotal = items.size();
        p.total = total;
        p.work = work;
        progress(p);
    }

    bool cancelled = false, lost = false;
    auto driveGone = [&drive]() { return !QFileInfo(drive.root).isDir(); };
    auto problem = [&r](const QString &rel, const QString &why, bool missing) {
        r.errors.append({rel, why});
        ++(missing ? r.missing : r.damaged);
    };
    // Checksums found for files without one: (size, mtime) as verified, and the checksum.
    QHash<QString, Manifest::Entry> found;

    for (index = 0; index < items.size(); ++index) {
        waitWhilePaused(pause, cancel);
        if (cancel && *cancel) {
            cancelled = true;
            break;
        }
        const Item &it = items[index];
        const Manifest::Entry &e = it.entry;
        report(topFolder(it.rel), it.rel, false);
        ++r.checked;
        if (e.size < 0) {
            ++r.unverifiable;
            addNote(r, it.rel, kRecopyNote);
            continue;
        }
        const qint64 planned = done + (deep ? e.size + (it.source.isEmpty() ? 0 : e.size) : 0);
        const QString path = root + '/' + it.rel;
        const QFileInfo fi(path);
        if (!fi.isFile()) {
            if (driveGone()) {
                lost = true;
                break;
            }
            problem(it.rel, kMissing, true);
            done = planned;
            continue;
        }
        r.bytes += e.size;
        if (fi.size() != e.size) {
            problem(it.rel, kWrongSize, false);
            done = planned;
            continue;
        }
        if (!sameTime(fi.lastModified().toMSecsSinceEpoch(), e.mtime)) {
            problem(it.rel, kWrongTime, false);
            done = planned;
            continue;
        }
        if (!deep)
            continue;

        auto onChunk = [&](qint64 n) {
            done += n;
            report(topFolder(it.rel), it.rel, false);
        };
        QByteArray sha;
        const Read rd = hashFile(path, &sha, &err, cancel, pause, onChunk);
        if (rd == Read::Cancelled) {
            cancelled = true;
            break;
        }
        if (rd == Read::Failed) {
            if (driveGone()) {
                lost = true;
                break;
            }
            problem(it.rel, kUnreadable + err, false);
            done = planned;
            continue;
        }
        if (e.hasHash()) {
            if (sha != e.hash())
                problem(it.rel, kWrongHash, false);
            done = planned;
            continue;
        }
        if (it.source.isEmpty()) {
            ++r.unverifiable;
            addNote(r, it.rel, own.contains(it.folder) ? kNotCompared : kNotSynced);
            done = planned;
            continue;
        }
        // No checksum yet: the original, unchanged since it was copied, tells the contents.
        QByteArray srcSha;
        const Read rs = hashFile(it.source, &srcSha, &err, cancel, pause, onChunk);
        done = planned;
        if (rs == Read::Cancelled) {
            cancelled = true;
            break;
        }
        const QFileInfo si(it.source);
        if (rs == Read::Failed) {
            ++r.unverifiable;
            addNote(r, it.rel, kSourceUnreadable);
        } else if (!si.isFile() || si.size() != e.size
                   || !sameTime(si.lastModified().toMSecsSinceEpoch(), e.mtime)) {
            ++r.unverifiable;   // changed while it was read
            addNote(r, it.rel, kNotCompared);
        } else if (srcSha != sha) {
            problem(it.rel, kWrongHash, false);
        } else {
            Manifest::Entry k = e;
            k.setHash(sha);
            found.insert(it.rel, k);
        }
    }
    index = qMin(index, int(items.size()));

    // Files on the drive the manifest does not know.
    if (!cancelled && !lost && !walk.isEmpty()) {
        QSet<QString> known;
        known.reserve(m.size());
        for (const QString &rel : m.keys())
            known.insert(rel.toLower());
        const QDir base(root);
        for (const QString &label : std::as_const(walk)) {
            report(label, QDir::toNativeSeparators(base.filePath(label)), true);
            QDirIterator dit(base.filePath(label),
                             QDir::Files | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot,
                             QDirIterator::Subdirectories);
            while (dit.hasNext()) {
                const QFileInfo fi = dit.nextFileInfo();
                waitWhilePaused(pause, cancel);
                if (cancel && *cancel) {
                    cancelled = true;
                    break;
                }
                if (fi.isSymbolicLink() || fi.isJunction()
                    || fi.fileName().endsWith(".lstmp", Qt::CaseInsensitive))
                    continue;
                const QString rel = base.relativeFilePath(fi.filePath());
                if (known.contains(rel.toLower()))
                    continue;
                ++r.extra;
                addNote(r, rel, kExtra);
                report(label, rel, false);
            }
            if (cancelled)
                break;
        }
        lost = !cancelled && driveGone();
    }

    // The checksums found go into the manifest: read again, only for files still recorded as
    // they were verified, and only when the run ended and the drive is there.
    int stored = 0;
    if (!cancelled && !lost && !found.isEmpty()) {
        if (progress) {
            Progress p;
            p.stage = Progress::Finish;
            p.current = QDir::toNativeSeparators(manPath);
            progress(p);
        }
        Manifest now;
        if (!driveGone() && now.load(manPath, &err)) {
            for (auto f = found.cbegin(); f != found.cend(); ++f) {
                if (!now.contains(f.key()))
                    continue;
                const Manifest::Entry cur = now.value(f.key());
                if (cur.size == f->size && cur.mtime == f->mtime && !cur.hasHash()) {
                    now.setHash(f.key(), f->hash());
                    ++stored;
                }
            }
            if (stored && !now.save(manPath, &err)) {
                r.errors.append({"", "Не вдалося зберегти список файлів копії на диску: " + err});
                stored = 0;
            }
        } else if (driveGone()) {
            lost = true;
        } else {
            r.errors.append({"", "Не вдалося прочитати список файлів копії на диску: " + err});
        }
    }
    if (r.notes.size() >= kMaxNotes && r.unverifiable + r.extra > r.notes.size())
        r.notes.append({"", QString("Показано перші %1 приміток із %2.")
                                .arg(kMaxNotes)
                                .arg(r.unverifiable + r.extra)});

    r.finished = QDateTime::currentDateTime();
    if (lost) {
        r.status = RunResult::Failed;
        r.message = "Диск від'єднано під час перевірки. Копію і список її файлів не змінено.";
        return r;
    }
    if (cancelled) {
        r.status = RunResult::Cancelled;
        r.message = QString("Перевірку скасовано (перевірено %1 з %2). Список файлів копії не змінено.")
                        .arg(index)
                        .arg(fmt::files(items.size()));
        return r;
    }
    QStringList parts;
    if (r.damaged || r.missing) {
        QStringList bad;
        if (r.damaged)
            bad << QString("пошкоджено %1").arg(fmt::files(r.damaged));
        if (r.missing)
            bad << QString("немає на диску %1").arg(fmt::files(r.missing));
        parts << QString("Перевірено %1: %2.").arg(fmt::files(r.checked), bad.join(", "));
    } else if (r.checked == 0) {
        parts << "У копії ще немає файлів - перевіряти нічого.";
    } else {
        parts << QString("Перевірено %1 (%2)%3: пошкоджень не знайдено.")
                     .arg(fmt::files(r.checked), fmt::size(r.bytes),
                          deep ? " за вмістом" : " за розміром і часом");
    }
    if (r.unverifiable)
        parts << QString("Не перевірено за вмістом: %1.").arg(fmt::files(r.unverifiable));
    if (r.extra)
        parts << QString("Зайвих файлів на диску (немає в списку файлів копії): %1.").arg(r.extra);
    if (stored)
        parts << QString("Контрольні суми збережено в списку файлів копії для %1.").arg(fmt::files(stored));
    r.message = parts.join(' ');
    r.status = r.errors.isEmpty() ? RunResult::Ok : RunResult::Partial;
    return r;
}

QStringList problemFiles(const RunResult &r)
{
    QStringList out;
    if (!r.verification())
        return out;
    for (const auto &e : r.errors)
        if (!e.first.isEmpty() && !out.contains(e.first))
            out << e.first;
    return out;
}

RepairResult repair(const BackupSet &set, const DriveInfo &drive, const QStringList &files)
{
    RepairResult res;
    if (!drive.isValid()) {
        res.error = "Диск для копій не підключено.";
        return res;
    }
    const QString manPath = marker::manifestPath(drive.root, set.id);
    Manifest m;
    QString err;
    if (!m.load(manPath, &err)) {
        res.error = "Не вдалося прочитати список файлів копії на диску: " + err;
        return res;
    }
    const QString root = QDir(drive.root).filePath(set.folderOnDrive());
    const QHash<QString, int> own = ownFolders(set, drive.root, m);
    for (const QString &rel : files) {
        if (!m.contains(rel))
            continue;   // gone from the record meanwhile (synced, moved)
        const QString label = topFolder(rel);
        const auto src = own.constFind(label.toLower());
        if (src == own.cend()) {
            res.kept.append({rel, "Тека не синхронізується з цього комп'ютера - запис лишено "
                                  "як є, копію не змінено"});
            continue;
        }
        const QFileInfo si(originalOf(set, *src, rel));
        if (!si.isFile()) {
            res.kept.append({rel, "Файла вже немає на комп'ютері - пошкоджена копія може бути "
                                  "єдиною, тож її лишено як є"});
            continue;
        }
        // Without an entry the planner takes over a file of the same size and time as the
        // original: such a file (damaged contents) is marked to be copied again instead.
        const QFileInfo di(root + '/' + rel);
        if (di.isFile() && di.size() == si.size()
            && sameTime(di.lastModified().toMSecsSinceEpoch(),
                        si.lastModified().toMSecsSinceEpoch())) {
            Manifest::Entry e = m.value(rel);
            e.size = Manifest::kRecopy;
            e.clearHash();
            m.set(rel, e);
            ++res.marked;
        } else {
            m.remove(rel);
            ++res.removed;
        }
        if (!res.sources.contains(set.sources[*src]))
            res.sources << set.sources[*src];
    }
    if (res.removed + res.marked > 0 && !m.save(manPath, &err)) {
        res.error = "Не вдалося зберегти список файлів копії на диску: " + err;
        res.removed = res.marked = 0;
        res.sources.clear();
    }
    return res;
}

qint64 bytesInCopy(const QString &driveRoot, const QString &setId, const QStringList &folders,
                   int *files)
{
    Manifest m;
    qint64 bytes = 0;
    int n = 0;
    if (m.load(marker::manifestPath(driveRoot, setId)))
        for (const QString &rel : m.keys()) {
            if (!folders.isEmpty() && !folders.contains(topFolder(rel), Qt::CaseInsensitive))
                continue;
            const qint64 size = m.value(rel).size;
            bytes += qMax<qint64>(size, 0);
            ++n;
        }
    if (files)
        *files = n;
    return bytes;
}

} // namespace Verifier
