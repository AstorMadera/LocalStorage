/*
 * LocalStorage - project folders backup to an external drive
 * File:    controller_queue.cpp
 * Author:  Astor
 * Created: 13.12.2026   Version: 1.0   Modified: 13.12.2026
 */
// Controller, the job queue: jobs and their order (queuePos), what waits (waits, covers,
// isQueued, isPending), adding jobs (enqueue) and starting the next one in the engine thread
// (next, setPhase), and the requests that put syncs in the queue (requestManual,
// startExecute, requestAuto) or stop the running job (cancel).
#include "controller.h"

bool Controller::isQueued(const QString &id) const
{
    for (const Job &j : m_queue)
        if (j.setId == id && j.kind != Job::Check && j.kind != Job::Move && j.kind != Job::Repair)
            return true;
    return false;
}

bool Controller::busyWith(const QString &id) const
{
    if (!m_busy || m_current.kind == Job::Check)
        return false;
    return m_current.setId == id || (m_current.kind == Job::Move && m_current.toId == id);
}

bool Controller::checkRuns(const QString &id) const
{
    return m_busy && m_current.kind == Job::Check && m_current.setId == id;
}

bool Controller::syncWaits(const QString &id) const
{
    for (const Job &j : m_queue)
        if (j.setId == id
            && (j.kind == Job::Prepare || j.kind == Job::Auto || j.kind == Job::Execute))
            return true;
    return false;
}

Controller::Job Controller::job(Job::Kind kind, const QString &setId, const Plan &plan,
                                const QStringList &only)
{
    Job j;
    j.kind = kind;
    j.setId = setId;
    j.plan = plan;
    j.onlySources = only;
    return j;
}

bool Controller::enqueue(const Job &j)
{
    if (j.kind == Job::Check) {
        addCheck(m_queue, j);
        preemptCheck(j);   // a user's check does not wait behind an automatic one
        next();
        return true;
    }
    // Folders of one category asked for one after another sync in one run.
    if (j.kind == Job::Prepare)
        for (Job &q : m_queue)
            if (q.setId == j.setId && q.kind == Job::Prepare) {
                if (q.onlySources.isEmpty())
                    return true;   // the whole category is synced anyway
                if (j.onlySources.isEmpty())
                    q.onlySources.clear();
                for (const QString &src : j.onlySources)
                    if (!q.onlySources.contains(src))
                        q.onlySources << src;
                emit stateChanged(j.setId);
                return true;
            }
    if (j.kind == Job::Execute) {
        // Every plan the user accepts runs (Execute jobs carry no onlySources: the rule below
        // would take any two for the same). A newer plan of the same folders waiting replaces
        // the older one: it was made later, from the copy as it is closer to now.
        for (Job &q : m_queue)
            if (q.setId == j.setId && q.kind == Job::Execute
                && q.plan.onlySources == j.plan.onlySources) {
                q = j;
                emit stateChanged(j.setId);
                next();
                return true;
            }
    } else {
        for (const Job &q : std::as_const(m_queue))
            if (q.setId == j.setId && q.kind == j.kind && q.onlySources == j.onlySources)
                return false;
        if (m_busy && m_current.setId == j.setId && m_current.kind == j.kind
            && m_current.onlySources == j.onlySources)
            return false;
    }
    m_queue.insert(queuePos(m_queue, j), j);
    // A check running yields: it goes on after this job.
    preemptCheck(j);
    // A category that is being synced stays so: the new job waits behind it.
    if (activeSetId() == j.setId && m_current.kind != Job::Check && m_current.kind != Job::Move)
        emit stateChanged(j.setId);
    else
        setPhase(j.setId, SetState::Queued);
    next();
    return true;
}

int Controller::queuePos(const QList<Job> &queue, const Job &j)
{
    auto before = [&j](const Job &q) {
        const Job::Kind k = q.kind;
        switch (j.kind) {
        case Job::Move:
            return k != Job::Move;
        case Job::Repair:
            return k != Job::Move && k != Job::Repair;
        case Job::Prepare:
        case Job::Auto:
        case Job::Execute:
            return k == Job::Verify || k == Job::Check;
        case Job::Verify:
            return k == Job::Check;
        case Job::Check:
            return j.force && k == Job::Check && !q.force;   // the user's before automatic ones
        }
        return false;
    };
    int pos = 0;
    while (pos < queue.size() && !before(queue[pos]))
        ++pos;
    return pos;
}

