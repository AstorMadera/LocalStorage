/*
 * LocalStorage - project folders backup to an external drive
 * File:    controller.cpp
 * Author:  Astor
 * Created: 04.12.2026   Version: 1.1   Modified: 04.12.2026
 */
// Controller (declared in controller.h), part 1 of 8: construction and shutdown of the
// engine thread, init, the categories and options (add, update, remove, save), the state
// shown in the UI (state()), drive events and the schedule (onDriveAppeared, tick). The
// other member functions live in controller_*.cpp by topic: queue, results, checks, moves,
// verify, drives, pause.
#include "controller.h"
#include "format.h"
#include "platform.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QUuid>

Controller::Controller(QObject *parent)
    : QObject(parent), m_checks(QDir(Config::dataDir()).filePath("checks.json"))
{
    m_engine = new Engine;
    m_engine->moveToThread(&m_thread);
    connect(&m_thread, &QThread::finished, m_engine, &QObject::deleteLater);
    connect(m_engine, &Engine::folderChecked, this, &Controller::onFolderChecked);
    connect(m_engine, &Engine::checkFinished, this, &Controller::onCheckFinished);
    connect(m_engine, &Engine::checkWaiting, this, &Controller::onCheckWaiting);
    connect(m_engine, &Engine::prepared, this, &Controller::onPrepared);
    connect(m_engine, &Engine::progress, this, &Controller::onProgress);
    connect(m_engine, &Engine::finished, this, &Controller::onFinished);
    connect(m_engine, &Engine::verified, this, &Controller::onVerified);
    m_thread.setObjectName("LocalStorage engine");
    m_thread.start();

    connect(&m_drives, &DriveWatcher::driveAppeared, this, &Controller::onDriveAppeared);
    connect(&m_drives, &DriveWatcher::driveRemoved, this, [this](const QString &uuid) {
        // Collected first: a slot may change the categories while they are told.
        QStringList ids;
        for (const BackupSet &s : std::as_const(m_config.sets))
            if (s.driveUuid == uuid) {
                m_stamp.remove(s.id);   // no result is fresh without the drive
                ids << s.id;
            }
        for (auto it = m_reserved.begin(); it != m_reserved.end();)
            it = it.key().startsWith(uuid + '|') ? m_reserved.erase(it) : std::next(it);
        for (const QString &id : std::as_const(ids))
            emit stateChanged(id);
    });
    m_setCopyTimer.setSingleShot(true);
    m_setCopyTimer.setInterval(200);
    connect(&m_setCopyTimer, &QTimer::timeout, this, &Controller::flushSetCopies);
    m_saveRetry.setSingleShot(true);
    m_saveRetry.setInterval(15000);
    connect(&m_saveRetry, &QTimer::timeout, this, &Controller::save);
    m_checkSave.setSingleShot(true);
    m_checkSave.setInterval(5000);
    connect(&m_checkSave, &QTimer::timeout, this, [this]() {
        if (m_checks.isDirty() && !m_checks.save())
            qWarning().noquote() << "check results not saved:" << m_checks.filePath();
    });
    connect(&m_drives, &DriveWatcher::volumesChanged, this, &Controller::drivesChanged);
    // activityChanged: whenever the answer of activity() may have changed, at most ~10/s.
    m_activityTimer.setSingleShot(true);
    m_activityTimer.setInterval(100);
    connect(&m_activityTimer, &QTimer::timeout, this, [this]() {
        const ActivityInfo now = activity();
        if (now != m_lastActivity) {
            m_lastActivity = now;
            emit activityChanged();
        }
    });
    connect(this, &Controller::setsChanged, this, &Controller::noteActivity);
    connect(this, &Controller::drivesChanged, this, &Controller::noteActivity);
    connect(this, &Controller::busyChanged, this, &Controller::noteActivity);
    connect(this, &Controller::stateChanged, this, &Controller::noteActivity);
    connect(this, &Controller::progressChanged, this, &Controller::noteActivity);
    m_waitTimer.setInterval(1000);
    connect(&m_waitTimer, &QTimer::timeout, this, &Controller::sampleWait);
    // A background check starts or stops waiting for the computer, or waits for other reasons.
    m_engine->throttle().setBlockersCallback([this](platform::Blockers) {
        QMetaObject::invokeMethod(this, [this]() { noteActivity(); }, Qt::QueuedConnection);
    });
    connect(&m_timer, &QTimer::timeout, this, &Controller::tick);
    connect(&m_optimizeTimer, &QTimer::timeout, this, [this]() {
        bool ended = false;
        for (auto it = m_optimizing.begin(); it != m_optimizing.end();) {
            if (platform::processRunning(it.value())) {
                ++it;
                continue;
            }
            const DriveInfo done = findDrive(it.key());
            emit notify("Оптимізація диска",
                        QString("Оптимізацію диска «%1» завершено. Синхронізації, що чекали, "
                                "продовжуються.")
                            .arg(done.label.isEmpty() ? it.key() : done.label),
                        false);
            it = m_optimizing.erase(it);
            ended = true;
        }
        if (!ended)
            return;
        if (m_optimizing.isEmpty())
            m_optimizeTimer.stop();
        for (const QString &id : setIds())
            emit stateChanged(id);
        m_drives.refresh();
        emit drivesChanged();
        next();
    });
}

