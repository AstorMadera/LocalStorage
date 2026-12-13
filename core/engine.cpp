/*
 * LocalStorage - project folders backup to an external drive
 * File:    engine.cpp
 * Author:  Astor
 * Created: 04.12.2026   Version: 1.1   Modified: 04.12.2026
 */
#include "engine.h"
#include "copier.h"
#include "drivewatcher.h"
#include "folderguard.h"
#include "format.h"
#include "manifest.h"
#include "platform.h"
#include "planner.h"
#include "safetyguard.h"
#include "scanner.h"
#include "verifier.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QJsonDocument>
#include <QSaveFile>
#include <QStorageInfo>

#include <algorithm>

// topFolder(rel) without splitting the whole path.
static QStringView topOf(const QString &rel)
{
    const qsizetype k = rel.indexOf(u'/');
    return k < 0 ? QStringView(rel) : QStringView(rel).first(k);
}

// The folder of rel: rel.section('/', 0, -2) without splitting the whole path.
static QStringView folderOf(const QString &rel)
{
    const qsizetype k = rel.lastIndexOf(u'/');
    return k < 0 ? QStringView() : QStringView(rel).first(k);
}

// The error of a Manifest::load that failed, as a sentence: damaged, or not readable and why.
static QString manifestError(const QString &err)
{
    if (err.startsWith(QLatin1String("Список файлів копії")))
        return err;
    QString why = err.trimmed();
    while (why.endsWith('.'))
        why.chop(1);
    return "Не вдалося прочитати список файлів копії на диску: " + why;
}

Engine::Engine(QObject *parent) : QObject(parent)
{
    // Runs in the engine thread: queued to the controller.
    m_throttle.setWaitingCallback([this](bool waiting) { emit checkWaiting(m_checkSet, waiting); });
}

QString Engine::destRoot(const BackupSet &set, const DriveInfo &drive)
{
    return QDir(drive.root).filePath(set.targetDir.isEmpty() ? set.name : set.targetDir);
}

Plan Engine::buildPlan(const BackupSet &set, const DriveInfo &drive, const QStringList &only)
{
    Plan p;
    if (!drive.isValid()) {
        p.error = "Диск для копій не підключено.";
        return p;
    }
    if (set.sources.isEmpty()) {
        p.error = "У категорії немає жодної теки. Додайте теки з комп'ютера.";
        return p;
    }
    Manifest m;
    QString err;
    bool cancelled = false;
    {
        Throttle::NormalIo normal(m_throttle);
        if (!m.load(marker::manifestPath(drive.root, set.id), &err, &cancelFlag, &cancelled)) {
            p.error = cancelled ? cancelledError() : manifestError(err);
            return p;
        }
    }
    if (cancelFlag) {
        p.error = cancelledError();
        return p;
    }
    return planWith(set, drive, only, m, FolderGuard::copyInfo(m),
                    marker::sharing(drive.root, set), &cancelled);
}

void Engine::requestStop()
{
    pauseFlag = false;
    cancelFlag = true;
    m_throttle.hurry();
}

void Engine::armJob()
{
    cancelFlag = false;
    m_armed = true;
    m_throttle.clearPendingMode();   // a mode set from now on is for this job
}

void Engine::startJob()
{
    if (!m_armed.exchange(false))
        cancelFlag = false;
}