bool Controller::waits(const Job &j) const
{
    if (j.kind == Job::Verify && m_planFor.contains(j.setId))
        return true;
    // Folders labelled before the names used on the drive were read (fixLabelsNoIo): every
    // job of the category (a move: of either) waits until they are checked.
    if (m_unverified.contains(j.setId) || (j.kind == Job::Move && m_unverified.contains(j.toId)))
        return true;
    if (j.kind != Job::Auto && j.kind != Job::Execute && j.kind != Job::Verify
        && j.kind != Job::Repair)
        return false;
    const BackupSet *s = m_config.find(j.setId);
    return s && m_optimizing.contains(s->driveUuid);
}

bool Controller::covers(const Job &j, const QString &source)
{
    switch (j.kind) {
    case Job::Check:
    case Job::Move:
    case Job::Verify:
    case Job::Repair:
        return false;
    case Job::Auto:
        // Left out when it starts: folders paused (onlySources then: the others).
        return j.onlySources.isEmpty() || (!source.isEmpty() && j.onlySources.contains(source));
    case Job::Prepare:
        return j.onlySources.isEmpty() || (!source.isEmpty() && j.onlySources.contains(source));
    case Job::Execute:
        return j.plan.onlySources.isEmpty()
               || (!source.isEmpty() && j.plan.onlySources.contains(source));
    }
    return false;
}

bool Controller::isPending(const QString &id, const QString &source) const
{
    if (m_busy && m_current.setId == id && covers(m_current, source))
        return true;
    for (const Job &q : m_queue)
        if (q.setId == id && covers(q, source))
            return true;
    // A folder waiting to be moved is synced in its new category after the move.
    if (!source.isEmpty()) {
        if (m_busy && m_current.kind == Job::Move && m_current.setId == id
            && m_current.source == source)
            return true;
        for (const Job &q : m_queue)
            if (q.kind == Job::Move && q.setId == id && q.source == source)
                return true;
    }
    return false;
}