Controller::~Controller()
{
    m_closing = true;
    m_waitTimer.stop();
    m_engine->requestStop();   // at normal priority: waited for below
    m_thread.quit();
    m_thread.wait();
    // A move that ended meanwhile: the categories are updated and saved as on the drive.
    QCoreApplication::sendPostedEvents(this, QEvent::MetaCall);
    // Check results reported until the end are kept for the next start.
    if (m_checks.isDirty())
        m_checks.save();
    // Settings a save failed for: a last try.
    if (m_saveFailed && !m_config.save())
        qWarning() << "settings not saved at the end";
}

bool Controller::init(QString *error)
{
    const bool ok = m_config.load(error);
    // This computer's id: Windows' own (the same after a reinstall or with the settings lost).
    // An id it had before (random, versions before 0.20) stays its alias: the categories and
    // copies written under it are still its own.
    AppOptions &o = m_config.options;
    const QString stable = Config::stableComputerId();
    const QString before = o.computerId;
    if (!stable.isEmpty() && o.computerId.compare(stable, Qt::CaseInsensitive) != 0) {
        if (!o.computerId.isEmpty() && !o.computerAliases.contains(o.computerId, Qt::CaseInsensitive))
            o.computerAliases << o.computerId;
        o.computerId = stable;
    } else if (o.computerId.isEmpty()) {
        o.computerId = QUuid::createUuid().toString(QUuid::WithoutBraces);
    }
    if (ok && o.computerId != before)
        m_config.save();
    marker::setThisComputer(o.computerId, o.computerName, o.computerAliases);
    // The queue of the run report sender of versions before 0.19 (removed): never sent now.
    QFile::remove(QDir(Config::dataDir()).filePath("pending_reports.jsonl"));
    // Check results of the last session; results of folders gone since are dropped.
    if (!m_checks.load())
        qWarning().noquote() << "check results unreadable, checked anew:" << m_checks.filePath();
    pruneChecks();
    m_uptime.start();
    m_drives.start(2000);
    m_timer.start(30 * 1000);
    return ok;
}

QVector<DriveInfo> Controller::markedDrives() const
{
    QVector<DriveInfo> out;
    for (const DriveInfo &d : volumes())
        if (d.marked())
            out << d;
    return out;
}

void Controller::save()
{
    QString err;
    if (m_config.save(&err)) {
        if (m_saveFailed)
            qInfo() << "settings saved again";
        m_saveFailed = false;
        m_saveRetry.stop();
        return;
    }
    qWarning().noquote() << "settings not saved:" << err;
    const bool first = !m_saveFailed;
    m_saveFailed = true;
    if (!m_closing)
        m_saveRetry.start();
    if (first)
        emit notify("Не вдалося зберегти налаштування",
                    err + "\nПрограма спробує ще раз за кілька секунд.", true);
}

QStringList Controller::setIds() const
{
    QStringList ids;
    for (const BackupSet &s : m_config.sets)
        ids << s.id;
    return ids;
}

QString Controller::addSet(BackupSet s)
{
    if (s.id.isEmpty())
        s.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    const DriveInfo d = driveFor(s);
    const QStringList before = s.labels.keys();
    fixLabelsNoIo(s, before, d.isValid());
    m_config.sets << s;
    if (d.isValid())
        scheduleSetCopy(s.id, true);
    save();
    emit setsChanged();
    emit stateChanged(s.id);   // checked when asked or with the first sync
    return s.id;
}

