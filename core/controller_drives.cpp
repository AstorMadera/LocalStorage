/*
 * LocalStorage - project folders backup to an external drive
 * File:    controller_drives.cpp
 * Author:  Astor
 * Created: 13.12.2026   Version: 1.0   Modified: 13.12.2026
 */
// Controller, drives and what is on them: where an error of a run is (locate), marking,
// optimizing and ejecting a drive, categories sharing its folder, folder checks and free
// subfolder names, categories of other computers found on it (foreignSets, importSets) and
// this computer's own categories brought back from it (ownSetsOnDrive, restoreSets).
#include "controller.h"
#include "engine.h"
#include "platform.h"

#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>
#include <QUuid>

DriveInfo Controller::findDrive(const QString &uuid) const
{
    const auto it = m_testDrives.constFind(uuid);
    return it != m_testDrives.cend() ? *it : m_drives.find(uuid);
}

QVector<DriveInfo> Controller::volumes() const
{
    QVector<DriveInfo> out = m_drives.volumes();
    for (const DriveInfo &d : m_testDrives)
        out << d;
    return out;
}

void Controller::addTestDrive(const DriveInfo &d)
{
    m_testDrives.insert(d.uuid, d);
    onDriveAppeared(d);
    emit drivesChanged();
}

ErrorPlace Controller::locate(const QString &setId, const QPair<QString, QString> &error) const
{
    ErrorPlace e;
    const BackupSet *s = m_config.find(setId);
    const QString path = QDir::fromNativeSeparators(error.first);
    if (!s || path.isEmpty())
        return e;
    const DriveInfo d = findDrive(s->driveUuid);
    const QString root = d.isValid() ? Engine::destRoot(*s, d) : QString();
    const QStringList labels = s->sourceLabels();
    const bool onComputer = path.size() > 2 && (path[1] == ':' || path.startsWith("//"));
    for (int i = 0; i < s->sources.size(); ++i) {
        const QString src = QDir::cleanPath(QDir::fromNativeSeparators(s->sources[i]));
        QString rest;
        if (onComputer) {
            if (path.compare(src, Qt::CaseInsensitive) == 0)
                rest = "";
            else if (path.startsWith(src + '/', Qt::CaseInsensitive))
                rest = path.mid(src.size());
            else
                continue;
        } else {
            if (topFolder(path).compare(labels[i], Qt::CaseInsensitive) != 0)
                continue;
            rest = path.mid(labels[i].size());
        }
        e.folder = labels[i];
        e.pc = QDir::toNativeSeparators(src + rest);
        if (!root.isEmpty())
            e.drive = QDir::toNativeSeparators(root + '/' + labels[i] + rest);
        return e;
    }
    // Not of a folder of the category any more (or a kept copy): only the drive side.
    if (onComputer)
        e.pc = QDir::toNativeSeparators(path);
    else if (!root.isEmpty())
        e.drive = QDir::toNativeSeparators(root + '/' + path);
    if (!onComputer)
        e.folder = topFolder(path);
    return e;
}

bool Controller::markDrive(const QString &root, const QString &label, QString *error)
{
    QString uuid;
    const bool ok = marker::write(root, label, &uuid, error);
    m_drives.refresh();
    return ok;
}

