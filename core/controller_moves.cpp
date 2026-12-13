/*
 * LocalStorage - project folders backup to an external drive
 * File:    controller_moves.cpp
 * Author:  Astor
 * Created: 13.12.2026   Version: 1.0   Modified: 13.12.2026
 */
// Controller, moving a folder to another category: the drive and category parts of a move
// (moveOnDrive, runMove, moveInSets, moveConflict, moveName, sourceOf), the Move job
// (moveFolder, startMove, endMove), the queue rules around it (dropFromQueue, planFits,
// touches, stopsFor, stoppedForMove) and the work stopped or dropped for it that is asked
// for again afterwards (Redo, redoOf, stoppedJob, askAgain, notifyStopped).
#include "controller.h"
#include "manifest.h"

#include <QDir>
#include <QJsonDocument>
#include <QThread>

// A folder renamed on the drive. Windows may hold it for a moment (the search indexer, an
// antivirus reading a file just written): tried a few times before giving up. A rename that
// reports a failure but has happened (the source gone, the target a folder: a drive that
// answered late) is a success: tried again it would fail for good and the caller would take
// a moved folder for one still in its old place.
static bool renameDir(const QString &from, const QString &to,
                      const std::function<bool(const QString &, const QString &)> &rename = {})
{
    for (int i = 0; i < 5; ++i) {
        if (rename ? rename(from, to) : QDir().rename(from, to))
            return true;
        if (!QFileInfo::exists(from) && QFileInfo(to).isDir())
            return true;
        QThread::msleep(100);
    }
    return false;
}

// A category deleted while a folder of it moved, as far as the move tells: the folder synced
// from source (or a kept copy), in the drive folder of `to` (only the drive part reads it).
static BackupSet goneSource(const QString &id, const QString &folder, const QString &source,
                            const BackupSet &to)
{
    BackupSet s;
    s.id = id;
    s.driveUuid = to.driveUuid;
    s.targetDir = to.folderOnDrive();
    if (!source.isEmpty()) {
        s.sources << source;
        s.labels.insert(BackupSet::labelKey(source), folder);
    } else {
        s.keptFolders << folder;
    }
    return s;
}

bool Controller::renameFolderOnDrive(
    const QString &from, const QString &to,
    const std::function<bool(const QString &, const QString &)> &rename)
{
    return renameDir(from, to, rename);
}

bool Controller::moving(const QString &id, const QString &folder) const
{
    return movingFolders(id).contains(folder, Qt::CaseInsensitive);
}

QStringList Controller::movingFolders(const QString &id) const
{
    QStringList out;
    if (m_busy && m_current.kind == Job::Move && m_current.setId == id)
        out << m_current.folder;
    for (const Job &q : m_queue)
        if (q.kind == Job::Move && q.setId == id)
            out << q.folder;
    return out;
}

QString Controller::moveName(const QString &fromId, const QString &folder,
                             const QString &toId) const
{
    const BackupSet *from = m_config.find(fromId);
    const BackupSet *to = m_config.find(toId);
    if (!from || !to)
        return folder;
    const DriveInfo d = driveFor(*to);
    // Two categories sharing one drive folder: the subfolder stays where it is.
    if (d.isValid()
        && QDir::cleanPath(Engine::destRoot(*from, d))
                   .compare(QDir::cleanPath(Engine::destRoot(*to, d)), Qt::CaseInsensitive)
               == 0)
        return folder;
    return freeFolderName(*to, folder);
}

QString Controller::sourceOf(const BackupSet &s, const QString &folder)
{
    const QStringList labels = s.sourceLabels();
    for (int i = 0; i < labels.size(); ++i)
        if (labels[i].compare(folder, Qt::CaseInsensitive) == 0)
            return s.sources[i];
    return {};
}

QString Controller::moveConflict(const BackupSet &from, const BackupSet &to, const QString &folder)
{
    const QString src = sourceOf(from, folder);
    if (src.isEmpty())
        return {};
    // The folder must be able to join the other category.
    const QString pcPath = QDir::cleanPath(src);
    auto slash = [](const QString &p) { return p.endsWith('/') ? p : p + '/'; };
    for (const QString &other : to.sources) {
        const QString c = QDir::cleanPath(other);
        if (slash(c).startsWith(slash(pcPath), Qt::CaseInsensitive)
            || slash(pcPath).startsWith(slash(c), Qt::CaseInsensitive))
            return QString("У категорії «%1» вже є тека %2.")
                .arg(to.name, QDir::toNativeSeparators(c));
    }
    return {};
}