void Controller::next()
{
    if (m_closing || m_busy || m_queue.isEmpty())
        return;
    // Automatic checks: the category the user looks at or has changed first.
    if (m_queue.size() > 1) {
        QHash<QString, QDateTime> oldest;
        for (const Job &q : std::as_const(m_queue))
            if (q.kind == Job::Check && !q.force && !oldest.contains(q.setId))
                if (const BackupSet *s = m_config.find(q.setId))
                    oldest.insert(q.setId, oldestCheck(*s));
        orderAutoChecks(m_queue, m_touched, oldest);
    }
    int k = 0;
    while (k < m_queue.size() && waits(m_queue[k]))
        ++k;
    if (k == m_queue.size())
        return;   // all wait (a drive being optimized, labels being checked...)
    m_current = m_queue.takeAt(k);
    m_stopSince = QDateTime();   // not asked to stop (yet)
    m_skipped.clear();
    if (m_current.kind == Job::Move) {
        startMove();
        return;
    }
    const BackupSet *s = m_config.find(m_current.setId);
    if (!s) {
        next();
        return;
    }
    const BackupSet set = *s;
    const DriveInfo drive = findDrive(set.driveUuid);
    if (m_current.kind == Job::Execute && !planFits(set, m_current.plan, movingFolders(set.id))) {
        // The category changed while the plan waited (drive, folder on the drive, excludes,
        // folders): planned again instead.
        const Plan stale = m_current.plan;
        setPhase(set.id, isQueued(set.id) ? SetState::Queued : SetState::Idle);
        replan(set.id, stale);
        next();
        return;
    }
    if (m_current.kind == Job::Verify && !m_current.onlySources.isEmpty()) {
        // Folders gone from the category (moved, removed) while it waited are not verified.
        QStringList only;
        for (const QString &src : std::as_const(m_current.onlySources))
            if (set.sources.contains(src))
                only << src;
        if (only.isEmpty()) {
            setPhase(set.id, isQueued(set.id) ? SetState::Queued : SetState::Idle);
            next();
            return;
        }
        m_current.onlySources = only;
    }
    // Folders paused by the user are left out of syncs (a sync of them goes on when resumed).
    if ((m_current.kind == Job::Prepare || m_current.kind == Job::Auto)
        && !m_pausedFolders.value(set.id).isEmpty()) {
        QStringList skipped;
        const QStringList only = unpaused(set, m_current.onlySources,
                                          m_pausedFolders.value(set.id), &skipped);
        for (const QString &src : std::as_const(skipped))
            addHeldFolder(set.id, src);
        if (only.isEmpty()) {
            setPhase(set.id, isQueued(set.id) ? SetState::Queued : SetState::Idle);
            next();
            return;
        }
        m_current.onlySources = only;
        const QStringList labels = set.sourceLabels();
        for (const QString &src : std::as_const(skipped))
            m_skipped << labels.value(set.sources.indexOf(src));
    }
    if (!drive.isValid() && m_current.kind != Job::Prepare) {
        if (m_current.kind == Job::Repair) {
            Verifier::RepairResult rr;
            rr.error = QString("Диск «%1» не підключено.").arg(set.driveLabel);
            emit repaired(set.id, rr);
            next();
            return;
        }
        if (m_current.kind == Job::Verify)
            emit notify(set.name,
                        QString("Копію не перевірено: диск «%1» не підключено.")
                            .arg(set.driveLabel),
                        true);
        // Other jobs of the category may still wait (a sync asked meanwhile).
        setPhase(set.id, isQueued(set.id) ? SetState::Queued : SetState::Idle);
        next();
        return;
    }
    if (m_current.kind == Job::Check || m_current.kind == Job::Prepare
        || m_current.kind == Job::Auto || m_current.kind == Job::Execute) {
        // Results are signed with the category and manifest as the job sees them (a check,
        // a plan, the end of a sync: onFolderChecked, onPrepared, onFinished).
        refreshStamp(set.id);
        m_jobSet = set;
        m_jobStamp = m_stamp.value(set.id);
    }
    if (m_current.kind == Job::Check) {
        // Folders whose result is still fresh are not checked again (an automatic check).
        QStringList todo = foldersToCheck(set, m_current, checkTotals(set));
        if (!m_current.force) {
            // In the background: folders never checked first, then the oldest results.
            QHash<QString, QDateTime> at;
            for (const QString &src : std::as_const(todo))
                if (const auto e = m_checks.entry(set.id, src))
                    at.insert(src, e->checkedAt);
            todo = checkOrder(todo, at);
        }
        if (todo.isEmpty()) {
            emit stateChanged(set.id);
            next();
            return;
        }
        m_current.onlySources = todo;
        m_checkDone.clear();
        m_checkPreempted = false;
    }
    // The subfolders of this run, for the stages about all of them (Compare, Finish).
    {
        QStringList run;
        if (m_current.kind == Job::Execute) {
            run = m_current.plan.onlyFolders;
            if (run.isEmpty())
                for (const auto &o : std::as_const(m_current.plan.origins))
                    run << o.first;
        } else if (m_current.kind != Job::Repair) {
            const QStringList labels = set.sourceLabels();
            for (const QString &src : m_current.onlySources.isEmpty() ? set.sources
                                                                       : m_current.onlySources)
                if (const int i = set.sources.indexOf(src); i >= 0)
                    run << labels.value(i);
        }
        m_state[set.id].runFolders = run;
    }
    m_busy = true;
    emit busyChanged(true);
    Engine *e = m_engine;
    switch (m_current.kind) {
    case Job::Check: {
        setPhase(set.id, SetState::Checking);
        m_state[set.id].userCheck = m_current.force;
        m_state[set.id].checkWhy = m_current.why;
        m_state[set.id].idleWait = false;
        const Throttle::Mode mode =
            throttleFor(m_current, Throttle::Mode(m_config.options.checkMode));
        e->armJob();
        QMetaObject::invokeMethod(e, [e, set, drive, todo = m_current.onlySources, mode]() {
            e->checkFolders(set, drive, todo, mode);
        });
        break;
    }
    case Job::Prepare:
        setPhase(set.id, SetState::Preparing);
        e->armJob();
        QMetaObject::invokeMethod(e, [e, set, drive, only = m_current.onlySources]() {
            e->prepare(set, drive, only);
        });
        break;
    case Job::Auto:
        clearMarks(set.id, {});
        setPhase(set.id, SetState::Running);
        e->armJob();
        QMetaObject::invokeMethod(e, [e, set, drive, only = m_current.onlySources]() {
            e->runAuto(set, drive, only);
        });
        break;
    case Job::Execute: {
        clearMarks(set.id, m_current.plan.onlyFolders);
        setPhase(set.id, SetState::Running);
        const Plan plan = m_current.plan;
        e->armJob();
        QMetaObject::invokeMethod(e, [e, set, drive, plan]() {
            e->execute(set, drive, plan, false);
        });
        break;
    }
    case Job::Verify: {
        // The marks of the folders verified now show its result when it ends.
        QStringList folders;
        const QStringList labels = set.sourceLabels();
        for (const QString &src : std::as_const(m_current.onlySources))
            folders << labels.value(set.sources.indexOf(src));
        clearMarks(set.id, folders);
        setPhase(set.id, SetState::Verifying);
        e->armJob();
        QMetaObject::invokeMethod(e, [e, set, drive, deep = m_current.deep,
                                      only = m_current.onlySources]() {
            e->verify(set, drive, deep, only);
        });
        break;
    }
    case Job::Repair:
        // Only the manifest changes, in the engine thread like all writes to the drive.
        QMetaObject::invokeMethod(e, [this, set, drive, files = m_current.files]() {
            const Verifier::RepairResult rr = Verifier::repair(set, drive, files);
            QMetaObject::invokeMethod(this, [this, id = set.id, rr]() { endRepair(id, rr); });
        });
        break;
    case Job::Move:
        break;
    }
}

