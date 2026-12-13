/*
 * LocalStorage - project folders backup to an external drive
 * File:    controller_checks.cpp
 * Author:  Astor
 * Created: 13.12.2026   Version: 1.0   Modified: 13.12.2026
 */
// Controller, checks of changes: manifest stamps and signatures of cached results
// (CheckCache), keeping the cache in step with plans, runs and manifests written here
// (notePlan, noteRun, resign, restamp, pruneChecks), the queue rules of checks (preempts,
// resumeCheck, addCheck, foldersToCheck, throttleFor), the request (requestCheck) and what
// the engine reports while a check runs (onFolderChecked, onCheckFinished, onCheckWaiting).
#include "controller.h"

#include <QFileInfo>

#include <algorithm>

Controller::ManifestStamp Controller::manifestStamp(const DriveInfo &d, const QString &setId)
{
    ManifestStamp m;
    if (!d.isValid())
        return m;
    m.known = true;
    const QFileInfo fi(marker::manifestPath(d.root, setId));
    if (fi.exists()) {
        m.size = fi.size();
        m.mtime = fi.lastModified().toMSecsSinceEpoch();
    }
    return m;
}

std::function<QString(const QString &)> Controller::checkSigner(const BackupSet &s,
                                                                const ManifestStamp &m)
{
    if (!m.known)
        return [](const QString &) { return QStringLiteral("-"); };   // matches nothing stored
    QStringList ex = s.excludes;
    ex.sort();
    const QStringList common{ex.join('\n'), s.driveUuid, s.folderOnDrive(), QString::number(m.size),
                             QString::number(m.mtime)};
    QHash<QString, QString> labels;
    const QStringList l = s.sourceLabels();
    for (int i = 0; i < s.sources.size(); ++i)
        labels.insert(s.sources[i], l.value(i));
    const QStringList adopt = s.adoptFolders;
    return [common, labels, adopt](const QString &source) {
        const QString label = labels.value(source);
        if (label.isEmpty())
            return QStringLiteral("-");
        return CheckCache::makeSignature(
            common + QStringList{label, adopt.contains(label, Qt::CaseInsensitive) ? "adopt" : ""});
    };
}

QString Controller::checkSignature(const BackupSet &s, const QString &source,
                                   const ManifestStamp &m)
{
    return checkSigner(s, m)(source);
}

CheckCache::Totals Controller::checkTotals(const BackupSet &s) const
{
    return m_checks.totals(s.id, s.sources, checkSigner(s, m_stamp.value(s.id)),
                           QDateTime::currentDateTime(), m_config.options.checkMaxAgeHours * 3600);
}

void Controller::refreshStamp(const QString &id)
{
    const BackupSet *s = m_config.find(id);
    const DriveInfo d = s ? findDrive(s->driveUuid) : DriveInfo();
    if (d.isValid())
        m_stamp.insert(id, manifestStamp(d, id));
    else
        m_stamp.remove(id);
}

void Controller::restamp(const QString &id, const QStringList &except)
{
    const ManifestStamp before = m_stamp.value(id);
    refreshStamp(id);
    const BackupSet *s = m_config.find(id);
    if (s && resign(m_checks, *s, before, m_stamp.value(id), except))
        saveChecksLater();
}

void Controller::pruneChecks()
{
    QHash<QString, QStringList> existing;
    for (const BackupSet &s : m_config.sets)
        existing.insert(s.id, s.sources);
    if (m_checks.prune(existing))
        saveChecksLater();
}

void Controller::saveChecksLater()
{
    if (!m_checkSave.isActive())
        m_checkSave.start();
}