void Controller::moveInSets(BackupSet &from, BackupSet &to, const QString &folder,
                            const QString &name, const QStringList &extraExcludes)
{
    const QStringList labels = from.sourceLabels();
    int src = -1;
    for (int i = 0; i < labels.size(); ++i)
        if (labels[i].compare(folder, Qt::CaseInsensitive) == 0)
            src = i;
    const bool kept = from.keptFolders.contains(folder, Qt::CaseInsensitive);
    if (src >= 0) {
        const QString pcPath = QDir::cleanPath(from.sources[src]);
        from.labels.remove(BackupSet::labelKey(pcPath));
        from.sources.removeAt(src);
        to.sources << pcPath;
        to.labels.insert(BackupSet::labelKey(pcPath), name);
        for (const QString &x : extraExcludes)
            if (!to.excludes.contains(x))
                to.excludes << x;
    } else if (kept && !to.keptFolders.contains(name, Qt::CaseInsensitive)) {
        to.keptFolders << name;
    }
    // Taken over but not recorded yet: it still is in the new category.
    if (from.adoptFolders.contains(folder, Qt::CaseInsensitive)
        && !to.adoptFolders.contains(name, Qt::CaseInsensitive))
        to.adoptFolders << name;
    for (QStringList *l : {&from.keptFolders, &from.adoptFolders})
        for (int i = l->size() - 1; i >= 0; --i)
            if (l->at(i).compare(folder, Qt::CaseInsensitive) == 0)
                l->removeAt(i);
}

QString Controller::moveOnDrive(BackupSet &from, BackupSet &to, const DriveInfo &d,
                                const QString &folder, const QString &name,
                                const QStringList &extraExcludes, const QString &computerName,
                                QString *error, QString *warning, bool *adoptLater)
{
    auto fail = [error](const QString &e) {
        if (error)
            *error = e;
        return QString();
    };
    if (adoptLater)
        *adoptLater = false;
    if (const QString why = moveConflict(from, to, folder); !why.isEmpty())
        return fail(why);

    const QString fromRoot = QDir::cleanPath(Engine::destRoot(from, d));
    const QString toRoot = QDir::cleanPath(Engine::destRoot(to, d));
    const QString oldDir = fromRoot + '/' + folder;
    const QString newDir = toRoot + '/' + name;
    // Both records are read first: an unreadable one must not be overwritten. A folder the
    // record of its category knows nothing about (copied by hand) is only renamed.
    Manifest mf, mt;
    const QString fromMan = marker::manifestPath(d.root, from.id);
    const QString toMan = marker::manifestPath(d.root, to.id);
    QString err;
    if (!mf.load(fromMan, &err))
        return fail("Не вдалося прочитати список файлів копії на диску: " + err);
    const QString prefix = folder + '/';
    QStringList recorded;
    for (const QString &rel : mf.keys())
        if (rel.startsWith(prefix, Qt::CaseInsensitive))
            recorded << rel;
    const bool records = !recorded.isEmpty() || mf.origins.contains(folder.toLower());
    if (records && !mt.load(toMan, &err))
        return fail("Не вдалося прочитати список файлів копії на диску: " + err);
    // Two categories in one drive folder: the subfolder stays where it is.
    const bool samePlace = oldDir.compare(newDir, Qt::CaseInsensitive) == 0;
    bool renamed = false;
    if (QFileInfo(oldDir).isDir() && !samePlace) {
        if (!QDir().mkpath(toRoot))
            return fail("Не вдалося створити теку " + QDir::toNativeSeparators(toRoot) + ".");
        if (!renameDir(oldDir, newDir))
            return fail(QString("Не вдалося перенести %1 у %2. Можливо, якийсь файл у ній "
                                "відкрито в іншій програмі.")
                            .arg(QDir::toNativeSeparators(oldDir), QDir::toNativeSeparators(newDir)));
        renamed = true;
    }

    // The list of files of the copy goes with the files: nothing is copied again. Whatever
    // fails, every file stays in a list or is taken over by the next sync of `to` (adopt:
    // the same files are not copied again) - never left in a list that no longer has its
    // folder in the same place, where a sync would take it for a file to remove.
    bool adopt = false;
    if (records) {
        mt.setId = to.id;
        mt.setName = to.name;
        for (const QString &rel : std::as_const(recorded)) {
            mt.set(name + '/' + rel.mid(prefix.size()), mf.value(rel));   // with its checksum
            mf.remove(rel);
        }
        if (mf.origins.contains(folder.toLower()))
            mt.origins.insert(name.toLower(), mf.origins.take(folder.toLower()));
        // Not saved in the new list: the files are taken over by the next sync of `to`.
        auto adoptLaterText = [&]() {
            return QString("Теку «%1» перенесено, але список файлів копії категорії «%2» не "
                           "вдалося зберегти (%3). Під час наступної синхронізації «%2» "
                           "однакові файли буде взято в наявну підтеку без повторного "
                           "копіювання.")
                .arg(folder, to.name, err);
        };
        auto notMoved = [&]() {
            return fail(QString("Теку «%1» не перенесено: не вдалося зберегти список файлів "
                                "копії на диску (%2).")
                            .arg(folder, err));
        };
        if (samePlace) {
            // One folder, two lists: first out of the old one. Left in both, a sync of `from`
            // would remove the files as no longer its own.
            if (!mf.save(fromMan, &err))
                return notMoved();
            if (!mt.save(toMan, &err)) {
                adopt = true;   // in no list
                if (warning)
                    *warning = adoptLaterText();
            }
        } else if (!mt.save(toMan, &err)) {
            // The new list does not have the files: they go back where the old one has them.
            if (!renamed || renameDir(newDir, oldDir))
                return notMoved();
            adopt = true;   // stuck in the new place, in the old list only
            if (warning)
                *warning = adoptLaterText();
        } else if (!mf.save(fromMan, &err)) {
            // In both lists: the old one names files of a folder no longer there, which a
            // sync of `from` just drops from it.
            if (warning)
                *warning = QString("Теку «%1» перенесено. Список файлів копії категорії «%2» "
                                   "не вдалося оновити (%3); його буде виправлено під час "
                                   "наступної синхронізації цієї категорії.")
                               .arg(folder, from.name, err);
        }
    }

    const QJsonObject fromWas = from.toJson(), toWas = to.toJson();
    moveInSets(from, to, folder, name, extraExcludes);
    if (adopt && !to.adoptFolders.contains(name, Qt::CaseInsensitive))
        to.adoptFolders << name;
    if (adoptLater)
        *adoptLater = adopt;
    // The descriptions on the drive change only when the categories do.
    if (from.toJson() != fromWas || to.toJson() != toWas) {
        from.fixLabels(marker::reservedFolders(d.root, from), computerName);
        to.fixLabels(marker::reservedFolders(d.root, to), computerName);
        marker::writeSetCopy(d.root, from);
        marker::writeSetCopy(d.root, to);
    }
    return name;
}

