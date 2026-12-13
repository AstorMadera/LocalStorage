/*
 * LocalStorage - project folders backup to an external drive
 * File:    controller_verify.cpp
 * Author:  Astor
 * Created: 13.12.2026   Version: 1.0   Modified: 13.12.2026
 */
// Controller, «Перевірити копію» and «Виправити»: the Verify job (requestVerify, verifying,
// stopVerification when the user starts a sync, onVerified with noteVerification) and the
// Repair job (repair, endRepair, which asks for the sync of the repaired folders).
#include "controller.h"
#include "history.h"

bool Controller::requestVerify(const QString &id, bool deep, const QStringList &only,
                               QString *error)
{
    auto fail = [error](const QString &e) {
        if (error)
            *error = e;
        return false;
    };
    const BackupSet *s = m_config.find(id);
    if (!s)
        return fail("Немає такої категорії.");
    if (!driveConnected(s->driveUuid))
        return fail(QString("Диск «%1» не підключено.").arg(s->driveLabel));
    if (m_paused.contains(id)) {
        Job j = job(Job::Verify, id, {}, only);   // held: it starts when the category goes on
        j.deep = deep;
        m_held[id].add(j);
        emit stateChanged(id);
        return true;
    }
    if (m_busy && m_current.kind == Job::Verify && m_current.setId == id)
        return fail("Копію цієї категорії вже перевіряють. Дочекайтеся кінця перевірки або "
                    "скасуйте її.");
    for (Job &q : m_queue)
        if (q.kind == Job::Verify && q.setId == id) {
            // One verification waits per category: the wider and deeper of the two.
            q.deep |= deep;
            if (q.onlySources.isEmpty() || only.isEmpty())
                q.onlySources.clear();
            else
                for (const QString &src : only)
                    if (!q.onlySources.contains(src))
                        q.onlySources << src;
            emit stateChanged(id);
            return true;
        }
    Job j = job(Job::Verify, id, {}, only);
    j.deep = deep;
    enqueue(j);
    return true;
}

bool Controller::verifying(const QString &id) const
{
    if (m_busy && m_current.kind == Job::Verify && m_current.setId == id)
        return true;
    for (const Job &q : m_queue)
        if (q.kind == Job::Verify && q.setId == id)
            return true;
    return false;
}

bool Controller::repair(const RunResult &r, QString *error)
{
    auto fail = [error](const QString &e) {
        if (error)
            *error = e;
        return false;
    };
    const BackupSet *s = m_config.find(r.setId);
    if (!s)
        return fail("Цієї категорії вже немає.");
    const QStringList files = Verifier::problemFiles(r);
    if (files.isEmpty())
        return fail("У звіті перевірки немає файлів, які треба виправити.");
    if (!driveConnected(s->driveUuid))
        return fail(QString("Підключіть диск «%1».").arg(s->driveLabel));
    for (const Job &q : std::as_const(m_queue))
        if (q.kind == Job::Repair && q.setId == r.setId)
            return fail("Виправлення цієї категорії вже чекає в черзі.");
    Job j = job(Job::Repair, r.setId);
    j.files = files;
    m_queue.insert(queuePos(m_queue, j), j);
    preemptCheck(j);
    next();
    return true;
}

void Controller::endRepair(const QString &id, const Verifier::RepairResult &r)
{
    if (m_busy && m_current.kind == Job::Repair) {
        m_busy = false;
        if (!m_closing)
            emit busyChanged(false);
    }
    if (m_closing)
        return;
    if (!r.sources.isEmpty()) {
        // Entries of the repaired folders are gone: they have something to copy again.
        m_state[id].checkError.clear();
        for (const QString &src : r.sources)
            m_checks.forget(id, src);
        restamp(id, r.sources);
        saveChecksLater();
        SetState &st = m_state[id];
        st.repairPending = r.sources;
        st.verifyFixed = false;
        emit stateChanged(id);
        const BackupSet *s = m_config.find(id);
        // The usual sync of the folders concerned: the plan shows what is copied again.
        bool all = s && !s->sources.isEmpty();
        for (const QString &src : s ? s->sources : QStringList())
            all &= r.sources.contains(src);
        requestManual(id, all ? QStringList() : r.sources);
    }
    next();
    emit repaired(id, r);
}