// A list edited from `before` to `edited`, applied to `current`: what the edit removed goes,
// what it added comes (once). Unchanged meanwhile: the edited list as it is (its order).
static QStringList mergeList(const QStringList &current, const QStringList &before,
                             const QStringList &edited, Qt::CaseSensitivity cs)
{
    if (current == before)
        return edited;
    QStringList out = current;
    for (const QString &x : before)
        if (!edited.contains(x, cs))
            for (int i = out.size() - 1; i >= 0; --i)
                if (out[i].compare(x, cs) == 0)
                    out.removeAt(i);
    for (const QString &x : edited)
        if (!before.contains(x, cs) && !out.contains(x, cs))
            out << x;
    return out;
}

BackupSet Controller::mergeEdit(const BackupSet &current, const BackupSet &before,
                                const BackupSet &edited)
{
    BackupSet s = current;
    auto take = [](auto &field, const auto &was, const auto &now) {
        if (now != was)
            field = now;
    };
    take(s.name, before.name, edited.name);
    if (edited.driveUuid != before.driveUuid) {
        s.driveUuid = edited.driveUuid;
        s.driveLabel = edited.driveLabel;
    } else {
        take(s.driveLabel, before.driveLabel, edited.driveLabel);
    }
    take(s.targetDir, before.targetDir, edited.targetDir);
    take(s.mode, before.mode, edited.mode);
    take(s.period, before.period, edited.period);
    take(s.at, before.at, edited.at);
    take(s.weekday, before.weekday, edited.weekday);
    take(s.everyHours, before.everyHours, edited.everyHours);
    take(s.enabled, before.enabled, edited.enabled);
    take(s.verify, before.verify, edited.verify);
    take(s.keepDeleted, before.keepDeleted, edited.keepDeleted);
    take(s.keepVersions, before.keepVersions, edited.keepVersions);
    // Paths on this computer: one folder whatever the case of its letters.
    s.sources = mergeList(current.sources, before.sources, edited.sources, Qt::CaseInsensitive);
    s.excludes = mergeList(current.excludes, before.excludes, edited.excludes, Qt::CaseSensitive);
    s.keptFolders = mergeList(current.keptFolders, before.keptFolders, edited.keptFolders,
                              Qt::CaseInsensitive);
    s.adoptFolders = mergeList(current.adoptFolders, before.adoptFolders, edited.adoptFolders,
                               Qt::CaseInsensitive);
    for (auto it = edited.labels.cbegin(); it != edited.labels.cend(); ++it)
        if (!before.labels.contains(it.key()) || before.labels.value(it.key()) != it.value())
            s.labels.insert(it.key(), it.value());
    for (auto it = before.labels.cbegin(); it != before.labels.cend(); ++it)
        if (!edited.labels.contains(it.key()))
            s.labels.remove(it.key());
    return s;
}

bool Controller::updateSet(const BackupSet &edited, const BackupSet &before, QString *error)
{
    BackupSet *cur = m_config.find(before.id);
    if (!cur) {
        if (error)
            *error = QString("Категорію «%1» тим часом видалено - зміни не збережено.")
                         .arg(before.name);
        return false;
    }
    const QString id = cur->id;
    const BackupSet was = *cur;
    const QStringList &adoptWas = was.adoptFolders;
    *cur = mergeEdit(*cur, before, edited);
    const DriveInfo d = driveFor(*cur);
    // Labels from the names other computers use on the drive as last read (no drive access
    // here: the window must not wait for a slow drive); checked against the drive itself in
    // the engine thread when that was never read (scheduleSetCopy).
    fixLabelsNoIo(*cur, was.labels.keys(), d.isValid());
    // A subfolder the edit asked to take over whose folder has left the category meanwhile
    // (moved, removed): nothing to take over.
    const QStringList labels = cur->sourceLabels();
    for (int i = cur->adoptFolders.size() - 1; i >= 0; --i)
        if (!adoptWas.contains(cur->adoptFolders[i], Qt::CaseInsensitive)
            && !labels.contains(cur->adoptFolders[i], Qt::CaseInsensitive))
            cur->adoptFolders.removeAt(i);
    // Folders the user has just added or changed are checked at once, ahead of the automatic
    // checks: their rows show real numbers instead of waiting for the background pass.
    QString why;
    const QStringList first = priorityFolders(was, *cur, &why);
    // Other computers see the folder names taken as soon as the drive meets them: written in
    // the engine thread, after the job running (whose own write, of an older copy, it follows).
    if (d.isValid())
        scheduleSetCopy(id, true);
    save();
    emit setsChanged();
    // No rescan of the whole category: a folder whose result no longer holds (excludes,
    // subfolder, drive changed) is stale by its signature; the others stay as they are.
    m_state[id].checkError.clear();
    refreshStamp(id);
    pruneChecks();
    prunePauses(id);
    emit stateChanged(id);
    touch(id);
    if (!first.isEmpty())
        requestCheck(id, first, true, why);   // nothing without the drive
    return true;
}