QString Controller::moveTarget(const BackupSet &from, const BackupSet &to, const DriveInfo &d,
                               const QString &folder)
{
    const QString fromRoot = QDir::cleanPath(Engine::destRoot(from, d));
    const QString toRoot = QDir::cleanPath(Engine::destRoot(to, d));
    // Two categories sharing one drive folder: the subfolder stays where it is.
    return fromRoot.compare(toRoot, Qt::CaseInsensitive) == 0
               ? folder
               : FolderGuard::freeName(to, d.root, folder);
}

QString Controller::runMove(BackupSet &from, BackupSet &to, const DriveInfo &d,
                            const QString &folder, const QStringList &extraExcludes,
                            const QString &computerName, QString *error, QString *warning,
                            bool *adoptLater, const QString &chosen)
{
    const QString fromRoot = QDir::cleanPath(Engine::destRoot(from, d));
    const QString toRoot = QDir::cleanPath(Engine::destRoot(to, d));
    if (sourceOf(from, folder).isEmpty() && !from.keptFolders.contains(folder, Qt::CaseInsensitive)
        && !QFileInfo(fromRoot + '/' + folder).isDir()) {
        if (error)
            *error = QString("Теки «%1» уже немає на диску.").arg(folder);
        return {};
    }
    const bool samePlace = fromRoot.compare(toRoot, Qt::CaseInsensitive) == 0;
    const QString name = chosen.isEmpty() ? moveTarget(from, to, d, folder) : chosen;
    // A name chosen before (Controller::startMove) that something took on the drive since.
    if (!samePlace && QFileInfo::exists(toRoot + '/' + name)) {
        if (error)
            *error = QString("Теку «%1» не перенесено: у «%2» тим часом з'явилася підтека «%3». "
                             "Спробуйте ще раз.")
                         .arg(folder, to.name, name);
        return {};
    }
    return moveOnDrive(from, to, d, folder, name, extraExcludes, computerName, error, warning,
                       adoptLater);
}