Plan Engine::planWith(const BackupSet &set, const DriveInfo &drive, const QStringList &only,
                      const Manifest &m, const FolderGuard::CopyInfo &info,
                      const QVector<marker::DriveCategory> &sharing, bool *cancelled,
                      bool exact)
{
    auto stopped = [&]() {
        if (cancelled)
            *cancelled = true;
        Plan c;
        c.error = cancelledError();
        return c;
    };
    Plan p;
    // A missing source (unplugged drive, renamed folder) must not look like "everything
    // deleted": it is skipped and its copy is left as it is. A source whose subfolder on the
    // drive came from somewhere else (another computer, another folder, copied by hand) is
    // skipped too: folders are told apart by origin, not by name.
    BackupSet present = set;
    present.sources.clear();
    QList<int> presentIdx;        // index in set.sources of each of present.sources
    QList<bool> presentAdopted;   // ... and whether it is taken over now (Plan::adopting)
    QStringList missing, keepPrefixes;
    const QStringList labels = set.sourceLabels();
    QList<int> picked;
    for (const QString &src : only)
        if (set.sources.contains(src) && !picked.contains(set.sources.indexOf(src)))
            picked << set.sources.indexOf(src);
    if (!only.isEmpty() && picked.isEmpty()) {
        p.error = only.size() == 1 ? "Цієї теки вже немає в категорії."
                                   : "Цих тек уже немає в категорії.";
        return p;
    }
    for (int i = 0; i < set.sources.size(); ++i) {
        if (!picked.isEmpty() && !picked.contains(i)) {
            keepPrefixes << labels[i];   // not part of this run: its copy stays as it is
        } else if (!QFileInfo(set.sources[i]).isDir()) {
            missing << set.sources[i];
            keepPrefixes << labels[i];
        } else if (const FolderGuard::Check c =
                       FolderGuard::checkOne(set, i, drive.root, info, sharing);
                   c.blocks()) {
            p.conflicts << FolderGuard::message(set, i, c);
            keepPrefixes << labels[i];
        } else {
            present.sources << set.sources[i];
            presentIdx << i;
            presentAdopted << (c.state == FolderGuard::State::Adopted);
            p.origins.append({labels[i], set.sources[i]});
            if (c.state == FolderGuard::State::Adopted)
                ++p.adopting;
        }
    }
    auto noneLeft = [&]() {
        if (!p.conflicts.isEmpty())
            p.error = p.conflicts.join("\n");
        else if (missing.size() == 1)
            p.error = QString("Теку не знайдено: %1. Можливо, диск з нею не підключено.")
                          .arg(QDir::toNativeSeparators(missing.first()));
        else
            p.error = "Не знайдено жодної теки категорії. Можливо, диски з ними не підключено.";
        return p;
    };
    if (present.sources.isEmpty())
        return noneLeft();
    keepPrefixes << set.keptFolders;
    // «_Версії» and «_Видалені» hold no file of the mirror: never removed (a manifest entry
    // under one exists only if a folder of an old version was synced into it).
    keepPrefixes << serviceFolders();
    QStringList scanErrors, unreadable, allDirs, emptyDirs;
    const QStringList presentLabels = present.sourceLabels();
    QElapsedTimer tick;
    QVector<FileEntry> files = Scanner::scan(
        present, &cancelFlag, &scanErrors, &unreadable,
        [&](int source, int listed, const QString &dir) {
            // Once per directory and every 256 entries of a big one, never while a folder is
            // open for listing: a check in the background yields here (it may wait).
            m_throttle.pace(&cancelFlag);
            if (tick.isValid() && tick.elapsed() < 150)
                return;
            tick.start();
            Progress pr;
            pr.stage = Progress::Scan;
            pr.folder = presentLabels.value(source);
            pr.files = listed;
            pr.current = QDir::toNativeSeparators(dir);
            emit progress(set.id, pr);
        },
        &allDirs, &emptyDirs, exact ? Scanner::Mode::Exact : Scanner::Mode::Fast);
    keepPrefixes << unreadable;
    if (cancelFlag)
        return stopped();
    // A folder gone while it was scanned (its drive unplugged, the network lost) is missing,
    // never empty: what the scan took from it is dropped and its copy stays as it is.
    {
        QStringList lost;
        for (int k = present.sources.size() - 1; k >= 0; --k) {
            if (QFileInfo(present.sources[k]).isDir())
                continue;
            const int i = presentIdx[k];
            lost << labels[i];
            missing.prepend(set.sources[i]);
            keepPrefixes << labels[i];
            p.adopting -= presentAdopted[k];
            present.sources.removeAt(k);
            presentIdx.removeAt(k);
            presentAdopted.removeAt(k);
            p.origins.removeAt(k);   // appended with present.sources, in the same order
        }
        if (!lost.isEmpty()) {
            auto inLost = [&lost](const QString &rel) {
                for (const QString &l : std::as_const(lost))
                    if (rel.startsWith(l + '/', Qt::CaseInsensitive))
                        return true;
                return false;
            };
            files.removeIf([&](const FileEntry &e) { return inLost(e.rel); });
            allDirs.removeIf(inLost);
            emptyDirs.removeIf(inLost);
            if (present.sources.isEmpty())
                return noneLeft();
        }
    }
    {
        Progress pr;
        pr.stage = Progress::Compare;
        pr.files = files.size();
        emit progress(set.id, pr);
    }
    // Files of the copy that belong to the folders scanned in this run.
    int scannedInCopy = 0;
    {
        const QStringList scanned = present.sourceLabels();
        for (const QString &rel : m.keys())
            if (scanned.contains(topOf(rel), Qt::CaseInsensitive))
                ++scannedInCopy;
    }
    if (files.isEmpty() && scannedInCopy > 0) {
        p.error = QString("Теки джерела порожні, а копія містить %1. Синхронізацію зупинено, "
                          "щоб не стерти всю копію.").arg(fmt::files(m.size()));
        return p;
    }
    const QStringList conflicts = p.conflicts;
    const auto origins = p.origins;
    const int adopting = p.adopting;
    // A file of the copy is looked up on the drive for each file: a check in the background
    // yields here too (it may wait), and a stop ends the plan unfinished.
    bool planStopped = false;
    // Inside a listing of a folder of the copy only a stop is checked: a wait there would keep
    // the backup drive in use (it could not be ejected) for as long as the computer is busy.
    p = Planner::build(files, m, destRoot(set, drive), drive.fsType,
                       [this]() { return m_throttle.pace(&cancelFlag); }, &planStopped,
                       [this]() { return !cancelFlag; });
    if (planStopped)
        return stopped();
    p.adopting = adopting;
    if (!picked.isEmpty()) {
        std::sort(picked.begin(), picked.end());
        for (int i : std::as_const(picked)) {
            p.onlySources << set.sources[i];
            p.onlyFolders << labels[i];
        }
        p.manifestCount = scannedInCopy;   // the safety threshold is about these folders
    }
    p.scanErrors = scanErrors;
    p.missingSources = missing;
    p.conflicts = conflicts;
    p.origins = origins;
    p.keepVersions = set.keepVersions;
    // Files under missing, unreadable and kept folders stay in the copy.
    auto kept = [&keepPrefixes](const QString &rel) {
        for (const QString &prefix : std::as_const(keepPrefixes))
            if (rel.startsWith(prefix + '/', Qt::CaseInsensitive))
                return true;
        return false;
    };
    QStringList remove;
    for (const QString &rel : std::as_const(p.remove)) {
        if (kept(rel))
            ++p.keptInCopy;
        else
            remove << rel;
    }
    p.remove = remove;
    // Empty folders: the same folders are left alone (the folder itself too: an unreadable
    // one is a prefix).
    Planner::planDirs(p, emptyDirs, allDirs, m, destRoot(set, drive));
    QStringList removeDirs;
    for (const QString &rel : std::as_const(p.removeDirs))
        if (!kept(rel) && !keepPrefixes.contains(rel, Qt::CaseInsensitive))
            removeDirs << rel;
    p.removeDirs = removeDirs;
    return p;
}

