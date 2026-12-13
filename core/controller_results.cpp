/*
 * LocalStorage - project folders backup to an external drive
 * File:    controller_results.cpp
 * Author:  Astor
 * Created: 13.12.2026   Version: 1.0   Modified: 13.12.2026
 */
// Controller, ends of syncs: what the engine reports back for a Prepare, Auto or Execute
// job - the plan (onPrepared), progress (onProgress) and the result (onFinished: category
// fields, history, report, marks by subfolder, check cache, notices) - and the result marks
// themselves (clearMarks).
#include "controller.h"
#include "format.h"
#include "history.h"

void Controller::clearMarks(const QString &id, const QStringList &folders)
{
    SetState &st = m_state[id];
    if (folders.isEmpty()) {
        st.folderErrors.clear();
        st.folderDone.clear();
        return;
    }
    for (const QString &f : folders) {
        st.folderErrors.remove(f.toLower());
        st.folderDone.removeAll(f);
    }
    st.folderErrors.remove(QString());
}

void Controller::onPrepared(const QString &id, const Plan &plan, const Verdict &v)
{
    if ((m_stopForMove || m_stopForPause) && m_busy && m_current.kind == Job::Prepare
        && m_current.setId == id) {
        // Stopped for a move or a pause (or done just before): no plan is shown. It is
        // prepared again after the move, or held while the category is paused.
        const bool forMove = m_stopForMove;
        m_stopForMove = false;
        m_stopForPause = false;
        const Job stopped = m_current;
        if (forMove)
            stoppedJob(m_current);
        SetState &st = m_state[id];
        st.phase = isQueued(id) ? SetState::Queued : SetState::Idle;
        st.stage = -1;
        st.folder.clear();
        st.waiting.clear();
        m_busy = false;
        emit busyChanged(false);
        emit stateChanged(id);
        if (forMove) {
            if (const BackupSet *s = m_config.find(id))
                notifyStopped(id, s->name);
        } else {
            askAgain(id, redoOf(stopped));
        }
        next();
        return;
    }
    // The plan is also a check of its folders.
    SetState &st = m_state[id];
    const bool cancelled = plan.error == Engine::cancelledError();
    if (!cancelled) {
        st.checkError = plan.error;
        if (plan.valid() && plan.onlySources.isEmpty())
            st.orphans = Engine::orphans(plan, m_jobSet);
        if (m_jobSet.id == id
            && !notePlan(m_checks, m_jobSet, plan, m_jobStamp, QDateTime::currentDateTime())
                    .isEmpty())
            saveChecksLater();
    }
    st.phase = isQueued(id) ? SetState::Queued : SetState::Idle;
    st.stage = -1;
    st.folder.clear();
    st.waiting.clear();
    m_busy = false;
    emit busyChanged(false);
    emit stateChanged(id);
    // While its plan is handed out (and maybe looked at), a verification of the category does
    // not start: a sync accepted now goes first, without stopping it half-way.
    Plan shown = plan;
    shown.pausedFolders = m_skipped;
    // What it was made for: it is not executed once that changes (planFits).
    if (m_jobSet.id == id)
        recordPlanFor(shown, m_jobSet);
    m_planFor << id;
    next();
    emit planReady(id, shown, v);
    m_planFor.removeOne(id);
    next();
}

void Controller::onProgress(const QString &id, const Progress &p)
{
    SetState &st = m_state[id];
    if (st.phase == SetState::Idle || st.phase == SetState::Queued)
        return;   // a late report of a job that has finished
    if (st.stage != int(p.stage)) {
        st.stage = int(p.stage);
        st.waiting.clear();
    }
    if (!p.work.isEmpty()) {
        st.waiting = p.work;
        for (const QString &f : p.work)
            if (!st.touched.contains(f, Qt::CaseInsensitive))
                st.touched << f;
    }
    st.waiting.removeAll(p.folder);   // its turn has come
    st.folder = p.folder;
    st.done = p.done;
    st.total = p.total;
    st.files = p.files;
    st.filesTotal = p.filesTotal;
    st.current = p.current;
    emit progressChanged(id);
}