bool Controller::optimizeDrive(const QString &uuid, QString *error)
{
    const DriveInfo d = findDrive(uuid);
    if (!d.isValid()) {
        *error = "Диск не підключено.";
        return false;
    }
    if (m_optimizing.contains(uuid)) {
        *error = "Диск уже оптимізується - вікно оптимізації відкрите.";
        return false;
    }
    const QString fs = d.fsType.toUpper();
    if (fs != "NTFS" && fs != "FAT32" && fs != "FAT" && fs != "REFS") {
        *error = QString("Windows не оптимізує диски з файловою системою %1. Для флешок і "
                         "дисків з exFAT оптимізація й не потрібна.")
                     .arg(d.fsType);
        return false;
    }
    if (m_busy) {
        const BackupSet *s = m_config.find(m_current.setId);
        if (s && s->driveUuid == uuid) {
            *error = QString("Диск зараз зайнятий: %1. Дочекайтеся завершення.")
                         .arg(busyWhat(m_current.kind));
            return false;
        }
    }
    const QString letter = QDir::toNativeSeparators(d.root).left(2);
    // The label goes into a command line: only characters cmd.exe takes literally.
    QString title = d.label;
    title.remove(QRegularExpression(R"([&|<>^"%!()])"));
    // The window stays open at the end, so the result can be read.
    const QString args = QString("/c title LocalStorage - %1 (%2) & defrag %2 /O /U /V & echo. "
                                 "& pause")
                             .arg(title.trimmed().isEmpty() ? QString("disk") : title.trimmed(),
                                  letter);
    const quintptr h = platform::startElevated("cmd.exe", args, error);
    if (!h)
        return false;
    m_optimizing.insert(uuid, h);
    m_optimizeTimer.start(2000);
    QStringList ids;   // told after the loop: a slot may change the categories
    for (const BackupSet &s : std::as_const(m_config.sets))
        if (s.driveUuid == uuid)
            ids << s.id;
    for (const QString &id : std::as_const(ids))
        emit stateChanged(id);
    emit drivesChanged();
    return true;
}

bool Controller::eject(const QString &uuid, QString *error)
{
    const DriveInfo d = findDrive(uuid);
    if (!d.isValid()) {
        *error = "Диск уже від'єднано.";
        return false;
    }
    if (m_optimizing.contains(uuid)) {
        *error = "Диск зараз оптимізується. Дочекайтеся завершення (вікно оптимізації).";
        return false;
    }
    if (m_busy) {
        const BackupSet *s = m_config.find(m_current.setId);
        if (s && s->driveUuid == uuid) {
            const bool canCancel = m_current.kind != Job::Move && m_current.kind != Job::Repair;
            *error = QString("Диск зараз зайнятий: %1. Дочекайтеся завершення%2.")
                         .arg(busyWhat(m_current.kind),
                              canCancel ? QString(" або скасуйте") : QString());
            return false;
        }
    }
    const bool ok = platform::ejectVolume(d.root, error);
    m_drives.refresh();
    return ok;
}

QVector<marker::DriveCategory> Controller::sharing(const BackupSet &s) const
{
    const DriveInfo d = driveFor(s);
    return d.isValid() ? marker::sharing(d.root, s) : QVector<marker::DriveCategory>();
}

QVector<FolderGuard::Check> Controller::folderChecks(const BackupSet &s) const
{
    const DriveInfo d = driveFor(s);
    return d.isValid() ? FolderGuard::check(s, d.root) : QVector<FolderGuard::Check>();
}

QString Controller::freeFolderName(const BackupSet &s, const QString &base) const
{
    const DriveInfo d = driveFor(s);
    if (d.isValid())
        return FolderGuard::freeName(s, d.root, base);
    const QStringList used = s.sourceLabels() + s.keptFolders;
    QString name = base;
    for (int k = 2; used.contains(name, Qt::CaseInsensitive); ++k)
        name = QString("%1 (%2)").arg(base).arg(k);
    return name;
}

QVector<BackupSet> Controller::foreignSets(const DriveInfo &d) const
{
    const QVector<marker::DriveCategory> cats = marker::categories(d.root);
    QStringList own;
    for (const BackupSet &s : ownSets(cats, d))
        own << s.id;
    QVector<BackupSet> out;
    QStringList seen;
    for (const marker::DriveCategory &c : cats) {
        // Only other computers' categories: this computer's own are restored as they were
        // (ownSetsOnDrive), deleted ones never come back.
        if (m_config.find(c.set.id) || c.deleted || own.contains(c.set.id)
            || !c.otherComputer())
            continue;
        const QString folder = c.set.folderOnDrive();
        bool linked = seen.contains(folder, Qt::CaseInsensitive);
        for (const BackupSet &mine : m_config.sets)
            linked |= mine.driveUuid == d.uuid
                      && mine.folderOnDrive().compare(folder, Qt::CaseInsensitive) == 0;
        if (linked)
            continue;
        seen << folder;
        BackupSet s = c.set;
        s.driveUuid = d.uuid;
        s.driveLabel = d.label;
        out << s;
    }
    return out;
}