Engine::FolderCount Engine::countIn(const Plan &p, const QString &label)
{
    FolderCount c;
    auto in = [&label](const QString &rel) {
        return topFolder(rel).compare(label, Qt::CaseInsensitive) == 0;
    };
    for (const PlanItem &it : p.copyNew)
        if (in(it.rel)) {
            ++c.files;
            c.bytes += it.size;
        }
    for (const PlanItem &it : p.copyChanged)
        if (in(it.rel)) {
            ++c.files;
            c.bytes += it.size;
        }
    for (const QString &rel : p.remove)
        c.removed += in(rel);
    for (const QString &rel : p.makeDirs)
        c.dirs += in(rel);
    for (const QString &rel : p.removeDirs)
        c.dirs += in(rel);
    return c;
}

int Engine::orphans(const Plan &p, const BackupSet &set)
{
    QSet<QString> known;
    for (const QString &f : serviceFolders())
        known.insert(f.toLower());
    for (const QString &l : set.sourceLabels())
        known.insert(l.toLower());
    for (const QString &k : set.keptFolders)
        known.insert(k.toLower());
    int n = 0;
    for (const QString &rel : p.remove)
        n += !known.contains(topFolder(rel).toLower());
    return n;
}

void Engine::checkFolders(const BackupSet &set, const DriveInfo &drive, const QStringList &sources,
                          Throttle::Mode mode)
{
    startJob();
    m_checkSet = set.id;
    Throttle::Scope scope(m_throttle, mode);
    if (cancelFlag)
        m_throttle.hurry();   // stopped before it began: begin() cleared the hurry
    auto finish = [&](bool cancelled, int orphans, const QString &error) {
        emit checkFinished(set.id, cancelled, orphans, error);
    };
    if (!drive.isValid()) {
        finish(false, -1, "Диск для копій не підключено.");
        return;
    }
    const QStringList labels = set.sourceLabels();
    QHash<QString, Manifest> parts;
    FolderGuard::CopyInfo info;
    QVector<marker::DriveCategory> sharing;
    int orphanFiles = 0;
    {
        // Reading the manifest from the drive and splitting it is one long stretch that
        // reports nothing: at normal priority (in background mode it may take minutes on a
        // busy computer), stopped between its steps and inside them.
        Throttle::NormalIo normal(m_throttle);
        Manifest m;
        QString err;
        bool cancelled = false;
        if (!m.load(marker::manifestPath(drive.root, set.id), &err, &cancelFlag, &cancelled)) {
            if (cancelled)
                finish(true, -1, {});   // no result, no error
            else
                finish(false, -1, manifestError(err));
            return;
        }
        if (cancelFlag) {
            finish(true, -1, {});
            return;
        }
        info = FolderGuard::copyInfo(m);
        // The descriptions of the other categories on the drive, read once for every folder
        // of this check (a check writes nothing; a sync reads them anew when it plans).
        sharing = marker::sharing(drive.root, set);
        // Files of the copy that no folder of the category or kept copy holds any more.
        QSet<QString> known;
        for (const QString &l : labels)
            known.insert(l.toLower());
        for (const QString &k : set.keptFolders)
            known.insert(k.toLower());
        for (const QString &f : serviceFolders())
            known.insert(f.toLower());
        // The copy split by subfolder, once: each folder is planned against its own part, so
        // checking it costs its own files, not the whole copy again.
        int n = 0;
        for (const QString &rel : m.keys()) {
            if ((++n & 4095) == 0 && cancelFlag) {
                finish(true, -1, {});
                return;
            }
            const QString top = topFolder(rel).toLower();
            if (!known.contains(top))
                ++orphanFiles;
            else
                parts[top].set(rel, m.value(rel));
        }
        for (const QString &rel : std::as_const(m.dirs))
            if (known.contains(topFolder(rel).toLower()))
                parts[topFolder(rel).toLower()].dirs.insert(rel);
        if (cancelFlag) {
            finish(true, -1, {});
            return;
        }
    }   // m goes: the parts hold what is needed
    for (const QString &src : sources) {
        if (!m_throttle.pace(&cancelFlag)) {
            finish(true, orphanFiles, {});
            return;
        }
        const int i = set.sources.indexOf(src);
        if (i < 0)
            continue;   // gone from the category
        bool cancelled = false;
        // Sizes and times from the folders' listings (Scanner::Mode::Fast): a check copies
        // nothing, and a sync scans again exactly before it does (buildPlan).
        const Plan p = planWith(set, drive, {src}, parts.value(labels[i].toLower()), info,
                                sharing, &cancelled, false);
        if (cancelled) {
            // A scan or a plan stopped half-way is no result (a plan finished just before is
            // kept).
            finish(true, orphanFiles, {});
            return;
        }
        if (!p.valid()) {
            emit folderChecked(set.id, src, 0, 0, 0, p.error, 0);
        } else {
            const FolderCount c = countIn(p, labels[i]);
            emit folderChecked(set.id, src, c.files, c.bytes, c.removed, QString(), c.dirs);
        }
        if (cancelFlag) {
            finish(true, orphanFiles, {});
            return;
        }
    }
    finish(false, orphanFiles, {});
}