QString Controller::moveFolder(const QString &fromId, const QString &folder, const QString &toId,
                               const QStringList &extraExcludes, QString *error, MoveWhen *when)
{
    auto fail = [error](const QString &e) {
        if (error)
            *error = e;
        return QString();
    };
    const BackupSet *from = m_config.find(fromId);
    const BackupSet *to = m_config.find(toId);
    if (!from || !to || fromId == toId || folder.isEmpty())
        return fail("Немає такої категорії.");
    if (from->driveUuid != to->driveUuid)
        return fail(QString("Категорія «%1» на іншому диску. Переносити можна лише між "
                            "категоріями одного диска.")
                        .arg(to->name));
    if (!driveFor(*from).isValid())
        return fail(QString("Диск «%1» не підключено.").arg(from->driveLabel));
    if (const QString why = moveConflict(*from, *to, folder); !why.isEmpty())
        return fail(why);
    if (moving(fromId, folder))
        return fail(QString("Тека «%1» уже чекає на перенесення.").arg(folder));

    // Everything on the drive is done by a Move job in the engine thread: never at the same
    // time as a sync writing a manifest, and the window does not wait for a slow drive.
    Job mv = job(Job::Move, fromId);
    mv.toId = toId;
    mv.folder = folder;
    mv.source = sourceOf(*from, folder);
    mv.extraExcludes = extraExcludes;
    // A paused folder can be moved: its pause goes; a sync of it that waited follows it.
    if (!mv.source.isEmpty() && m_pausedFolders.value(fromId).contains(mv.source)) {
        m_pausedFolders[fromId].removeAll(mv.source);
        if (m_heldFolders[fromId].removeAll(mv.source) > 0)
            mv.syncAfter = true;
        emit stateChanged(fromId);
    }
    // Moves go first, in the order asked: before every sync waiting in the queue.
    int pos = 0;
    while (pos < m_queue.size() && m_queue[pos].kind == Job::Move)
        ++pos;
    MoveWhen w = m_busy || pos > 0 ? MoveWhen::AfterRun : MoveWhen::Now;
    if (m_busy && stopsFor(m_current, m_state.value(m_current.setId).stage, mv)) {
        // The folder is being synced: that sync stops (at a file boundary) and goes on after
        // the move, the folder in its new category.
        m_stopForMove = true;
        stopJob();
        w = MoveWhen::AfterStop;
    }
    m_queue.insert(pos, mv);
    preemptCheck(mv);
    if (when)
        *when = w;
    next();
    return folder;
}

void Controller::startMove()
{
    const Job mv = m_current;
    const BackupSet *from = m_config.find(mv.setId);
    const BackupSet *to = m_config.find(mv.toId);
    QString why;
    if (!from || !to)
        why = "категорію видалено.";
    else if (!mv.source.isEmpty() && sourceOf(*from, mv.folder) != mv.source)
        why = QString("її вже немає в категорії «%1».").arg(from->name);
    else if (from->driveUuid != to->driveUuid)
        why = QString("категорія «%1» тепер на іншому диску.").arg(to->name);
    else if (!driveFor(*from).isValid())
        why = QString("диск «%1» не підключено.").arg(from->driveLabel);
    else if (const QString c = moveConflict(*from, *to, mv.folder); !c.isEmpty())
        why = c;
    if (!why.isEmpty()) {
        endMove(mv, {}, QString("Теку «%1» не перенесено: %2").arg(mv.folder, why), {});
        return;
    }
    const BackupSet a = *from, b = *to;   // for the engine: without the guard below
    const DriveInfo d = driveFor(*from);
    // The name in `to` is chosen here (as moveName does for the dialog), so the intent can be
    // saved before anything on the drive changes: a crash or a failed save after the drive
    // part must never leave `to`'s manifest listing files its category does not know (its
    // next sync would remove them; for a kept copy for good). Until endMove the name is a
    // kept folder of `to` (nothing there is removed, no new folder of `to` takes the name);
    // a pending move left at a start is settled by settleMoves.
    const QString name = moveTarget(a, b, d, mv.folder);
    PendingMove pm;
    pm.fromId = mv.setId;
    pm.toId = mv.toId;
    pm.folder = mv.folder;
    pm.name = name;
    pm.source = mv.source;
    pm.extraExcludes = mv.extraExcludes;
    BackupSet *target = m_config.find(mv.toId);
    pm.guard = !target->keptFolders.contains(name, Qt::CaseInsensitive);
    if (pm.guard)
        target->keptFolders << name;
    m_config.pendingMoves << pm;
    QString err;
    if (!m_config.save(&err)) {
        m_config.pendingMoves.removeLast();
        if (pm.guard)
            removeAllCi(target->keptFolders, name);
        endMove(mv, {},
                QString("Теку «%1» не перенесено: не вдалося зберегти налаштування (%2).")
                    .arg(mv.folder, err),
                {});
        return;
    }
    // The folder leaves the syncs of its category still waiting.
    if (dropFromQueue(m_queue, mv.setId, mv.source, mv.folder, &m_redo[mv.setId]))
        m_current.syncAfter = true;
    if (m_state.value(mv.setId).phase == SetState::Queued && !isQueued(mv.setId))
        setPhase(mv.setId, SetState::Idle);
    m_busy = true;
    emit busyChanged(true);
    emit setsChanged();
    const QString computer = m_config.options.computerName;
    QMetaObject::invokeMethod(m_engine, [this, a, b, d, mv, computer, name]() {
        BackupSet fa = a, tb = b;
        QString error, warning;
        bool adopt = false;
        const QString done = runMove(fa, tb, d, mv.folder, mv.extraExcludes, computer, &error,
                                     &warning, &adopt, name);
        QMetaObject::invokeMethod(this, [this, done, error, warning, adopt]() {
            if (m_busy && m_current.kind == Job::Move)
                endMove(m_current, done, error, warning, adopt);
        });
    });
}