void Controller::setPhase(const QString &id, SetState::Phase p)
{
    SetState &st = m_state[id];
    st.phase = p;
    if (p == SetState::Running || p == SetState::Verifying) {
        st.done = st.total = st.files = st.filesTotal = 0;
        st.touched.clear();
    }
    st.stage = p == SetState::Checking || p == SetState::Preparing || p == SetState::Running
                   ? int(Progress::Scan)
               : p == SetState::Verifying ? int(Progress::Verify)
                                          : -1;
    st.folder.clear();
    st.waiting.clear();
    st.current.clear();
    emit stateChanged(id);
}

void Controller::requestManual(const QString &id, const QStringList &only)
{
    touch(id);   // its automatic checks go first afterwards
    if (m_paused.contains(id)) {
        // Held until the category goes on.
        Redo r;
        r.whole = only.isEmpty();
        r.only = only;
        m_held[id].redo.add(r);
        emit stateChanged(id);
        return;
    }
    // A folder paused is not synced: it is when it goes on. A folder already being synced or
    // waiting for it is not asked for again.
    QStringList todo;
    const QStringList paused = m_pausedFolders.value(id);
    for (const QString &src : only) {
        if (paused.contains(src))
            addHeldFolder(id, src);
        else if (!isPending(id, src))
            todo << src;
    }
    if (!only.isEmpty() && todo.isEmpty() && !paused.isEmpty())
        emit stateChanged(id);
    if (!only.isEmpty() && todo.isEmpty())
        return;
    if (only.isEmpty() && isPending(id))
        return;
    if (enqueue(job(Job::Prepare, id, {}, todo)))
        stopVerification(id);
}

void Controller::startExecute(const QString &id, const Plan &plan)
{
    const BackupSet *s = m_config.find(id);
    if (s && m_paused.contains(id)) {
        m_held[id].redo.add(redoOf(job(Job::Execute, id, plan)));   // planned anew on resume
        emit stateChanged(id);
        return;
    }
    if (s && !m_pausedFolders.value(id).isEmpty()) {
        // A folder paused since the plan was made: planned again without it.
        const QStringList labels = s->sourceLabels();
        bool touched = false;
        for (const QString &src : m_pausedFolders.value(id))
            touched |= touches(plan, labels.value(s->sources.indexOf(src)));
        if (touched) {
            askAgain(id, redoOf(job(Job::Execute, id, plan)));
            return;
        }
    }
    if (s && !planFits(*s, plan, movingFolders(id))) {
        replan(id, plan);
        return;
    }
    // The verification running stops only for a sync that really waits now.
    if (enqueue(job(Job::Execute, id, plan)))
        stopVerification(id);
}