static qint64 freeBytes(const DriveInfo &drive)
{
    VolumeInfo vi;
    return platform::volumeInfo(drive.root, &vi) ? vi.bytesFree : drive.bytesFree;
}

void Engine::prepare(const BackupSet &set, const DriveInfo &drive, const QStringList &only)
{
    startJob();
    const Plan p = buildPlan(set, drive, only);
    emit prepared(set.id, p, SafetyGuard::check(p, freeBytes(drive)));
}

void Engine::runAuto(const BackupSet &set, const DriveInfo &drive, const QStringList &only)
{
    startJob();
    const Plan p = buildPlan(set, drive, only);
    // Stopped while it planned: cancelled, as a stop while it copies - no failure.
    const bool cancelled = p.error == cancelledError();
    const Verdict v = cancelled ? Verdict() : SafetyGuard::check(p, freeBytes(drive));
    if (cancelled || !v.ok || v.needConfirm) {
        RunResult r;
        r.setId = set.id;
        r.setName = set.name;
        r.automatic = true;
        r.started = r.finished = QDateTime::currentDateTime();
        if (cancelled) {
            r.status = RunResult::Cancelled;
            r.message = "Синхронізацію скасовано.";
        } else {
            r.status = v.ok ? RunResult::Stopped : RunResult::Failed;
            r.message = v.reasons.join(' ');
            if (v.ok)
                r.message = "Автоматичне копіювання зупинено, потрібне ваше рішення. " + r.message;
        }
        emit finished(r);
        return;
    }
    m_armed = true;   // the same job: a stop asked while it planned still counts
    execute(set, drive, p, true);
}

