/*
 * LocalStorage - project folders backup to an external drive
 * File:    controller_pause.cpp
 * Author:  Astor
 * Created: 13.12.2026   Version: 1.0   Modified: 13.12.2026
 */
// Controller, pauses of a category or of some of its folders (this session only): the work
// held (Hold, holdQueued), whether the running job stops for a pause (stopsForPause), the
// folders a sync still does (unpaused), and pauseSet, resume, pauseFolders, resumeFolders.
#include "controller.h"

void Controller::Hold::add(const Job &j)
{
    if (j.kind != Job::Verify) {
        redo.add(redoOf(j));
        return;
    }
    if (!verify) {
        verify = true;
        deep = j.deep;
        verifyOnly = j.onlySources;
        return;
    }
    deep |= j.deep;
    if (verifyOnly.isEmpty() || j.onlySources.isEmpty())
        verifyOnly.clear();
    else
        for (const QString &src : j.onlySources)
            if (!verifyOnly.contains(src))
                verifyOnly << src;
}

void Controller::Hold::add(const Hold &h)
{
    redo.add(h.redo);
    if (h.verify) {
        Job v;
        v.kind = Job::Verify;
        v.deep = h.deep;
        v.onlySources = h.verifyOnly;
        add(v);
    }
}

Controller::Hold Controller::holdQueued(QList<Job> &queue, const QString &setId)
{
    Hold h;
    for (int i = 0; i < queue.size();) {
        const Job &q = queue[i];
        if (q.setId == setId
            && (q.kind == Job::Prepare || q.kind == Job::Auto || q.kind == Job::Execute
                || q.kind == Job::Verify)) {
            h.add(q);
            queue.removeAt(i);
        } else {
            ++i;
        }
    }
    return h;
}

bool Controller::stopsForPause(const Job &running, int stage, const QString &setId,
                               const QStringList &sources)
{
    if (running.setId != setId || stage == int(Progress::Finish))
        return false;
    switch (running.kind) {
    case Job::Prepare:
    case Job::Auto:
    case Job::Execute:
        if (sources.isEmpty())
            return true;
        for (const QString &src : sources)
            if (covers(running, src))
                return true;
        return false;
    case Job::Verify:
        return sources.isEmpty();   // a folder pause leaves verifications alone
    case Job::Check:
    case Job::Move:
    case Job::Repair:
        break;
    }
    return false;
}

QStringList Controller::unpaused(const BackupSet &s, const QStringList &only,
                                 const QStringList &paused, QStringList *skipped)
{
    QStringList out;
    for (const QString &src : only.isEmpty() ? s.sources : only) {
        if (!paused.contains(src))
            out << src;
        else if (skipped && s.sources.contains(src))
            *skipped << src;
    }
    return out;
}

QString Controller::busyWhat(Job::Kind k)
{
    switch (k) {
    case Job::Check:
        return "перевірка змін";
    case Job::Prepare:
        return "підготовка синхронізації";
    case Job::Auto:
    case Job::Execute:
        return "синхронізація";
    case Job::Move:
        return "перенесення теки в іншу категорію";
    case Job::Verify:
        return "перевірка копії";
    case Job::Repair:
        return "виправлення списку файлів копії";
    }
    return "робота з диском";
}

void Controller::addHeldFolder(const QString &id, const QString &source)
{
    QStringList &l = m_heldFolders[id];
    if (!l.contains(source))
        l << source;
}

void Controller::prunePauses(const QString &id)
{
    const BackupSet *s = m_config.find(id);
    for (QHash<QString, QStringList> *h : {&m_pausedFolders, &m_heldFolders}) {
        if (!h->contains(id))
            continue;
        QStringList &l = (*h)[id];
        for (int i = l.size() - 1; i >= 0; --i)
            if (!s || !s->sources.contains(l[i]))
                l.removeAt(i);
        if (l.isEmpty())
            h->remove(id);
    }
}

void Controller::pauseSet(const QString &id)
{
    if (!m_config.find(id) || m_paused.contains(id))
        return;
    m_paused.insert(id);
    m_held[id].add(holdQueued(m_queue, id));
    // Its sync or verification running stops at a file boundary; what it did not do is held
    // when it has stopped (onPrepared, onFinished, onVerified). Never waited for here.
    if (m_busy && stopsForPause(m_current, m_state.value(m_current.setId).stage, id, {})) {
        m_stopForPause = true;
        stopJob();
    }
    if (m_state.value(id).phase == SetState::Queued && !isQueued(id))
        setPhase(id, SetState::Idle);
    emit stateChanged(id);
}

void Controller::resume(const QString &id)
{
    if (!m_paused.remove(id))
        return;
    const Hold h = m_held.take(id);
    // Through the usual requests: planned anew, paused folders still left out.
    askAgain(id, h.redo);
    if (h.verify)
        requestVerify(id, h.deep, h.verifyOnly, nullptr);
    emit stateChanged(id);
}

void Controller::pauseFolders(const QString &id, const QStringList &sources)
{
    const BackupSet *s = m_config.find(id);
    if (!s)
        return;
    const QStringList labels = s->sourceLabels();
    Redo redo;
    bool stop = false;
    for (const QString &src : sources) {
        const int i = s->sources.indexOf(src);
        if (i < 0 || m_pausedFolders.value(id).contains(src))
            continue;
        m_pausedFolders[id] << src;
        // Left out of the syncs waiting; a prebuilt plan with it is planned again without it.
        if (dropFromQueue(m_queue, id, src, labels[i], &redo))
            addHeldFolder(id, src);
        if (m_busy && stopsForPause(m_current, m_state.value(id).stage, id, {src})) {
            stop = true;
            addHeldFolder(id, src);
        }
    }
    if (stop) {
        // The run stops at a file boundary and is asked again for its other folders.
        m_stopForPause = true;
        stopJob();
    }
    if (m_state.value(id).phase == SetState::Queued && !isQueued(id))
        setPhase(id, SetState::Idle);
    askAgain(id, redo);
    emit stateChanged(id);
}

void Controller::resumeFolders(const QString &id, const QStringList &sources)
{
    QStringList again;
    for (const QString &src : sources) {
        if (!m_pausedFolders.contains(id) || m_pausedFolders[id].removeAll(src) == 0)
            continue;
        if (m_heldFolders.contains(id) && m_heldFolders[id].removeAll(src) > 0)
            again << src;
    }
    prunePauses(id);
    if (!again.isEmpty())
        requestManual(id, again);   // held again if the category itself is paused
    emit stateChanged(id);
}