bool Controller::resign(CheckCache &c, const BackupSet &s, const ManifestStamp &before,
                        const ManifestStamp &after, const QStringList &except)
{
    if (!before.known || !after.known || before == after)
        return false;
    const auto oldSig = checkSigner(s, before);
    const auto newSig = checkSigner(s, after);
    bool changed = false;
    for (const QString &src : s.sources) {
        if (except.contains(src))
            continue;
        std::optional<CheckCache::Entry> e = c.entry(s.id, src);
        if (!e || e->signature != oldSig(src))
            continue;
        e->signature = newSig(src);
        c.put(s.id, src, *e);
        changed = true;
    }
    return changed;
}

QStringList Controller::notePlan(CheckCache &c, const BackupSet &s, const Plan &p,
                                 const ManifestStamp &m, const QDateTime &now)
{
    QStringList noted;
    if (!p.valid() || !m.known)
        return noted;
    const auto sig = checkSigner(s, m);
    for (const auto &o : p.origins) {
        if (!s.sources.contains(o.second))
            continue;
        const Engine::FolderCount n = Engine::countIn(p, o.first);
        CheckCache::Entry e;
        e.checkedAt = now;
        e.pendingFiles = n.files;
        e.pendingBytes = n.bytes;
        e.pendingRemoved = n.removed;
        e.pendingDirs = n.dirs;
        e.signature = sig(o.second);
        c.put(s.id, o.second, e);
        noted << o.second;
    }
    return noted;
}

QStringList Controller::noteRun(CheckCache &c, const BackupSet &s, const RunResult &r,
                                const QHash<QString, int> &folderErrors,
                                const ManifestStamp &after)
{
    QStringList handled;
    const bool ok = r.status == RunResult::Ok || r.status == RunResult::Nothing
                    || r.status == RunResult::Partial;
    // Stopped before it changed anything: what was found before still holds.
    if (!ok && r.copied == 0 && r.removed == 0)
        return handled;
    const auto sig = checkSigner(s, after);
    for (const QString &label : r.synced) {
        const QString src = sourceOf(s, label);
        if (src.isEmpty())
            continue;
        handled << src;
        if (ok && after.known && !folderErrors.contains(label.toLower())) {
            CheckCache::Entry e;
            e.checkedAt = r.finished.isValid() ? r.finished : QDateTime::currentDateTime();
            e.signature = sig(src);
            c.put(s.id, src, e);
        } else {
            c.forget(s.id, src);   // synced in part: unknown until checked again
        }
    }
    return handled;
}

bool Controller::preempts(const Job &running, const Job &incoming)
{
    if (running.kind != Job::Check)
        return false;
    // A check the user asked for does not wait behind an automatic one (which may wait for
    // an idle computer for long); checks never stop a user's check.
    if (incoming.kind == Job::Check)
        return !running.force && incoming.force;
    return !running.force || incoming.kind != Job::Auto;
}

bool Controller::resumeCheck(const Job &stopped, const QStringList &done, Job *again)
{
    *again = job(Job::Check, stopped.setId);
    again->force = stopped.force;
    if (!stopped.force)
        return true;   // the cache tells which folders are left
    for (const QString &src : stopped.onlySources)
        if (!done.contains(src))
            again->onlySources << src;
    return !again->onlySources.isEmpty();
}

void Controller::addCheck(QList<Job> &queue, const Job &j)
{
    for (Job &q : queue)
        if (q.kind == Job::Check && q.setId == j.setId && q.force == j.force) {
            if (q.onlySources.isEmpty() || j.onlySources.isEmpty())
                q.onlySources.clear();   // all folders (a user's) or the stale ones
            else
                for (const QString &src : j.onlySources)
                    if (!q.onlySources.contains(src))
                        q.onlySources << src;
            return;
        }
    queue.insert(queuePos(queue, j), j);
}

QStringList Controller::foldersToCheck(const BackupSet &s, const Job &j,
                                       const CheckCache::Totals &t)
{
    QStringList out;
    for (const QString &src : s.sources) {
        if (!j.onlySources.isEmpty() && !j.onlySources.contains(src))
            continue;
        if (j.force || t.toCheck.contains(src))
            out << src;
    }
    return out;
}

