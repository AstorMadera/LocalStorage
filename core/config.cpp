/*
 * LocalStorage - project folders backup to an external drive
 * File:    config.cpp
 * Author:  Astor
 * Created: 04.12.2026   Version: 1.2   Modified: 13.12.2026
 */
#include "config.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>
#include <QSysInfo>
#include <QUuid>

QString Config::s_dataDir;

QString Config::dataDir()
{
    if (s_dataDir.isEmpty())
        s_dataDir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    QDir().mkpath(s_dataDir);
    return s_dataDir;
}

void Config::setDataDir(const QString &dir)
{
    s_dataDir = dir;
}

QString Config::stableComputerId()
{
    // Windows' own id of this installation (HKLM, read only), the same however often the
    // program is installed or its settings are lost. Hashed: the drive never shows it as is.
    const QSettings reg("HKEY_LOCAL_MACHINE\\SOFTWARE\\Microsoft\\Cryptography",
                        QSettings::Registry64Format);
    const QString guid = reg.value("MachineGuid").toString().trimmed();
    if (guid.isEmpty())
        return QString();
    const QByteArray h = QCryptographicHash::hash("LocalStorage computer|" + guid.toLower().toUtf8(),
                                                  QCryptographicHash::Sha256);
    return QUuid::fromRfc4122(h.left(16)).toString(QUuid::WithoutBraces);
}

static QString configPath()
{
    return QDir(Config::dataDir()).filePath("settings.json");
}

QJsonObject PendingMove::toJson() const
{
    QJsonObject o;
    o["from"] = fromId;
    o["to"] = toId;
    o["folder"] = folder;
    o["name"] = name;
    o["source"] = source;
    o["extraExcludes"] = QJsonArray::fromStringList(extraExcludes);
    o["guard"] = guard;
    return o;
}

PendingMove PendingMove::fromJson(const QJsonObject &o)
{
    PendingMove m;
    m.fromId = o["from"].toString();
    m.toId = o["to"].toString();
    m.folder = o["folder"].toString();
    m.name = o["name"].toString();
    m.source = o["source"].toString();
    for (const QJsonValue &v : o["extraExcludes"].toArray())
        m.extraExcludes << v.toString();
    m.guard = o["guard"].toBool();
    return m;
}

bool Config::load(QString *error)
{
    sets.clear();
    pendingMoves.clear();
    options = AppOptions();
    options.computerName = QSysInfo::machineHostName();
    QFile f(configPath());
    if (!f.exists())
        return true;
    if (!f.open(QIODevice::ReadOnly)) {
        if (error)
            *error = f.errorString();
        return false;
    }
    QJsonParseError pe;
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &pe);
    if (pe.error != QJsonParseError::NoError) {
        if (error)
            *error = "Файл налаштувань пошкоджено: " + pe.errorString();
        return false;
    }
    const QJsonObject root = doc.object();
    for (const QJsonValue &v : root["sets"].toArray())
        sets << BackupSet::fromJson(v.toObject());
    for (const QJsonValue &v : root["pendingMoves"].toArray())
        pendingMoves << PendingMove::fromJson(v.toObject());
    const QJsonObject o = root["options"].toObject();
    options.closeToTray = o["closeToTray"].toBool(true);
    options.notifications = o["notifications"].toBool(true);
    options.remindDays = o["remindDays"].toInt(7);
    options.computerName = o["computerName"].toString(QSysInfo::machineHostName());
    options.computerId = o["computerId"].toString();
    for (const QJsonValue &v : o["computerAliases"].toArray())
        if (!v.toString().isEmpty())
            options.computerAliases << v.toString();
    for (const QJsonValue &v : o["deletedOnDrive"].toArray())
        if (!v.toString().isEmpty())
            options.deletedOnDrive << v.toString();
    const QString mode = o["checkMode"].toString();
    options.checkMode = mode == "fast" ? 0 : mode == "idle" ? 2 : 1;
    options.checkMaxAgeHours = qBound(1, o["checkMaxAgeHours"].toInt(12), 168);
    options.look = normalizedLook(o["look"].toString());
    return true;
}

bool Config::save(QString *error) const
{
    QJsonArray arr;
    for (const BackupSet &s : sets)
        arr.append(s.toJson());
    QJsonObject o;
    o["closeToTray"] = options.closeToTray;
    o["notifications"] = options.notifications;
    o["remindDays"] = options.remindDays;
    o["computerName"] = options.computerName;
    o["computerId"] = options.computerId;
    if (!options.computerAliases.isEmpty())
        o["computerAliases"] = QJsonArray::fromStringList(options.computerAliases);
    if (!options.deletedOnDrive.isEmpty())
        o["deletedOnDrive"] = QJsonArray::fromStringList(options.deletedOnDrive);
    o["checkMode"] = options.checkMode == 0 ? "fast" : options.checkMode == 2 ? "idle"
                                                                              : "background";
    o["checkMaxAgeHours"] = options.checkMaxAgeHours;
    o["look"] = normalizedLook(options.look);
    QJsonObject root;
    root["version"] = 1;
    root["sets"] = arr;
    root["options"] = o;
    if (!pendingMoves.isEmpty()) {
        QJsonArray moves;
        for (const PendingMove &m : pendingMoves)
            moves.append(m.toJson());
        root["pendingMoves"] = moves;
    }

    QSaveFile f(configPath());
    if (!f.open(QIODevice::WriteOnly)) {
        if (error)
            *error = f.errorString();
        return false;
    }
    f.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    if (!f.commit()) {
        if (error)
            *error = f.errorString();
        return false;
    }
    return true;
}

QJsonValue Config::readOption(const QString &key)
{
    QFile f(configPath());
    if (!f.open(QIODevice::ReadOnly))
        return QJsonValue(QJsonValue::Undefined);
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
    return doc.object().value("options").toObject().value(key);
}

QString Config::normalizedLook(const QString &look)
{
    const QString l = look.trimmed().toLower();
    for (const char *known : {"modern-light", "modern-dark", "modern-system"})
        if (l == QLatin1String(known))
            return l;
    return "classic";
}

BackupSet *Config::find(const QString &id)
{
    for (BackupSet &s : sets)
        if (s.id == id)
            return &s;
    return nullptr;
}

const BackupSet *Config::find(const QString &id) const
{
    for (const BackupSet &s : sets)
        if (s.id == id)
            return &s;
    return nullptr;
}

static const char *kRunKey = "HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\Run";

bool Config::autostart()
{
#ifdef Q_OS_WIN
    QSettings run(kRunKey, QSettings::NativeFormat);
    return run.contains("LocalStorage");
#else
    return false;
#endif
}

void Config::setAutostart(bool on)
{
#ifdef Q_OS_WIN
    QSettings run(kRunKey, QSettings::NativeFormat);
    if (on) {
        const QString exe = QDir::toNativeSeparators(QCoreApplication::applicationFilePath());
        run.setValue("LocalStorage", QString("\"%1\" --minimized").arg(exe));
    } else {
        run.remove("LocalStorage");
    }
#else
    Q_UNUSED(on)
#endif
}