void Controller::removeSet(const QString &id)
{
    QString driveUuid;
    for (int i = 0; i < m_config.sets.size(); ++i)
        if (m_config.sets[i].id == id) {
            driveUuid = m_config.sets[i].driveUuid;
            m_config.sets.removeAt(i);
            break;
        }
    // Its description on the drive is marked deleted (it is never restored from there); while
    // the drive is not connected, once it is.
    if (!driveUuid.isEmpty()) {
        const QString key = driveUuid + '|' + id;
        if (!m_config.options.deletedOnDrive.contains(key))
            m_config.options.deletedOnDrive << key;
        const DriveInfo d = findDrive(driveUuid);
        if (d.isValid())
            markDeletedOnDrive(d);
    }
    m_state.remove(id);
    m_redo.remove(id);
    m_unverified.remove(id);
    m_setCopyDue.remove(id);
    m_paused.remove(id);
    m_held.remove(id);
    m_pausedFolders.remove(id);
    m_heldFolders.remove(id);
    m_touched.remove(id);
    m_stamp.remove(id);
    if (m_checks.forget(id))
        saveChecksLater();
    // Its jobs leave the queue first; who is told afterwards (a slot may open a message box,
    // events run and the queue changes meanwhile).
    QList<Job> moves;
    for (int i = m_queue.size() - 1; i >= 0; --i)
        if (m_queue[i].setId == id) {
            if (m_queue[i].kind == Job::Move)
                moves.prepend(m_queue[i]);
            m_queue.removeAt(i);
        }
    // Its check running stops (nothing of it is kept: the category is gone).
    if (m_busy && m_current.kind == Job::Check && m_current.setId == id) {
        m_checkPreempted = false;
        stopJob();
    }
    save();
    emit setsChanged();
    for (const Job &mv : std::as_const(moves))
        emit folderMoved(id, mv.folder, mv.toId, {},
                         QString("Теку «%1» не перенесено: її категорію видалено.").arg(mv.folder));
}

void Controller::setOptions(const AppOptions &o)
{
    // The identity of this computer is not the settings dialog's to change: only its name.
    const AppOptions was = m_config.options;
    m_config.options = o;
    m_config.options.computerId = was.computerId;
    m_config.options.computerAliases = was.computerAliases;
    m_config.options.deletedOnDrive = was.deletedOnDrive;
    marker::setThisComputer(m_config.options.computerId, o.computerName,
                            m_config.options.computerAliases);
    save();
    // A check running takes the new pace at its next folder.
    if (m_busy && m_current.kind == Job::Check)
        m_engine->throttle().setMode(throttleFor(m_current, Throttle::Mode(o.checkMode)));
    for (const QString &id : setIds())
        emit stateChanged(id);   // results may be fresh or stale now (their max age)
}