// Folders of the copy ("Label/dir") a run writes into, kept on the drive while it runs. A run
// that never ended (power loss, crash, drive unplugged) may leave "<file>.lstmp" in them; the
// next run that syncs the subfolder removes those. No walk over the whole copy is needed.
static QString writingPath(const QString &driveRoot, const QString &setId)
{
    return QDir(QFileInfo(marker::manifestPath(driveRoot, setId)).absolutePath())
        .filePath(setId + ".writing");
}

static QStringList readLines(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return {};
    return QString::fromUtf8(f.readAll()).split('\n', Qt::SkipEmptyParts);
}

static void writeLines(const QString &path, QStringList lines)
{
    if (lines.isEmpty()) {
        QFile::remove(path);
        return;
    }
    lines.sort();
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile f(path);
    if (f.open(QIODevice::WriteOnly)) {
        f.write(lines.join('\n').toUtf8());
        f.commit();
    }
}

// A folder inside the category folder, as the journal on the drive should hold.
static bool safeDir(const QString &dir)
{
    return !dir.isEmpty() && !dir.startsWith('/') && !dir.contains('\\') && !dir.contains(':')
           && !dir.split('/').contains("..");
}

// Removes "*.lstmp" in one folder, not below it. Failures are ignored.
static void removeTemps(const QString &dir)
{
    const QDir d(dir);
    for (const QString &name : d.entryList({"*.lstmp"}, QDir::Files | QDir::Hidden | QDir::System))
        QFile::remove(d.filePath(name));
}