void Controller::replan(const QString &id, const Plan &plan)
{
    const BackupSet *s = m_config.find(id);
    if (!s)
        return;
    // Prepared before one of its folders moved (or while it waits to): prepared again
    // without it; the folder itself is synced in its new category. Prepared before the
    // drive, the folder on the drive or the excludes changed: prepared again as it is now.
    QStringList only;
    for (const QString &src : plan.onlySources)
        if (s->sources.contains(src))
            only << src;
    for (Job &q : m_queue)
        if (q.kind == Job::Move && q.setId == id && !q.source.isEmpty()
            && (plan.onlySources.isEmpty() || plan.onlySources.contains(q.source)))
            q.syncAfter = true;
    QList<QPair<QString, QString>> elsewhere;   // (category, folder now there)
    for (const auto &o : plan.origins)
        if (!s->sources.contains(o.second))
            for (const BackupSet &other : m_config.sets)
                if (other.id != id && other.sources.contains(o.second))
                    elsewhere.append({other.id, o.second});
    const bool settings = plan.forCategory
                          && (plan.forDrive != s->driveUuid
                              || plan.forFolderOnDrive != s->folderOnDrive()
                              || plan.forExcludes != excludesKey(*s));
    const QString name = s->name;
    if (plan.onlySources.isEmpty() || !only.isEmpty())
        requestManual(id, only);
    for (const auto &e : std::as_const(elsewhere))
        requestManual(e.first, {e.second});
    emit notify(name,
                settings ? QString("Диск, тека на диску або винятки категорії змінилися, поки "
                                   "план чекав, тож його не виконано, а складено наново.")
                         : QString("Теки категорії змінилися (перенесено в іншу категорію або "
                                   "прибрано), поки план чекав, тож його складено наново."),
                false);
}

void Controller::requestAuto(const QString &id)
{
    const BackupSet *s = m_config.find(id);
    if (!s || !s->enabled || !driveConnected(s->driveUuid))
        return;
    if (m_paused.contains(id)) {
        m_held[id].redo.automatic = true;   // runs when the category goes on
        emit stateChanged(id);
        return;
    }
    enqueue(job(Job::Auto, id));
}

void Controller::cancel()
{
    // Cancelled by the user: not asked again after a move or a pause, a check not resumed.
    m_stopForMove = false;
    m_stopForPause = false;
    m_checkPreempted = false;
    stopJob();
}

// --- What runs now ---

QString Controller::jobLabel(const Job &j, const QVector<BackupSet> &sets)
{
    auto find = [&sets](const QString &id) -> const BackupSet * {
        for (const BackupSet &s : sets)
            if (s.id == id)
                return &s;
        return nullptr;
    };
    const BackupSet *s = find(j.setId);
    const QString name = s ? s->name : QString();
    // The folders a job is about (none: the whole category).
    QStringList folders;
    if (j.kind == Job::Execute) {
        folders = j.plan.onlyFolders;
    } else if (s) {
        const QStringList labels = s->sourceLabels();
        for (const QString &src : j.onlySources)
            if (const int i = s->sources.indexOf(src); i >= 0)
                folders << labels.value(i);
    }
    const QString in = folders.isEmpty() ? name : name + " → " + folders.join(", ");
    switch (j.kind) {
    case Job::Check:
        return (j.force ? "перевірка змін " : "фонова перевірка змін ") + in;
    case Job::Prepare:
    case Job::Auto:
    case Job::Execute:
        return "синхронізація " + in;
    case Job::Verify:
        return "перевірка копії " + in;
    case Job::Move: {
        const BackupSet *to = find(j.toId);
        return QString("перенесення %1: %2 → %3").arg(j.folder, name, to ? to->name : QString());
    }
    case Job::Repair:
        return "виправлення списку файлів копії " + name;
    }
    return in;
}

// The facts behind "the computer is busy", in steps of 5 so that activityChanged does not
// follow every small change; rounded towards what blocks (minIdleSecs is not reached yet, the
// limit of CPU or disk is passed), so a fact never looks below a limit it is blocked by.
static int idleStep(int secs)
{
    return secs < 0 ? -1 : secs / 5 * 5;
}

static int busyStep(int percent)
{
    return percent < 0 ? -1 : qMin(100, (percent + 4) / 5 * 5);
}

ActivityInfo::JobKind Controller::activityKind(const Job &j)
{
    switch (j.kind) {
    case Job::Check:
        return ActivityInfo::CheckJob;
    case Job::Prepare:
    case Job::Auto:
    case Job::Execute:
        return ActivityInfo::SyncJob;
    case Job::Verify:
        return ActivityInfo::VerifyJob;
    case Job::Move:
        return ActivityInfo::MoveJob;
    case Job::Repair:
        return ActivityInfo::RepairJob;
    }
    return ActivityInfo::NoJob;
}