SetState Controller::state(const QString &id) const
{
    SetState st = m_state.value(id);
    if (st.phase == SetState::Idle || st.phase == SetState::Queued)
        st.runFolders.clear();   // of a job that has ended
    const BackupSet *s = m_config.find(id);
    if (!s)
        return st;
    const QStringList labels = s->sourceLabels();
    for (const Job &q : m_queue) {
        if (q.setId != id || q.kind == Job::Check || q.kind == Job::Move
            || q.kind == Job::Repair)
            continue;
        const QStringList srcs = q.kind == Job::Prepare || q.kind == Job::Verify ? q.onlySources
                                 : q.kind == Job::Execute ? q.plan.onlySources
                                                          : QStringList();
        if (srcs.isEmpty()) {
            st.queued = labels;   // the whole category waits
            break;
        }
        for (const QString &src : srcs) {
            const int i = s->sources.indexOf(src);
            if (i >= 0 && !st.queued.contains(labels[i]))
                st.queued << labels[i];
        }
    }
    // Pauses.
    st.paused = m_paused.contains(id);
    for (const QString &src : m_pausedFolders.value(id)) {
        const int i = s->sources.indexOf(src);
        if (i >= 0)
            st.pausedFolders << labels[i];
    }
    const Hold hold = m_held.value(id);
    st.held = !hold.empty() || !m_heldFolders.value(id).isEmpty();
    st.heldVerify = hold.verify;
    // The check of changes: totals over the folders with a fresh result.
    const CheckCache::Totals t = checkTotals(*s);
    st.checkedFolders = t.fresh;
    st.unchecked = t.toCheck.size();
    st.pendingFiles = t.files;
    st.pendingBytes = t.bytes;
    st.pendingRemoved = t.removed + (t.fresh > 0 ? st.orphans : 0);
    st.pendingDirs = t.dirs;
    st.checkedAt = t.oldest;
    for (const QString &src : t.failed) {
        const std::optional<CheckCache::Entry> e = m_checks.entry(id, src);
        st.failedFolders << labels.value(s->sources.indexOf(src)) + ": "
                                + (e ? e->error : QString());
    }
    st.checked = !st.checkError.isEmpty() || (!s->sources.isEmpty() && t.complete());
    return st;
}

void Controller::onDriveAppeared(const DriveInfo &d)
{
    // Moves left half-done by the last run go first: no job may see a category without them.
    settleMoves(d.uuid);
    // Categories deleted here while it was away: their descriptions there are marked so; this
    // computer's record there read (earlier ids) and written; with no category here, this
    // computer's categories on it are brought back.
    markDeletedOnDrive(d);
    identityOnDrive(d);
    const QDateTime now = QDateTime::currentDateTime();
    bool renamed = false;
    QStringList ids;
    for (BackupSet &s : m_config.sets) {
        if (s.driveUuid != d.uuid)
            continue;
        if (!d.label.isEmpty() && s.driveLabel != d.label) {
            s.driveLabel = d.label;
            renamed = true;
        }
        ids << s.id;
    }
    if (renamed)
        save();
    // The names other computers use there, for labels of folders added while it is connected.
    for (const QString &id : std::as_const(ids))
        scheduleSetCopy(id, false);
    // By id: the requests emit signals, and a slot may change the categories meanwhile.
    for (const QString &id : std::as_const(ids)) {
        const BackupSet *s = m_config.find(id);
        if (!s)
            continue;
        // Check results of folders not changed since hold: only the others are checked.
        refreshStamp(id);
        if (!s->enabled) {
            requestCheck(id);
            continue;
        }
        const bool recent = s->lastRun.isValid() && s->lastRun.secsTo(now) < 10 * 60;
        if (s->mode == BackupSet::OnConnect && !recent)
            requestAuto(id);
        else if (s->mode == BackupSet::Scheduled && s->scheduleDue(now))
            requestAuto(id);
        else
            requestCheck(id);
    }
    emit setsChanged();
}

bool Controller::autoDue(const BackupSet &s, const QDateTime &now, const QStringList &paused)
{
    if (!s.enabled || s.mode != BackupSet::Scheduled || !s.scheduleDue(now))
        return false;
    // Every folder paused: nothing a run could do; it is asked when a folder goes on.
    return !unpaused(s, {}, paused, nullptr).isEmpty() || s.sources.isEmpty();
}

void Controller::tick()
{
    const QDateTime now = QDateTime::currentDateTime();
    // By id: requests and notices emit signals, and a slot may change the categories.
    for (const QString &id : setIds()) {
        const BackupSet *s = m_config.find(id);
        if (!s || !s->enabled)
            continue;
        const bool connected = driveConnected(s->driveUuid);
        // A verification waiting does not hold a sync back; a running one is waited for.
        if (connected && autoDue(*s, now, m_pausedFolders.value(id)) && !syncWaits(id)
            && activeSetId() != id)
            requestAuto(id);
        s = m_config.find(id);
        if (!s)
            continue;

        const int days = m_config.options.remindDays;
        if (days <= 0 || m_uptime.elapsed() < 5 * 60 * 1000)
            continue;
        const bool stale = !s->lastSuccess.isValid() || s->lastSuccess.daysTo(now) >= days;
        SetState &st = m_state[id];
        if (stale && (!st.remindedAt.isValid() || st.remindedAt.secsTo(now) > 24 * 3600)) {
            st.remindedAt = now;
            const QString when = s->lastSuccess.isValid()
                                     ? "Остання копія: " + fmt::when(s->lastSuccess) + "."
                                     : "Категорію ще жодного разу не копіювали.";
            const QString name = s->name;
            const QString text =
                when + (connected ? " Диск підключено - запустіть копіювання."
                                  : QString(" Підключіть диск «%1».").arg(s->driveLabel));
            emit notify(name, text, true);
        }
    }
}