void Controller::removeAllCi(QStringList &list, const QString &name)
{
    for (int i = list.size() - 1; i >= 0; --i)
        if (list[i].compare(name, Qt::CaseInsensitive) == 0)
            list.removeAt(i);
}

bool Controller::applyMove(BackupSet &from, BackupSet &to, const QString &folder,
                           const QString &name, const QString &source,
                           const QStringList &extraExcludes, bool adopt, QString *note)
{
    // Another folder of `to` got the subfolder's name meanwhile: never two folders of one
    // category with one subfolder. The folder leaves `from` (it is no longer in its drive
    // folder) and is not added to `to`; the files stay on the drive under `name`, listed for
    // the folder moved, so the other folder is not synced into them (another origin).
    const QString src = sourceOf(from, folder);
    if (!src.isEmpty() && to.sourceLabels().contains(name, Qt::CaseInsensitive)) {
        from.labels.remove(BackupSet::labelKey(QDir::cleanPath(src)));
        from.labels.remove(BackupSet::labelKey(src));
        from.sources.removeAll(src);
        removeAllCi(from.adoptFolders, folder);
        if (note)
            *note = QString("Теку «%1» перенесено на диску в підтеку «%2» категорії «%3», але "
                            "інша тека цієї категорії тим часом отримала таку саму назву "
                            "підтеки. Теку %4 не додано до жодної категорії: додайте її до "
                            "«%3» ще раз.")
                        .arg(folder, name, to.name,
                             QDir::toNativeSeparators(source.isEmpty() ? src : source));
        return false;
    }
    moveInSets(from, to, folder, name, extraExcludes);
    // Not in the manifest of `to`: its next sync takes the subfolder over.
    if (adopt && !to.adoptFolders.contains(name, Qt::CaseInsensitive))
        to.adoptFolders << name;
    return true;
}

