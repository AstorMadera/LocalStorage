/*
 * LocalStorage - project folders backup to an external drive
 * File:    drivewatcher.cpp
 * Author:  Astor
 * Created: 04.12.2026   Version: 1.1   Modified: 04.12.2026
 */
#include "drivewatcher.h"
#include "appversion.h"
#include "platform.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutex>
#include <QSaveFile>
#include <QStorageInfo>
#include <QUuid>

namespace marker {
QString dir(const QString &root)
{
    return QDir(root).filePath(".localstorage");
}

QString manifestPath(const QString &root, const QString &setId)
{
    return QDir(dir(root)).filePath("sets/" + setId + ".json");
}

QString setCopyPath(const QString &root, const QString &setId)
{
    return QDir(dir(root)).filePath("sets/" + setId + ".set.json");
}

QString read(const QString &root, QString *label)
{
    QFile f(QDir(dir(root)).filePath("drive.json"));
    if (!f.open(QIODevice::ReadOnly))
        return {};
    const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
    if (label)
        *label = o["label"].toString();
    return o["uuid"].toString();
}

bool write(const QString &root, const QString &label, QString *uuid, QString *error)
{
    QString id = read(root);
    if (id.isEmpty())
        id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    const QString d = dir(root);
    if (!QDir().mkpath(d + "/sets")) {
        if (error)
            *error = "Не вдалося створити службову теку на диску (диск лише для читання?)";
        return false;
    }
    platform::setHidden(d);
    QJsonObject o;
    o["uuid"] = id;
    o["label"] = label;
    o["created"] = QDateTime::currentDateTime().toString(Qt::ISODate);
    o["program"] = appver::product();
    QSaveFile f(QDir(d).filePath("drive.json"));
    if (!f.open(QIODevice::WriteOnly)) {
        if (error)
            *error = f.errorString();
        return false;
    }
    f.write(QJsonDocument(o).toJson());
    if (!f.commit()) {
        if (error)
            *error = f.errorString();
        return false;
    }
    if (uuid)
        *uuid = id;
    return true;
}

static QMutex s_computerLock;
static QString s_computerId, s_computerName;
static QStringList s_computerAliases;

void setThisComputer(const QString &id, const QString &name, const QStringList &aliases)
{
    QMutexLocker lock(&s_computerLock);
    s_computerId = id;
    s_computerName = name;
    s_computerAliases = aliases;
}

QStringList thisComputerAliases()
{
    QMutexLocker lock(&s_computerLock);
    return s_computerAliases;
}

bool isThisComputer(const QString &id)
{
    if (id.isEmpty())
        return false;
    QMutexLocker lock(&s_computerLock);
    return id.compare(s_computerId, Qt::CaseInsensitive) == 0
           || s_computerAliases.contains(id, Qt::CaseInsensitive);
}

static QJsonObject readObject(const QString &path, bool *ok = nullptr)
{
    QFile f(path);
    QJsonParseError err{};
    const QJsonDocument doc =
        f.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(f.readAll(), &err) : QJsonDocument();
    if (ok)
        *ok = doc.isObject() && err.error == QJsonParseError::NoError;
    return doc.object();
}

static bool writeObject(const QString &path, const QJsonObject &o)
{
    if (!QDir().mkpath(QFileInfo(path).absolutePath()))
        return false;
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly))
        return false;
    f.write(QJsonDocument(o).toJson());
    return f.commit();
}

bool markSetDeleted(const QString &root, const QString &setId)
{
    bool ok = false;
    QJsonObject o = readObject(setCopyPath(root, setId), &ok);
    if (!ok)
        return false;
    if (o["deleted"].toBool())
        return true;
    o["deleted"] = true;
    o["deletedAt"] = QDateTime::currentDateTime().toString(Qt::ISODate);
    return writeObject(setCopyPath(root, setId), o);
}

QString setCopyComputer(const QString &root, const QString &setId)
{
    return readObject(setCopyPath(root, setId))["computerId"].toString();
}

static QString computerPath(const QString &root, const QString &id)
{
    return QDir(dir(root)).filePath("computers/" + id + ".json");
}

bool writeComputer(const QString &root)
{
    const QString id = thisComputerId();
    if (id.isEmpty())
        return false;
    QJsonObject o;
    o["id"] = id;
    o["name"] = thisComputerName();
    o["aliases"] = QJsonArray::fromStringList(thisComputerAliases());
    o["program"] = appver::product();
    // Written only when something in it changed (not at every connection).
    QJsonObject was = readObject(computerPath(root, id));
    was.remove("updated");
    if (was == o)
        return true;
    o["updated"] = QDateTime::currentDateTime().toString(Qt::ISODate);
    return writeObject(computerPath(root, id), o);
}