QVector<BackupSet> Controller::ownSets(const QVector<marker::DriveCategory> &cats,
                                       const DriveInfo &d, QStringList *aliases) const
{
    const QString name = m_config.options.computerName;
    QVector<BackupSet> out;
    QStringList folders;   // drive folders taken: by the categories here, or restored now
    for (const BackupSet &s : m_config.sets)
        if (s.driveUuid == d.uuid)
            folders << s.folderOnDrive();
    for (const marker::DriveCategory &c : cats) {
        if (c.deleted || m_config.find(c.set.id))
            continue;
        // Its id now or an earlier one: known here, or (aliases) read from its record there.
        bool mine = marker::isThisComputer(c.computerId)
                    || (aliases && !c.computerId.isEmpty()
                        && aliases->contains(c.computerId, Qt::CaseInsensitive));
        if (!mine && !name.isEmpty() && c.computerName.compare(name, Qt::CaseInsensitive) == 0) {
            // Written under an id this computer no longer knows (settings lost before 0.20):
            // its name, and one of its folders here.
            for (const QString &src : c.set.sources)
                mine |= QFileInfo(src).isDir();
            if (mine && aliases && !c.computerId.isEmpty()
                && !aliases->contains(c.computerId, Qt::CaseInsensitive))
                *aliases << c.computerId;
        }
        if (!mine || folders.contains(c.set.folderOnDrive(), Qt::CaseInsensitive))
            continue;
        folders << c.set.folderOnDrive();
        BackupSet s = c.set;
        s.driveUuid = d.uuid;
        s.driveLabel = d.label;
        out << s;
    }
    return out;
}

static bool s_realDrives = false;

void Controller::allowRealDrives(bool allow)
{
    s_realDrives = allow;
}

bool Controller::identityAllowed(const DriveInfo &d) const
{
    return d.isValid() && (s_realDrives || m_testDrives.contains(d.uuid));
}

QVector<BackupSet> Controller::ownSetsOnDrive(const DriveInfo &d) const
{
    return identityAllowed(d) ? ownSets(marker::categories(d.root), d) : QVector<BackupSet>();
}

QStringList Controller::restoreSets(const QVector<BackupSet> &sets, const DriveInfo &d)
{
    QStringList ids, names;
    for (BackupSet s : sets) {
        if (m_config.find(s.id))
            continue;
        s.driveUuid = d.uuid;
        if (!d.label.isEmpty())
            s.driveLabel = d.label;
        m_config.sets << s;
        ids << s.id;
        names << s.name;
    }
    if (ids.isEmpty())
        return names;
    save();
    qInfo().noquote() << "categories restored from drive" << d.label << ":" << names.join(", ");
    emit setsChanged();
    for (const QString &id : std::as_const(ids)) {
        scheduleSetCopy(id, true);   // the description names this computer's id now
        refreshStamp(id);
        requestCheck(id);
    }
    return names;
}

QStringList Controller::restoreFromDrives()
{
    if (!m_config.sets.isEmpty())
        return {};
    QStringList names;
    for (const DriveInfo &d : markedDrives()) {
        if (!identityAllowed(d))
            continue;
        QStringList aliases = m_config.options.computerAliases;
        for (const QString &a : marker::computerAliases(d.root, m_config.options.computerId))
            if (a.compare(m_config.options.computerId, Qt::CaseInsensitive) != 0
                && !aliases.contains(a, Qt::CaseInsensitive))
                aliases << a;
        const QVector<BackupSet> own = ownSets(marker::categories(d.root), d, &aliases);
        if (aliases != m_config.options.computerAliases) {
            m_config.options.computerAliases = aliases;
            marker::setThisComputer(m_config.options.computerId, m_config.options.computerName,
                                    aliases);
            save();
        }
        names << restoreSets(own, d);
    }
    if (!names.isEmpty())
        emit notify("Категорії відновлено з диска",
                    "Категорії цього комп'ютера, записані на диску, відновлено: "
                        + names.join(", ") + ".",
                    false);
    return names;
}