void Controller::endMove(Job mv, const QString &name, const QString &error,
                         const QString &warning, bool adopt)
{
    const bool moved = !name.isEmpty();
    // The record of the move and its guard go; the real entry (the folder synced, the kept
    // copy) takes the guard's place.
    bool hadPending = false;
    for (int i = m_config.pendingMoves.size() - 1; i >= 0; --i) {
        const PendingMove &pm = m_config.pendingMoves[i];
        if (pm.fromId != mv.setId || pm.toId != mv.toId || pm.folder != mv.folder)
            continue;
        if (pm.guard)
            if (BackupSet *to = m_config.find(pm.toId))
                removeAllCi(to->keptFolders, pm.name);
        m_config.pendingMoves.removeAt(i);
        hadPending = true;
    }
    QString note;
    if (moved) {
        // The same change as on the drive, made to the categories as they are now.
        BackupSet *from = m_config.find(mv.setId);
        BackupSet *to = m_config.find(mv.toId);
        // The category the folder left, deleted while it moved: `to` gets the folder all the
        // same (its manifest lists the files now; without it its next sync would remove them).
        BackupSet gone;
        if (!from && to)
            gone = goneSource(mv.setId, mv.folder, mv.source, *to);
        if (to)
            applyMove(from ? *from : gone, *to, mv.folder, name, mv.source, mv.extraExcludes,
                      adopt, &note);
    }
    // A failed save keeps the record and the guard on disk (saved by startMove) and is tried
    // again (save()).
    if (moved || hadPending)
        save();
    if (moved) {
        for (const QString &id : {mv.setId, mv.toId}) {
            m_state[id].folderErrors.remove(mv.folder.toLower());
            m_state[id].folderDone.removeAll(mv.folder);
        }
    }
    if (m_busy && m_current.kind == Job::Move) {
        m_busy = false;
        if (!m_closing)
            emit busyChanged(false);
    }
    if (m_closing)
        return;
    if (moved) {
        // The moved folder is checked anew in its new category (no result there); the other
        // folders of both keep theirs: both manifests were written by the move.
        for (const QString &id : {mv.setId, mv.toId}) {
            m_state[id].checkError.clear();
            restamp(id);
            prunePauses(id);
        }
        pruneChecks();
        emit setsChanged();
        emit stateChanged(mv.setId);
        emit stateChanged(mv.toId);
    }
    // The work stopped or dropped for the moves of the category is asked again after the
    // last of them; the folder itself goes on in its new category (or the old one, if the
    // move failed). mv is a copy: m_current changes as soon as the next job starts.
    bool more = false;
    for (const Job &q : std::as_const(m_queue))
        more |= q.kind == Job::Move && q.setId == mv.setId;
    if (!more)
        askAgain(mv.setId, m_redo.take(mv.setId));
    if (mv.syncAfter && !mv.source.isEmpty())
        requestManual(moved ? mv.toId : mv.setId,
                      {moved ? QDir::cleanPath(mv.source) : mv.source});   // as moveInSets
    next();
    // Told last: a message box shown from here must not hold up the queue.
    if (!warning.isEmpty())
        emit notify("Список файлів копії", warning, true);
    if (!note.isEmpty())
        emit notify("Перенесення теки", note, true);
    QString why = error;
    if (!moved && why.isEmpty())
        why = QString("Теку «%1» не перенесено.").arg(mv.folder);
    emit folderMoved(mv.setId, mv.folder, mv.toId, name, why);
}

void Controller::askAgain(const QString &id, const Redo &r)
{
    const BackupSet *s = m_config.find(id);
    if (!s || r.empty())
        return;
    // The whole category asked by the user covers an automatic run too: one sync, not two in
    // a row (the user's, whose plan is shown; the schedule asks again if it is still due).
    if (r.whole) {
        requestManual(id);
        return;
    }
    if (r.automatic)
        requestAuto(id);
    QStringList only;
    for (const QString &src : r.only)
        if (s->sources.contains(src) && !only.contains(src))
            only << src;
    if (!only.isEmpty())
        requestManual(id, only);
}

void Controller::stoppedJob(const Job &j)
{
    m_redo[j.setId].add(redoOf(j));
    for (Job &q : m_queue)
        if (q.kind == Job::Move && q.setId == j.setId && !q.source.isEmpty()
            && covers(j, q.source))
            q.syncAfter = true;
}

void Controller::notifyStopped(const QString &setId, const QString &title)
{
    for (const Job &q : std::as_const(m_queue))
        if (q.kind == Job::Move && q.setId == setId) {
            const BackupSet *to = m_config.find(q.toId);
            emit notify(title,
                        QString("Синхронізацію призупинено, щоб перенести теку «%1» у «%2». "
                                "Вона продовжиться одразу після перенесення.")
                            .arg(q.folder, to ? to->name : QString()),
                        false);
            return;
        }
}

void Controller::Redo::add(const Redo &r)
{
    automatic |= r.automatic;
    whole |= r.whole;
    for (const QString &src : r.only)
        if (!only.contains(src))
            only << src;
}

Controller::Redo Controller::redoOf(const Job &j)
{
    Redo r;
    switch (j.kind) {
    case Job::Auto:
        r.automatic = true;
        break;
    case Job::Prepare:
        r.whole = j.onlySources.isEmpty();
        r.only = j.onlySources;
        break;
    case Job::Execute:
        r.whole = j.plan.onlySources.isEmpty();
        r.only = j.plan.onlySources;
        break;
    case Job::Check:
    case Job::Move:
    case Job::Verify:
    case Job::Repair:
        break;
    }
    return r;
}