Throttle::Mode Controller::throttleFor(const Job &j, Throttle::Mode setting)
{
    return j.kind == Job::Check && !j.force ? setting : Throttle::Fast;
}

void Controller::preemptCheck(const Job &incoming)
{
    if (!m_busy || m_checkPreempted || !preempts(m_current, incoming))
        return;
    // Stops at the next folder of the scan; the job asked runs as soon as the engine is free
    // and the check goes on after it. Never waited for here.
    m_checkPreempted = true;
    stopJob();
    // Its category may have other jobs waiting (this one, too): they are shown as waiting.
    setPhase(m_current.setId, isQueued(m_current.setId) ? SetState::Queued : SetState::Idle);
}

void Controller::onFolderChecked(const QString &setId, const QString &source, int files,
                                 qint64 bytes, int removed, const QString &error, int dirs)
{
    // Signed as the category and its manifest were when the check started: a category edited
    // meanwhile does not take a result computed with its old settings.
    if (m_jobSet.id != setId || !m_jobStamp.known || !m_jobSet.sources.contains(source))
        return;
    CheckCache::Entry e;
    e.checkedAt = QDateTime::currentDateTime();
    e.pendingFiles = files;
    e.pendingBytes = bytes;
    e.pendingRemoved = removed;
    e.pendingDirs = dirs;
    e.error = error;
    e.signature = checkSignature(m_jobSet, source, m_jobStamp);
    m_checks.put(setId, source, e);
    saveChecksLater();
    if (m_busy && m_current.kind == Job::Check && m_current.setId == setId)
        m_checkDone << source;
    if (!m_closing)
        emit stateChanged(setId);
}

void Controller::onCheckFinished(const QString &setId, bool cancelled, int orphans,
                                 const QString &error)
{
    if (!m_busy || m_current.kind != Job::Check || m_current.setId != setId)
        return;
    const Job done = m_current;
    const bool again = cancelled && m_checkPreempted;
    m_checkPreempted = false;
    m_busy = false;
    sampleWait();   // no wait any more
    if (m_closing)
        return;
    emit busyChanged(false);
    SetState &st = m_state[setId];
    if (orphans >= 0)
        st.orphans = orphans;
    if (!cancelled)
        st.checkError = error;   // a cancelled check is no error and no result
    st.idleWait = false;
    st.userCheck = false;
    st.checkWhy.clear();
    st.phase = isQueued(setId) ? SetState::Queued : SetState::Idle;
    st.stage = -1;
    st.folder.clear();
    st.waiting.clear();
    if (again) {
        Job rest;
        if (resumeCheck(done, m_checkDone, &rest))
            addCheck(m_queue, rest);
    }
    m_checkDone.clear();
    emit stateChanged(setId);
    next();
}

void Controller::onCheckWaiting(const QString &setId, bool waiting)
{
    if (!m_busy || m_current.kind != Job::Check || m_current.setId != setId || m_closing)
        return;
    m_state[setId].idleWait = waiting;
    sampleWait();   // starts or stops the samples of the wait
    emit stateChanged(setId);
    emit progressChanged(setId);
}

void Controller::requestCheck(const QString &id, const QStringList &only, bool force,
                              const QString &why)
{
    const BackupSet *s = m_config.find(id);
    if (!s || !driveConnected(s->driveUuid))
        return;
    if (force)
        touch(id);
    Job j = job(Job::Check, id, {}, only);
    j.force = force;
    j.why = why;
    const bool running = m_busy && m_current.kind == Job::Check && m_current.setId == id;
    if (running && !force)
        return;   // this check is running already
    // Some folders asked by the user while an automatic check of the category runs: it stops
    // (enqueue, preemptCheck) and goes on with what is left after them - they do not wait
    // for the folders it still has to walk. The whole category asked: the check running goes
    // on at full speed, the folders it does not cover follow it; so does a user's check
    // running (a second request is added after it, never restarts it).
    if (running && (m_current.force || only.isEmpty())) {
        if (!m_current.force) {
            m_current.force = true;
            m_engine->throttle().setMode(Throttle::Fast);
            m_state[id].userCheck = true;
            m_state[id].checkWhy = why;
        }
        QStringList rest;
        for (const QString &src : only.isEmpty() ? s->sources : only)
            if (s->sources.contains(src) && !m_current.onlySources.contains(src))
                rest << src;
        emit stateChanged(id);
        if (rest.isEmpty())
            return;
        j.onlySources = rest;
    }
    enqueue(j);
    emit stateChanged(id);
}