ActivityInfo Controller::describeActivity(const ActivityInput &in)
{
    ActivityInfo a;
    for (const Job &q : in.queue)
        a.queue << jobLabel(q, in.sets);
    if (!in.queue.isEmpty()) {
        a.queuedKind = activityKind(in.queue.first());
        a.queuedBackground = in.queue.first().kind == Job::Check && !in.queue.first().force;
    }
    auto find = [&in](const QString &id) -> const BackupSet * {
        for (const BackupSet &s : in.sets)
            if (s.id == id)
                return &s;
        return nullptr;
    };
    if (in.busy) {
        const Job &j = in.running;
        const SetState &st = in.runningState;
        const BackupSet *s = find(j.setId);
        a.setId = j.setId;
        a.setName = s ? s->name : QString();
        a.folder = st.folder;
        a.folders = st.runFolders;
        a.filesDone = st.files;
        a.filesTotal = st.filesTotal;
        a.bytesDone = st.done;
        a.bytesTotal = st.total;
        a.currentFile = st.current;
        if (in.stopping) {
            // Today's «У черзі» with nothing else: the engine still ends what it was doing.
            a.kind = ActivityInfo::Stopping;
            a.reasons |= ActivityInfo::EngineFinishing;
            a.stopping = jobLabel(j, in.sets);
            a.stoppingKind = activityKind(j);
            a.stoppingBackground = j.kind == Job::Check && !j.force;
            a.stoppingSince = in.stoppingSince;
            return a;
        }
        switch (j.kind) {
        case Job::Check:
            a.background = !j.force;
            a.why = j.why;
            if (st.idleWait) {
                a.kind = ActivityInfo::Waiting;
                a.reasons |= ActivityInfo::ComputerBusy;
                a.blockers = in.blockers;
                const platform::SystemLoad &l = in.load;
                a.idleSecs = idleStep(l.userIdleSecs);
                // CPU of other programs, as platform::blockers() counts it.
                a.cpuPercent = busyStep(l.cpuPercent < 0 ? -1
                                        : l.ownCpuPercent >= 0
                                            ? qMax(0, l.cpuPercent - l.ownCpuPercent)
                                            : l.cpuPercent);
                a.diskPercent = busyStep(l.diskBusyPercent);
            } else {
                a.kind = ActivityInfo::Checking;
            }
            break;
        case Job::Prepare:
            a.kind = ActivityInfo::Preparing;
            break;
        case Job::Auto:
        case Job::Execute:
            a.kind = st.stage == Progress::Copy     ? ActivityInfo::Copying
                     : st.stage == Progress::Remove ? ActivityInfo::Removing
                     : st.stage == Progress::Finish ? ActivityInfo::Finishing
                                                    : ActivityInfo::Preparing;
            break;
        case Job::Verify:
            a.kind = st.stage == Progress::Finish ? ActivityInfo::VerifyFinishing
                                                  : ActivityInfo::Verifying;
            break;
        case Job::Move: {
            a.kind = ActivityInfo::Moving;
            a.folder = j.folder;
            a.folders.clear();
            const BackupSet *to = find(j.toId);
            a.target = to ? to->name : QString();
            break;
        }
        case Job::Repair:
            a.kind = ActivityInfo::Repairing;
            a.folders.clear();
            break;
        }
        return a;
    }
    // Nothing runs: why what waits does not start.
    auto driveName = [](const BackupSet &s) {
        return s.driveLabel.isEmpty() ? s.driveUuid : s.driveLabel;
    };
    for (const Job &q : in.queue) {
        const BackupSet *s = find(q.setId);
        if (!s)
            continue;
        if (a.setId.isEmpty()) {
            a.setId = s->id;
            a.setName = s->name;
        }
        // Each reason with the drive of the job it comes from.
        if (in.optimizing.contains(s->driveUuid)) {
            a.reasons |= ActivityInfo::DriveOptimizing;
            if (a.driveOptimizing.isEmpty())
                a.driveOptimizing = driveName(*s);
            a.drive = driveName(*s);
        } else if (!in.connected.contains(s->driveUuid)) {
            a.reasons |= ActivityInfo::DriveMissing;
            if (a.driveMissing.isEmpty())
                a.driveMissing = driveName(*s);
            if (a.drive.isEmpty())
                a.drive = driveName(*s);
        }
        if (q.kind == Job::Verify && in.planShown.contains(q.setId))
            a.reasons |= ActivityInfo::PlanShown;
    }
    if (!in.queue.isEmpty())
        a.kind = ActivityInfo::Queued;
    if (!in.heldSets.isEmpty() || !in.heldFolderSets.isEmpty()) {
        a.kind = ActivityInfo::Queued;   // held work waits too
        if (!in.heldSets.isEmpty()) {
            a.reasons |= ActivityInfo::CategoryPaused;
            a.pausedSets = int(in.heldSets.size());
        }
        if (!in.heldFolderSets.isEmpty())
            a.reasons |= ActivityInfo::FolderPaused;
        if (a.setId.isEmpty()) {
            const QString id = !in.heldSets.isEmpty() ? in.heldSets.first()
                                                      : in.heldFolderSets.first();
            if (const BackupSet *s = find(id)) {
                a.setId = s->id;
                a.setName = s->name;
            }
        }
    }
    if (a.kind == ActivityInfo::Idle && !in.optimizing.isEmpty()) {
        a.kind = ActivityInfo::Optimizing;
        for (const BackupSet &s : in.sets)
            if (s.driveUuid == in.optimizing.first()) {
                a.drive = driveName(s);
                break;
            }
        if (a.drive.isEmpty())
            a.drive = in.optimizing.first();
        a.driveOptimizing = a.drive;
    }
    if (a.kind == ActivityInfo::Idle)
        a.reasons |= ActivityInfo::NothingToDo;
    return a;
}