bool Controller::touches(const Plan &p, const QString &folder)
{
    auto in = [&folder](const QString &rel) {
        return topFolder(rel).compare(folder, Qt::CaseInsensitive) == 0;
    };
    if (p.onlyFolders.contains(folder, Qt::CaseInsensitive))
        return true;
    for (const auto &o : p.origins)
        if (o.first.compare(folder, Qt::CaseInsensitive) == 0)
            return true;
    for (const QVector<PlanItem> *v : {&p.copyNew, &p.copyChanged, &p.unchanged})
        for (const PlanItem &it : *v)
            if (in(it.rel))
                return true;
    for (const QString &rel : p.remove)
        if (in(rel))
            return true;
    return false;
}

QString Controller::excludesKey(const BackupSet &s)
{
    QStringList ex = s.excludes;
    ex.sort();
    return ex.join('\n');
}

void Controller::recordPlanFor(Plan &p, const BackupSet &s)
{
    p.forCategory = true;
    p.forDrive = s.driveUuid;
    p.forFolderOnDrive = s.folderOnDrive();
    p.forExcludes = excludesKey(s);
}

bool Controller::planFits(const BackupSet &s, const Plan &p, const QStringList &moving)
{
    if (p.forCategory
        && (p.forDrive != s.driveUuid || p.forFolderOnDrive != s.folderOnDrive()
            || p.forExcludes != excludesKey(s)))
        return false;
    const QStringList labels = s.sourceLabels();
    for (const auto &o : p.origins) {
        const int i = s.sources.indexOf(o.second);
        if (i < 0 || labels[i].compare(o.first, Qt::CaseInsensitive) != 0)
            return false;
    }
    for (const QString &src : p.onlySources)
        if (!s.sources.contains(src))
            return false;
    for (const QString &f : moving)
        if (touches(p, f))
            return false;
    return true;
}

bool Controller::dropFromQueue(QList<Job> &queue, const QString &setId, const QString &source,
                               const QString &folder, Redo *redo)
{
    bool waiting = false;
    for (int i = queue.size() - 1; i >= 0; --i) {
        Job &q = queue[i];
        if (q.setId != setId)
            continue;
        switch (q.kind) {
        case Job::Check:
        case Job::Move:
        case Job::Verify:   // takes the category as it is when it runs
        case Job::Repair:
            break;
        case Job::Auto:
            waiting |= !source.isEmpty();   // plans again when it runs
            break;
        case Job::Prepare:
            if (q.onlySources.isEmpty()) {
                waiting |= !source.isEmpty();   // plans again when it runs
            } else if (!source.isEmpty() && q.onlySources.removeAll(source) > 0) {
                waiting = true;
                if (q.onlySources.isEmpty())
                    queue.removeAt(i);
            }
            break;
        case Job::Execute: {
            // Its plan was made with the folder where it is now: prepared again without it.
            const bool syncs = !source.isEmpty() && covers(q, source);
            if (!syncs && !touches(q.plan, folder))
                break;
            waiting |= syncs;
            Redo r = redoOf(q);
            r.only.removeAll(source);
            if (redo && (r.whole || !r.only.isEmpty()))
                redo->add(r);
            queue.removeAt(i);
            break;
        }
        }
    }
    return waiting;
}

bool Controller::stopsFor(const Job &running, int stage, const Job &mv)
{
    if (running.setId != mv.setId || mv.source.isEmpty() || stage == int(Progress::Finish))
        return false;
    if (running.kind != Job::Prepare && running.kind != Job::Execute && running.kind != Job::Auto)
        return false;
    return covers(running, mv.source);
}

bool Controller::stoppedForMove(const RunResult &r)
{
    return r.status == RunResult::Cancelled
           || (r.status == RunResult::Failed && r.copied == 0 && r.removed == 0
               && r.errors.isEmpty());
}