QStringList computerAliases(const QString &root, const QString &id)
{
    if (id.isEmpty())
        return {};
    QStringList out;
    for (const QJsonValue &v : readObject(computerPath(root, id))["aliases"].toArray())
        if (!v.toString().isEmpty())
            out << v.toString();
    return out;
}

QString thisComputerId()
{
    QMutexLocker lock(&s_computerLock);
    return s_computerId;
}

QString thisComputerName()
{
    QMutexLocker lock(&s_computerLock);
    return s_computerName;
}

bool writeSetCopy(const QString &root, const BackupSet &set)
{
    QJsonObject o = set.toJson();
    o["computerId"] = thisComputerId();
    o["computerName"] = thisComputerName();
    o["program"] = appver::product();
    o["updated"] = QDateTime::currentDateTime().toString(Qt::ISODate);
    if (!QDir().mkpath(QDir(dir(root)).filePath("sets")))
        return false;
    QSaveFile f(setCopyPath(root, set.id));
    if (!f.open(QIODevice::WriteOnly))
        return false;
    f.write(QJsonDocument(o).toJson());
    return f.commit();
}

QVector<DriveCategory> categories(const QString &root)
{
    QVector<DriveCategory> out;
    const QDir d(QDir(dir(root)).filePath("sets"));
    for (const QString &name : d.entryList({"*.set.json"}, QDir::Files)) {
        QFile f(d.filePath(name));
        if (!f.open(QIODevice::ReadOnly))
            continue;
        const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
        DriveCategory c;
        c.set = BackupSet::fromJson(o);
        if (c.set.id.isEmpty())
            continue;
        c.computerId = o["computerId"].toString();
        c.computerName = o["computerName"].toString();
        c.updated = QDateTime::fromString(o["updated"].toString(), Qt::ISODate);
        c.deleted = o["deleted"].toBool();
        out << c;
    }
    return out;
}

QVector<DriveCategory> sharing(const QString &root, const BackupSet &set)
{
    QVector<DriveCategory> out;
    for (const DriveCategory &c : categories(root))
        if (c.set.id != set.id
            && c.set.folderOnDrive().compare(set.folderOnDrive(), Qt::CaseInsensitive) == 0)
            out << c;
    return out;
}

QStringList reservedFolders(const QString &root, const BackupSet &set)
{
    QStringList out;
    for (const DriveCategory &c : sharing(root, set))
        if (c.otherComputer())
            out << c.set.sourceLabels() << c.set.keptFolders;
    return out;
}

} // namespace marker

DriveWatcher::DriveWatcher(QObject *parent) : QObject(parent)
{
    connect(&m_timer, &QTimer::timeout, this, &DriveWatcher::refresh);
}

void DriveWatcher::start(int intervalMs)
{
    refresh();
    m_timer.start(intervalMs);
}

void DriveWatcher::refresh()
{
    QVector<DriveInfo> vols;
    QHash<QString, DriveInfo> marked;
    // QStorageInfo does not report subst drives; network drives are skipped because
    // querying an offline share blocks the UI thread.
    QStringList roots;
#ifdef Q_OS_WIN
    for (const QFileInfo &fi : QDir::drives())
        if (platform::isLocalDrive(fi.absoluteFilePath()))
            roots << fi.absoluteFilePath();
#else
    for (const QStorageInfo &si : QStorageInfo::mountedVolumes())
        roots << si.rootPath();
#endif
    for (const QString &root : std::as_const(roots)) {
        VolumeInfo vi;
        if (!platform::volumeInfo(root, &vi) || vi.readOnly)
            continue;
        DriveInfo d;
        d.root = root;
        d.volumeName = vi.label;
        d.fsType = vi.fsType;
        d.bytesFree = vi.bytesFree;
        d.bytesTotal = vi.bytesTotal;
        d.removable = platform::isRemovable(d.root);
        d.uuid = marker::read(d.root, &d.label);
        vols << d;
        if (d.marked() && !marked.contains(d.uuid))
            marked.insert(d.uuid, d);
    }

    bool changed = vols.size() != m_volumes.size();
    for (int i = 0; !changed && i < vols.size(); ++i)
        changed = vols[i].root != m_volumes[i].root || vols[i].uuid != m_volumes[i].uuid
                  || vols[i].label != m_volumes[i].label;
    const QHash<QString, DriveInfo> old = m_marked;
    m_volumes = vols;
    m_marked = marked;

    for (auto it = marked.cbegin(); it != marked.cend(); ++it)
        if (!old.contains(it.key()) || m_first)
            emit driveAppeared(it.value());
    for (auto it = old.cbegin(); it != old.cend(); ++it)
        if (!marked.contains(it.key()))
            emit driveRemoved(it.key());
    if (changed || m_first)
        emit volumesChanged();
    m_first = false;
}

QVector<DriveInfo> DriveWatcher::volumes() const
{
    return m_volumes;
}

DriveInfo DriveWatcher::find(const QString &uuid) const
{
    return m_marked.value(uuid);
}