void Controller::onFinished(const RunResult &r)
{
    // A run stopped for a move or a pause is no result: not in the history, no notice; it is
    // asked again after the move, or held while paused (planned anew when it goes on).
    const bool stopped = (m_stopForMove || m_stopForPause) && m_busy
                         && m_current.setId == r.setId && stoppedForMove(r);
    const bool forMove = stopped && m_stopForMove;
    const bool forPause = stopped && !forMove;
    m_stopForMove = false;
    m_stopForPause = false;
    const Job ran = m_current;
    if (forMove)
        stoppedJob(m_current);
    if (BackupSet *s = m_config.find(r.setId)) {
        for (const QString &f : r.adopted)
            s->adoptFolders.removeAll(f);
        // A run of one folder says nothing about the whole category. An automatic run is the
        // scheduled one even when paused folders were left out of it: else the schedule would
        // ask for it again and again.
        if ((r.folder.isEmpty() || ran.kind == Job::Auto) && !stopped) {
            s->lastRun = r.finished;
            s->lastStatus = History::statusKey(r.status);
            if (r.status == RunResult::Ok || r.status == RunResult::Nothing
                || r.status == RunResult::Partial)
                s->lastSuccess = r.finished;
        }
        save();
    }
    if (!stopped)
        History::append(r);

    SetState &st = m_state[r.setId];
    st.phase = isQueued(r.setId) ? SetState::Queued : SetState::Idle;
    st.stage = -1;
    st.folder.clear();
    st.waiting.clear();
    // Marks by subfolder: errors where they happened, a tick where all went well. A run of
    // some folders changes the marks of those only.
    clearMarks(r.setId, r.folders.isEmpty() ? QStringList() : r.folders + st.touched);
    for (const auto &e : r.errors)
        ++st.folderErrors[locate(r.setId, e).folder.toLower()];
    if (r.status != RunResult::Cancelled && r.status != RunResult::Failed
        && r.status != RunResult::Stopped) {
        QStringList done = st.touched;
        for (const QString &f : r.folders)
            if (!done.contains(f, Qt::CaseInsensitive))
                done << f;
        for (const QString &f : std::as_const(done))
            if (!f.isEmpty() && !st.folderErrors.contains(f.toLower()))
                st.folderDone << f;
    }
    // What the marks are about (tooltips): this sync, for its folders and the category.
    if (r.folders.isEmpty())
        st.markKind.clear();
    for (const QString &f : r.folders + r.synced + st.touched)
        st.markKind.insert(f.toLower(), SetState::SyncResult);
    st.markKind.insert(QString(), SetState::SyncResult);
    st.touched.clear();
    // The check results: folders synced fully have nothing pending now, those synced in part
    // are checked again; the other folders keep theirs (the manifest changed under them only
    // by this run). No rescan of the whole category without a command.
    st.checkError.clear();
    if (const BackupSet *s = m_config.find(r.setId)) {
        // Signed with the category as the run saw it (its excludes, drive, subfolders): an
        // edit made while it ran must not look freshly checked.
        const bool snap = m_jobSet.id == r.setId
                          && (ran.kind == Job::Auto || ran.kind == Job::Execute);
        const BackupSet &as = snap ? m_jobSet : *s;
        const ManifestStamp before = snap ? m_jobStamp : m_stamp.value(r.setId);
        refreshStamp(r.setId);
        const ManifestStamp after = m_stamp.value(r.setId);
        const QStringList handled = noteRun(m_checks, as, r, st.folderErrors, after);
        resign(m_checks, as, before, after, handled);
        saveChecksLater();
        if (r.folder.isEmpty() && (r.status == RunResult::Ok || r.status == RunResult::Nothing))
            st.orphans = 0;
        // After «Виправити»: the repaired folders synced without errors.
        if (!st.repairPending.isEmpty() && !stopped
            && (r.status == RunResult::Ok || r.status == RunResult::Nothing
                || r.status == RunResult::Partial)) {
            for (const QString &label : r.synced)
                if (!st.folderErrors.contains(label.toLower()))
                    st.repairPending.removeAll(sourceOf(*s, label));
            if (st.repairPending.isEmpty())
                st.verifyFixed = true;
        }
    }
    m_busy = false;
    emit busyChanged(false);
    emit stateChanged(r.setId);
    emit setsChanged();
    emit runFinished(r);

    const bool bad = r.status == RunResult::Failed || r.status == RunResult::Stopped
                     || r.status == RunResult::Partial;
    if (forMove) {
        notifyStopped(r.setId, r.setName);
    } else if (!forPause && (r.automatic || bad)) {
        QString text;
        if (r.status == RunResult::Ok) {
            text = QString("Скопійовано %1 (%2) за %3.")
                       .arg(fmt::files(r.copied), fmt::size(r.bytes),
                            fmt::duration(r.started.msecsTo(r.finished)));
            if (r.versionsSaved > 0)
                text += QString(" Збережено попередніх версій: %1.").arg(r.versionsSaved);
        } else if (r.status == RunResult::Nothing)
            text = "Змін немає, копія актуальна.";
        else
            text = r.message;
        if (r.automatic && !m_skipped.isEmpty())
            text += QString(" На паузі, пропущено: %1.").arg(m_skipped.join(", "));
        if (r.status != RunResult::Nothing || !r.automatic)
            emit notify(r.setName, text, bad);
    }
    if (forPause)
        askAgain(r.setId, redoOf(ran));
    next();
}