void Engine::execute(const BackupSet &set, const DriveInfo &drive, const Plan &plan,
                     bool automatic)
{
    startJob();
    pauseFlag = false;
    RunResult r;
    r.setId = set.id;
    r.setName = set.name;
    if (!plan.onlyFolders.isEmpty()) {
        r.folders = plan.onlyFolders;
        r.folder = plan.onlyFolders.join(", ");
        r.setName = set.name + " / " + r.folder;
    }
    r.automatic = automatic;
    r.started = QDateTime::currentDateTime();
    r.unchanged = plan.unchanged.size();
    for (const auto &o : plan.origins)
        r.synced << o.first;

    const QString root = destRoot(set, drive);
    const QString manPath = marker::manifestPath(drive.root, set.id);
    Manifest m;
    {
        // Read before anything is written. Not there yet (the first sync) is an empty list;
        // there but unreadable or damaged ends the run: saved later, an empty list would take
        // the place of the records of the whole copy (checksums and origins of every folder).
        QString err;
        if (!m.load(manPath, &err)) {
            r.status = RunResult::Failed;
            r.message = manifestError(err) + ". Синхронізацію зупинено, у копії нічого не змінено.";
            r.finished = QDateTime::currentDateTime();
            emit finished(r);
            return;
        }
    }
    if (!QDir().mkpath(root)) {
        r.status = RunResult::Failed;
        r.message = "Немає доступу до диска для копій.";
        r.finished = QDateTime::currentDateTime();
        emit finished(r);
        return;
    }
    const QString trash = set.keepDeleted
                              ? QDir(root).filePath(deletedFolderName() + '/'
                                                    + r.started.toString("yyyy-MM-dd HH-mm-ss"))
                              : QString();
    // As read: a run that changes nothing in it does not write it again (a full rewrite of a
    // big copy's manifest takes seconds).
    const Manifest loaded = m;
    m.setId = set.id;
    m.setName = set.name;
    for (const PlanItem &u : plan.unchanged) {
        // Not copied: the copy is what it was, so a checksum of it stays valid. A file taken
        // over (no entry yet) has none.
        Manifest::Entry e = m.value(u.rel);
        if (!m.contains(u.rel) || e.size != u.size)
            e.clearHash();
        e.size = u.size;
        e.mtime = u.mtime;
        m.set(u.rel, e);
    }

    // Subfolders with something to do, per stage: shown as waiting until their turn.
    // In the order met, one per name in any case. A name met already as written (the files of
    // a folder come together) is not looked for again.
    auto foldersOf = [](const QStringList &rels) {
        QStringList out;
        QSet<QString> met;
        QStringView last;
        for (const QString &rel : rels) {
            const QStringView top = topOf(rel);
            if (!last.isNull() && top == last)
                continue;
            last = top.isNull() ? QStringView(u"") : top;
            const QString name = top.toString();
            if (met.contains(name))
                continue;
            met.insert(name);
            if (!out.contains(name, Qt::CaseInsensitive))
                out << name;
        }
        return out;
    };
    QStringList copyRels;
    for (const PlanItem &it : plan.copyNew)
        copyRels << it.rel;
    for (const PlanItem &it : plan.copyChanged)
        copyRels << it.rel;

    // Temp files of an earlier run that never ended, in the subfolders synced now. The folders
    // this run writes into are noted on the drive until it ends, for the same reason.
    const QString journal = writingPath(drive.root, set.id);
    QStringList synced;
    for (const auto &o : plan.origins)
        synced << o.first;
    const QStringList labels = set.sourceLabels();
    const QStringList before = readLines(journal);
    QStringList others;   // subfolders not synced now: left for a run that syncs them
    for (const QString &dir : before) {
        if (!safeDir(dir))
            continue;
        if (synced.contains(topFolder(dir), Qt::CaseInsensitive))
            removeTemps(QDir(root).filePath(dir));
        else if (labels.contains(topFolder(dir), Qt::CaseInsensitive))
            others << dir;
    }
    {
        QSet<QString> dirs(others.cbegin(), others.cend());
        QStringView last;
        for (const QString &rel : std::as_const(copyRels)) {
            const QStringView dir = folderOf(rel);
            if (!last.isNull() && dir == last)
                continue;   // the files of a folder come together
            last = dir.isNull() ? QStringView(u"") : dir;
            dirs.insert(dir.toString());
        }
        if (!before.isEmpty() || !dirs.isEmpty())
            writeLines(journal, QStringList(dirs.cbegin(), dirs.cend()));
    }
    {
        Progress pr;
        pr.stage = Progress::Copy;
        pr.total = plan.bytesToCopy();
        pr.filesTotal = copyRels.size();
        pr.work = foldersOf(copyRels);
        emit progress(set.id, pr);
    }

    Copier copier;
    copier.verify = set.verify;
    if (set.keepVersions > 0) {
        copier.keepVersions = set.keepVersions;
        copier.versionsRoot = QDir(root).filePath(versionsFolderName());
    }
    QElapsedTimer tick;
    tick.start();
    bool removing = false;
    copier.onRemove = [&](int k, int count, const QString &rel) {
        if (removing && tick.elapsed() < 120)
            return;
        Progress pr;
        pr.stage = Progress::Remove;
        pr.folder = topFolder(rel);
        pr.files = k;
        pr.filesTotal = count;
        pr.current = rel;
        if (!removing)
            pr.work = foldersOf(plan.remove);
        removing = true;
        emit progress(set.id, pr);
        tick.restart();
    };
    // Files copied are recorded on the drive now and then while the run goes on, so a run
    // that dies keeps most of their checksums (the files themselves are taken over by the
    // next run anyway). By time, not by count: the manifest is rewritten whole each time.
    QElapsedTimer sinceSave;
    sinceSave.start();
    bool savedMidway = false;
    QString lastFolder;
    copier.onCopiedHash = [&](const PlanItem &it, const QByteArray &sha) {
        Manifest::Entry e{it.size, it.mtime, {}};
        e.setHash(sha);
        m.set(it.rel, e);
        if (sinceSave.elapsed() >= kManifestSaveMs) {
            m.save(manPath);
            savedMidway = true;
            sinceSave.restart();
        }
    };
    const CopyResult res = copier.run(
        plan, root, trash, &cancelFlag, &pauseFlag,
        [&](qint64 done, qint64 total, int files, int count, const QString &cur) {
            const QString folder = topFolder(cur);
            if (tick.elapsed() >= 120 || files == count || (!cur.isEmpty() && folder != lastFolder)) {
                Progress pr;
                pr.stage = Progress::Copy;
                pr.folder = cur.isEmpty() ? QString() : folder;   // empty: copying is over
                pr.done = done;
                pr.total = total;
                pr.files = files;
                pr.filesTotal = count;
                pr.current = cur;
                emit progress(set.id, pr);
                if (!cur.isEmpty())
                    lastFolder = folder;
                tick.restart();
            }
        },
        nullptr);
    for (const QString &rel : res.removed)
        m.remove(rel);
    // Renamed only in case: one file in the copy, recorded under the new name once it is.
    for (const auto &c : plan.caseRenamed)
        if (m.contains(c.second))
            m.remove(c.first);
    // Empty folders of the copy: those removed or gone from the drive are forgotten, those of
    // this scan that are on the drive now are recorded (one entry per name, in its case now).
    for (const QString &rel : res.removedDirs)
        m.dirs.remove(rel);
    if (!res.driveLost) {
        QHash<QString, QString> byKey;
        for (const QString &rel : std::as_const(m.dirs))
            if (QFileInfo(QDir(root).filePath(rel)).isDir())
                byKey.insert(Planner::caseKey(rel), rel);
        for (const QString &rel : plan.emptyDirs)
            if (QFileInfo(QDir(root).filePath(rel)).isDir())
                byKey.insert(Planner::caseKey(rel), rel);
        m.dirs.clear();
        for (const QString &rel : std::as_const(byKey))
            m.dirs.insert(rel);
    }
    // Where each subfolder comes from: what later syncs check before writing into it.
    if (!res.driveLost && !res.cancelled) {
        for (const auto &o : plan.origins) {
            m.origins.insert(o.first.toLower(), {QDir::fromNativeSeparators(o.second),
                                                 marker::thisComputerId(),
                                                 marker::thisComputerName()});
            if (set.adoptFolders.contains(o.first, Qt::CaseInsensitive))
                r.adopted << o.first;
        }
    }
    QSet<QString> withFiles = m.foldersWithFiles();
    for (const QString &rel : std::as_const(m.dirs))
        withFiles.insert(topFolder(rel).toLower());
    for (auto it = m.origins.begin(); it != m.origins.end();) {
        bool current = false;
        for (const auto &o : plan.origins)
            current |= o.first.compare(it.key(), Qt::CaseInsensitive) == 0;
        if (!current && !withFiles.contains(it.key()))
            it = m.origins.erase(it);
        else
            ++it;
    }
    if (!res.driveLost) {
        Progress pr;
        pr.stage = Progress::Finish;
        pr.current = QDir::toNativeSeparators(manPath);
        emit progress(set.id, pr);
    }
    QString err;
    if (!res.driveLost
        && (savedMidway || !m.sameContent(loaded) || !QFileInfo::exists(manPath))
        && !m.save(manPath, &err))
        r.errors.append({"", "Не вдалося зберегти список файлів копії на диску: " + err});

    if (!res.driveLost) {
        marker::writeSetCopy(drive.root, set);
        // Ended: its temp files are gone, except maybe next to files that failed.
        QSet<QString> dirs(others.cbegin(), others.cend());
        for (const auto &e : res.errors)
            if (synced.contains(topFolder(e.first), Qt::CaseInsensitive))
                dirs.insert(e.first.section('/', 0, -2));
        writeLines(journal, QStringList(dirs.cbegin(), dirs.cend()));
    }

    r.copied = res.copied;
    r.bytes = res.bytes;
    r.removed = res.removed.size();
    r.versionsSaved = res.versionsSaved;
    r.errors += res.errors;
    for (const PlanItem &t : plan.tooLarge)
        r.errors.append({t.rel, "Файл понад 4 ГБ не поміщається на FAT32"});
    for (const QString &e : plan.scanErrors) {
        // "What happened: C:\path" - keep the path apart, so the report can open it.
        const int k = e.indexOf(": ");
        const QString path = k > 0 ? e.mid(k + 2) : QString();
        if (path.size() > 2 && path[1] == ':')
            r.errors.append({path, e.left(k)});
        else
            r.errors.append({"", e});
    }
    for (const QString &c : plan.conflicts)
        r.errors.append({"", c});
    for (const QString &src : plan.missingSources)
        r.errors.append({QDir::toNativeSeparators(src),
                         "Теку не знайдено - її не синхронізовано, копію на диску не змінено"});
    r.finished = QDateTime::currentDateTime();
    if (res.driveLost) {
        r.status = RunResult::Failed;
        r.message = "Диск від'єднано під час копіювання. Уже скопійовані файли цілі, "
                    "решту буде скопійовано наступного разу.";
    } else if (res.cancelled) {
        r.status = RunResult::Cancelled;
        r.message = "Синхронізацію скасовано.";
    } else if (!r.errors.isEmpty()) {
        r.status = RunResult::Partial;
        r.message = QString("Не вдалося обробити %1.").arg(fmt::files(r.errors.size()));
    } else if (plan.isEmpty() && res.madeDirs.isEmpty() && res.removedDirs.isEmpty()) {
        r.status = RunResult::Nothing;
        r.message = "Змін немає, копія актуальна.";
    } else {
        r.status = RunResult::Ok;
    }
    if (r.versionsSaved > 0)
        r.message = (r.message + QString(" Попередні версії змінених файлів збережено в «%1»: %2.")
                                     .arg(versionsFolderName())
                                     .arg(r.versionsSaved))
                        .trimmed();
    emit finished(r);
}

void Engine::verify(const BackupSet &set, const DriveInfo &drive, bool deep,
                    const QStringList &only)
{
    startJob();
    pauseFlag = false;
    const RunResult r =
        Verifier::run(set, drive, deep, only, &cancelFlag, &pauseFlag,
                      [this, &set](const Progress &p) { emit progress(set.id, p); });
    emit verified(r);
}