QStringList Controller::checkOrder(const QStringList &sources,
                                   const QHash<QString, QDateTime> &checkedAt)
{
    QStringList never, before;
    for (const QString &src : sources)
        (checkedAt.value(src).isValid() ? before : never) << src;
    std::stable_sort(before.begin(), before.end(), [&checkedAt](const QString &a, const QString &b) {
        return checkedAt.value(a) < checkedAt.value(b);
    });
    return never + before;
}

void Controller::orderAutoChecks(QList<Job> &queue, const QHash<QString, QDateTime> &touched,
                                 const QHash<QString, QDateTime> &oldest)
{
    QList<int> at;   // places of the automatic checks
    QList<Job> autos;
    for (int i = 0; i < queue.size(); ++i)
        if (queue[i].kind == Job::Check && !queue[i].force) {
            at << i;
            autos << queue[i];
        }
    auto before = [&](const Job &a, const Job &b) {
        const QDateTime ta = touched.value(a.setId), tb = touched.value(b.setId);
        if (ta.isValid() || tb.isValid())
            return ta.isValid() && (!tb.isValid() || ta > tb);   // the latest touched first
        const QDateTime oa = oldest.value(a.setId), ob = oldest.value(b.setId);
        if (!oa.isValid() || !ob.isValid())
            return !oa.isValid() && ob.isValid();   // never checked first
        return oa < ob;
    };
    std::stable_sort(autos.begin(), autos.end(), before);
    for (int k = 0; k < at.size(); ++k)
        queue[at[k]] = autos[k];
}

QStringList Controller::priorityFolders(const BackupSet &before, const BackupSet &after,
                                        QString *why)
{
    QStringList added, changed;
    const QStringList was = before.sourceLabels(), now = after.sourceLabels();
    for (int i = 0; i < after.sources.size(); ++i) {
        const QString &src = after.sources[i];
        const int k = before.sources.indexOf(src);
        if (k < 0) {
            added << src;
            continue;
        }
        const bool adoptWas = before.adoptFolders.contains(was.value(k), Qt::CaseInsensitive);
        const bool adoptNow = after.adoptFolders.contains(now.value(i), Qt::CaseInsensitive);
        if (was.value(k).compare(now.value(i), Qt::CaseInsensitive) != 0 || adoptWas != adoptNow)
            changed << src;
    }
    if (why) {
        const bool one = added.size() + changed.size() == 1;
        *why = !added.isEmpty() ? (one ? "ви щойно додали цю теку" : "ви щойно додали ці теки")
               : !changed.isEmpty() ? (one ? "ви щойно змінили цю теку" : "ви щойно змінили ці теки")
                                    : QString();
    }
    return added + changed;
}

void Controller::touch(const QString &id)
{
    if (!id.isEmpty())
        m_touched.insert(id, QDateTime::currentDateTime());
}

void Controller::noteViewed(const QString &id)
{
    touch(id);
}

QDateTime Controller::oldestCheck(const BackupSet &s) const
{
    QDateTime oldest;
    for (const QString &src : s.sources) {
        const std::optional<CheckCache::Entry> e = m_checks.entry(s.id, src);
        if (!e || !e->checkedAt.isValid())
            return {};   // never checked: first
        if (!oldest.isValid() || e->checkedAt < oldest)
            oldest = e->checkedAt;
    }
    return oldest;
}