void Controller::stopVerification(const QString &id)
{
    if (!m_busy || m_current.kind != Job::Verify || m_current.setId != id || m_verifyStopped)
        return;
    m_verifyStopped = true;
    stopJob();
    if (const BackupSet *s = m_config.find(id))
        emit notify(s->name,
                    "Перевірку копії зупинено, бо ви запустили синхронізацію цієї категорії. "
                    "Перевірте копію ще раз, коли синхронізація завершиться.",
                    false);
}

bool Controller::noteVerification(BackupSet &s, const RunResult &r)
{
    if (!r.verification() || !r.folders.isEmpty() || r.setId != s.id
        || (r.status != RunResult::Ok && r.status != RunResult::Partial))
        return false;
    s.lastVerified = r.finished;
    s.lastVerifyOk = r.damaged == 0 && r.missing == 0;
    s.lastVerifyDeep = r.kind == RunResult::VerifyFull;
    return true;
}

void Controller::onVerified(const RunResult &result)
{
    RunResult r = result;
    // Stopped for a pause: no result, not in the history; it starts over when it goes on.
    const bool forPause = m_stopForPause && m_busy && m_current.kind == Job::Verify
                          && m_current.setId == r.setId && r.status == RunResult::Cancelled;
    m_stopForPause = false;
    const Job ran = m_current;
    if (m_verifyStopped && r.status == RunResult::Cancelled)
        r.message = "Перевірку зупинено, бо запущено синхронізацію категорії. Список файлів копії "
                    "не змінено.";
    else if (forPause)
        r.message = "Перевірку копії призупинено. Після «Продовжити» вона почнеться спочатку.";
    m_verifyStopped = false;
    if (BackupSet *s = m_config.find(r.setId))
        if (noteVerification(*s, r))
            save();
    // In the history like a sync, so its report can be read and repaired from there.
    if (!forPause)
        History::append(r);
    // A full verification writes checksums into the manifest: the check results still hold.
    restamp(r.setId);

    SetState &st = m_state[r.setId];
    st.phase = isQueued(r.setId) ? SetState::Queued : SetState::Idle;
    st.stage = -1;
    st.folder.clear();
    st.waiting.clear();
    // Marks by subfolder, as after a sync: a sign where problems were found, a tick where none.
    clearMarks(r.setId, r.folders.isEmpty() ? QStringList() : r.folders + st.touched);
    for (const auto &e : r.errors)
        ++st.folderErrors[locate(r.setId, e).folder.toLower()];
    if (r.status == RunResult::Ok || r.status == RunResult::Partial) {
        QStringList done = st.touched;
        for (const QString &f : r.folders)
            if (!done.contains(f, Qt::CaseInsensitive))
                done << f;
        for (const QString &f : std::as_const(done))
            if (!f.isEmpty() && !st.folderErrors.contains(f.toLower()))
                st.folderDone << f;
    }
    if (r.folders.isEmpty())
        st.markKind.clear();   // the whole category: all marks are of this verification
    for (const QString &f : r.folders + st.touched)
        st.markKind.insert(f.toLower(), SetState::VerifyResult);
    st.markKind.insert(QString(), SetState::VerifyResult);
    st.touched.clear();
    // A new verification of the whole category says how the copy is now.
    if (r.folders.isEmpty() && (r.status == RunResult::Ok || r.status == RunResult::Partial)) {
        st.repairPending.clear();
        st.verifyFixed = false;
    }
    m_busy = false;
    emit busyChanged(false);
    emit stateChanged(r.setId);
    emit setsChanged();
    emit runFinished(r);
    if (r.status == RunResult::Failed)
        emit notify(r.setName, r.message, true);
    if (forPause)
        requestVerify(ran.setId, ran.deep, ran.onlySources, nullptr);
    next();
}