void Controller::identityOnDrive(const DriveInfo &d)
{
    if (!identityAllowed(d))
        return;
    const bool restore = m_config.sets.isEmpty();
    const QString id = m_config.options.computerId;
    // Read in the engine thread, after the job running (a drive just plugged in may be slow).
    QMetaObject::invokeMethod(m_engine, [this, d, id, restore]() {
        const QStringList aliases = marker::computerAliases(d.root, id);
        const QVector<marker::DriveCategory> cats =
            restore ? marker::categories(d.root) : QVector<marker::DriveCategory>();
        QMetaObject::invokeMethod(this, [this, d, aliases, cats, restore]() {
            identityRead(d, aliases, cats, restore);
        });
    });
}

void Controller::identityRead(const DriveInfo &d, const QStringList &aliases,
                              const QVector<marker::DriveCategory> &cats, bool restore)
{
    if (m_closing)
        return;
    AppOptions &o = m_config.options;
    QStringList known = o.computerAliases;
    for (const QString &a : aliases)
        if (a.compare(o.computerId, Qt::CaseInsensitive) != 0
            && !known.contains(a, Qt::CaseInsensitive))
            known << a;
    const bool live = findDrive(d.uuid).isValid();
    const QVector<BackupSet> own =
        restore && live ? ownSets(cats, d, &known) : QVector<BackupSet>();
    if (known != o.computerAliases) {
        o.computerAliases = known;
        marker::setThisComputer(o.computerId, o.computerName, known);
        save();
        emit setsChanged();   // folders copied under an earlier id are this computer's again
    }
    const QStringList names = restoreSets(own, d);
    if (!names.isEmpty())
        emit notify("Категорії відновлено з диска",
                    QString("На диску «%1» знайдено категорії цього комп'ютера, яких не було в "
                            "налаштуваннях. Їх відновлено: %2.")
                        .arg(d.label, names.join(", ")),
                    false);
    // This computer's record there, with the ids it had: found again after a reinstall.
    const QString root = d.root;
    QMetaObject::invokeMethod(m_engine, [root]() { marker::writeComputer(root); });
}

void Controller::markDeletedOnDrive(const DriveInfo &d)
{
    if (!identityAllowed(d))
        return;
    QStringList ids;
    for (const QString &key : std::as_const(m_config.options.deletedOnDrive))
        if (key.startsWith(d.uuid + '|'))
            ids << key.mid(d.uuid.size() + 1);
    if (ids.isEmpty())
        return;
    const QString root = d.root, uuid = d.uuid;
    QMetaObject::invokeMethod(m_engine, [this, root, uuid, ids]() {
        QStringList done;
        for (const QString &id : ids)
            if (!QFileInfo::exists(marker::setCopyPath(root, id))
                || marker::markSetDeleted(root, id))
                done << uuid + '|' + id;
        QMetaObject::invokeMethod(this, [this, done]() {
            bool changed = false;
            for (const QString &key : done)
                changed |= m_config.options.deletedOnDrive.removeAll(key) > 0;
            if (changed)
                save();
        });
    });
}

void Controller::importSets(const QVector<BackupSet> &sets)
{
    for (BackupSet s : sets) {
        // A category of this computer in the same drive folder: own id (own manifest, so
        // a sync never removes what the other computer copied), own folders added later.
        s.targetDir = s.folderOnDrive();
        s.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        s.sources.clear();
        s.labels.clear();
        s.keptFolders.clear();
        s.enabled = true;
        s.lastRun = QDateTime();
        s.lastSuccess = QDateTime();
        s.lastStatus.clear();
        s.lastVerified = QDateTime();
        s.lastVerifyOk = s.lastVerifyDeep = false;
        m_config.sets << s;
        if (driveFor(s).isValid())
            scheduleSetCopy(s.id, true);
    }
    save();
    emit setsChanged();
}