ActivityInfo Controller::activity() const
{
    ActivityInput in;
    in.busy = m_busy;
    if (m_busy) {
        in.running = m_current;
        in.runningState = state(m_current.setId);
        in.stopping = m_stopSince.isValid();
        in.stoppingSince = m_stopSince;
        if (m_current.kind == Job::Check) {
            in.blockers = m_engine->throttle().blockers();
            in.load = m_engine->throttle().lastLoad();
            in.load.diskBusyPercent = m_diskBusy;
        }
    }
    in.queue = m_queue;
    in.sets = m_config.sets;
    in.optimizing = m_optimizing.keys();
    for (const DriveInfo &d : volumes())
        if (d.marked())
            in.connected << d.uuid;
    for (const QString &id : m_paused)
        if (!m_held.value(id).empty())
            in.heldSets << id;
    in.heldSets.sort();
    for (auto it = m_heldFolders.cbegin(); it != m_heldFolders.cend(); ++it)
        if (!it.value().isEmpty() && !m_paused.contains(it.key()))
            in.heldFolderSets << it.key();
    in.heldFolderSets.sort();
    in.planShown = m_planFor;
    return describeActivity(in);
}

void Controller::stopAsked()
{
    if (m_busy && !m_stopSince.isValid())
        m_stopSince = QDateTime::currentDateTime();
    noteActivity();
}

void Controller::noteActivity()
{
    if (!m_closing && !m_activityTimer.isActive())
        m_activityTimer.start();
}

void Controller::stopJob()
{
    m_engine->requestStop();
    stopAsked();
}

void Controller::sampleWait()
{
    const bool waits = !m_closing && m_busy && m_current.kind == Job::Check
                       && m_state.value(m_current.setId).idleWait;
    if (!waits) {
        m_waitTimer.stop();
        m_waitDisk.clear();
        m_diskBusy = -1;
        return;
    }
    if (!m_waitTimer.isActive())
        m_waitTimer.start();
    const BackupSet *s = m_config.find(m_current.setId);
    const DriveInfo d = s ? findDrive(s->driveUuid) : DriveInfo();
    if (!d.isValid()) {
        m_waitDisk.clear();
        m_diskBusy = -1;
    } else if (d.root != m_waitDisk) {
        // The first sample of this wait only starts the measurement: the one before may be
        // long ago, over this program's own work.
        m_waitDisk = d.root;
        platform::diskBusyPercent(d.root);
        m_diskBusy = -1;
    } else {
        m_diskBusy = platform::diskBusyPercent(d.root);
    }
    noteActivity();
}