// --- Descriptions of categories on the drive, read and written in the engine thread ---

QString Controller::reservedKey(const BackupSet &s)
{
    return s.driveUuid + '|' + s.folderOnDrive().toLower();
}

void Controller::fixLabelsNoIo(BackupSet &s, const QStringList &labelledBefore, bool onDrive)
{
    const QString key = reservedKey(s);
    const bool known = m_reserved.contains(key);
    s.fixLabels(m_reserved.value(key), m_config.options.computerName);
    if (!onDrive || known)
        return;
    // Labelled without the drive's list: checked (and renamed if another computer uses the
    // name) before any job of the category runs.
    QStringList &u = m_unverified[s.id];
    for (const QString &src : std::as_const(s.sources))
        if (!labelledBefore.contains(BackupSet::labelKey(src)) && !u.contains(src))
            u << src;
    if (u.isEmpty())
        m_unverified.remove(s.id);
}

void Controller::scheduleSetCopy(const QString &id, bool write)
{
    m_setCopyDue[id] = m_setCopyDue.value(id) || write;
    if (!m_setCopyTimer.isActive())
        m_setCopyTimer.start();
}

void Controller::flushSetCopies()
{
    if (m_closing)
        return;
    const QHash<QString, bool> due = m_setCopyDue;
    m_setCopyDue.clear();
    for (auto it = due.cbegin(); it != due.cend(); ++it) {
        const BackupSet *s = m_config.find(it.key());
        const DriveInfo d = s ? driveFor(*s) : DriveInfo();
        if (!d.isValid()) {
            // Gone or not connected: nothing to check them against (as without a drive).
            if (m_unverified.remove(it.key()))
                next();
            continue;
        }
        const BackupSet snap = *s;
        const QStringList relabel = m_unverified.value(snap.id);
        const bool write = it.value();
        const QString computer = m_config.options.computerName;
        // Queued behind the job the engine runs now: never at the same time as a sync writing
        // the same description, and after it (this copy is the newer one).
        QMetaObject::invokeMethod(m_engine, [this, snap, d, relabel, write, computer]() {
            BackupSet fixed = snap;
            const QStringList reserved = marker::reservedFolders(d.root, fixed);
            for (const QString &src : relabel)
                fixed.labels.remove(BackupSet::labelKey(src));
            fixed.fixLabels(reserved, computer);
            // Written under an earlier id of this computer (or not there): named anew.
            const bool stale = marker::setCopyComputer(d.root, fixed.id)
                                   .compare(marker::thisComputerId(), Qt::CaseInsensitive)
                               != 0;
            if (write || stale || !relabel.isEmpty())
                marker::writeSetCopy(d.root, fixed);
            QMetaObject::invokeMethod(this, [this, snap, reserved, relabel, fixed]() {
                setCopyDone(snap, reserved, relabel, fixed.labels);
            });
        });
    }
}

void Controller::setCopyDone(const BackupSet &snap, const QStringList &reserved,
                             const QStringList &relabel, const QHash<QString, QString> &labels)
{
    m_reserved.insert(reservedKey(snap), reserved);
    BackupSet *s = m_config.find(snap.id);
    bool changed = false;
    if (s) {
        // Folders labelled before the drive's list was known: renamed where another computer
        // uses the name, unless the label was changed meanwhile.
        for (const QString &src : relabel) {
            const QString key = BackupSet::labelKey(src);
            const QString was = snap.labels.value(key), now = labels.value(key);
            if (s->sources.contains(src) && s->labels.value(key) == was && !now.isEmpty()
                && now != was) {
                s->labels.insert(key, now);
                changed = true;
            }
        }
    }
    if (m_unverified.contains(snap.id)) {
        QStringList &u = m_unverified[snap.id];
        for (const QString &src : relabel)
            u.removeAll(src);
        if (u.isEmpty())
            m_unverified.remove(snap.id);
    }
    if (changed) {
        save();
        scheduleSetCopy(snap.id, true);
        emit setsChanged();
        emit stateChanged(snap.id);
    }
    next();   // jobs of the category may have waited for this
}