int Controller::settleMove(BackupSet &from, BackupSet &to, const PendingMove &m, const DriveInfo &d,
                           QString *note)
{
    const QString fromRoot = QDir::cleanPath(Engine::destRoot(from, d));
    const QString toRoot = QDir::cleanPath(Engine::destRoot(to, d));
    const QString oldDir = fromRoot + '/' + m.folder;
    const QString newDir = toRoot + '/' + m.name;
    const bool samePlace = oldDir.compare(newDir, Qt::CaseInsensitive) == 0;
    // What the manifest of a category lists of the folder: 1 something, 0 nothing (also no
    // manifest at all), -1 there but unreadable: unknown, never taken for "nothing".
    QString unreadableOf;   // the category whose list could not be read
    auto lists = [&](const BackupSet &s, const QString &sub) {
        Manifest mf;
        if (!mf.load(marker::manifestPath(d.root, s.id))) {
            unreadableOf = s.name.isEmpty() ? s.id : s.name;
            return -1;
        }
        if (mf.origins.contains(sub.toLower()))
            return 1;
        const QString prefix = sub + '/';
        for (const QString &rel : mf.keys())
            if (rel.startsWith(prefix, Qt::CaseInsensitive))
                return 1;
        return 0;
    };
    // Moved on the drive: renamed into `to` (or, one drive folder for both, its files listed
    // by `to` and no longer by `from`). A list needed to tell that cannot be read: the move
    // stays pending with its guard (asked again when the drive is connected next time).
    auto pending = [&]() {
        if (note)
            *note = QString("Перенесення теки «%1» у «%2» не завершено: список файлів копії "
                            "категорії «%3» не вдалося прочитати. Підтеку «%4» на диску "
                            "захищено; перенесення буде завершено, коли диск підключать "
                            "наступного разу.")
                        .arg(m.folder, to.name, unreadableOf, m.name);
        return -1;
    };
    int inTo = -1;
    bool moved = false;
    if (samePlace) {
        inTo = lists(to, m.name);
        const int inFrom = lists(from, m.folder);
        if (inTo < 0 || inFrom < 0)
            return pending();
        moved = inTo == 1 && inFrom == 0;
    } else {
        moved = !QFileInfo::exists(oldDir) && QFileInfo(newDir).isDir();
        if (moved && (inTo = lists(to, m.name)) < 0)
            return pending();
    }
    if (m.guard)
        removeAllCi(to.keptFolders, m.name);
    if (!moved)
        return 0;
    // Renamed but not listed by `to`: taken over by its next sync (as moveOnDrive does).
    const bool adopt = inTo == 0;
    return applyMove(from, to, m.folder, m.name, m.source, m.extraExcludes, adopt, note) ? 1 : 2;
}

void Controller::settleMoves(const QString &driveUuid)
{
    bool changed = false;
    QStringList touched, notes;
    for (int i = m_config.pendingMoves.size() - 1; i >= 0; --i) {
        const PendingMove pm = m_config.pendingMoves[i];
        BackupSet *to = m_config.find(pm.toId);
        BackupSet *from = m_config.find(pm.fromId);
        if (to && to->driveUuid != driveUuid)
            continue;
        if (!to && from && from->driveUuid != driveUuid)
            continue;
        const DriveInfo d = findDrive(driveUuid);
        if (!d.isValid())
            continue;
        if (!to) {
            m_config.pendingMoves.removeAt(i);
            changed = true;
            continue;   // its category was deleted: nothing to protect any more
        }
        // The category the folder left, as it was (or, deleted since, as far as the record
        // tells: the folder synced from source or a kept copy).
        BackupSet gone;
        if (!from)
            gone = goneSource(pm.fromId, pm.folder, pm.source, *to);
        QString note;
        const int r = settleMove(from ? *from : gone, *to, pm, d, &note);
        if (r < 0) {
            // A list of files of the copy cannot be read: the record and its guard stay.
            qWarning().noquote() << QString("move of \"%1\" left at the last end not settled: "
                                            "a manifest cannot be read; kept pending")
                                        .arg(pm.folder);
            if (!note.isEmpty())
                notes << note;
            continue;
        }
        m_config.pendingMoves.removeAt(i);
        changed = true;
        qInfo().noquote() << QString("move of \"%1\" left at the last end settled: %2")
                                 .arg(pm.folder, r == 0   ? QString("not made on the drive")
                                                 : r == 1 ? QString("made, now \"%1\"").arg(pm.name)
                                                          : QString("made, name taken"));
        if (!note.isEmpty())
            notes << note;
        touched << pm.toId << pm.fromId;
    }
    if (changed) {
        save();
        touched.removeDuplicates();
        for (const QString &id : std::as_const(touched))
            if (m_config.find(id)) {
                refreshStamp(id);
                prunePauses(id);
            }
        pruneChecks();
        emit setsChanged();
    }
    for (const QString &n : std::as_const(notes))
        emit notify("Перенесення теки", n, true);
}
