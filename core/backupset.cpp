/*
 * LocalStorage - project folders backup to an external drive
 * File:    backupset.cpp
 * Author:  Astor
 * Created: 04.12.2026   Version: 1.1   Modified: 04.12.2026
 */
#include "backupset.h"
#include "types.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QLocale>

static QJsonArray toArray(const QStringList &l)
{
    QJsonArray a;
    for (const QString &s : l)
        a.append(s);
    return a;
}

static QStringList fromArray(const QJsonValue &v)
{
    QStringList l;
    for (const QJsonValue &x : v.toArray())
        l << x.toString();
    return l;
}

QJsonObject BackupSet::toJson() const
{
    QJsonObject o;
    o["id"] = id;
    o["name"] = name;
    o["sources"] = toArray(sources);
    // [{"path": "C:/Work/App", "folder": "App"}, ...]: the map of the category folder on
    // the drive to the folders on this computer.
    BackupSet fixed = *this;
    fixed.fixLabels();
    QJsonArray map;
    for (const QString &src : sources)
        map.append(QJsonObject{{"path", src}, {"folder", fixed.labels.value(labelKey(src))}});
    o["folders"] = map;
    o["keptFolders"] = toArray(keptFolders);
    o["adoptFolders"] = toArray(adoptFolders);
    o["driveUuid"] = driveUuid;
    o["driveLabel"] = driveLabel;
    o["targetDir"] = targetDir;
    o["mode"] = mode == OnConnect ? "onConnect" : mode == Scheduled ? "scheduled" : "manual";
    o["period"] = period == Hourly ? "hourly" : period == Daily ? "daily" : "weekly";
    o["everyHours"] = everyHours;
    o["keepDeleted"] = keepDeleted;
    if (keepVersions > 0)   // left out when off: settings and descriptions stay as before
        o["keepVersions"] = keepVersions;
    o["at"] = at.toString("HH:mm");
    o["weekday"] = weekday;
    o["excludes"] = toArray(excludes);
    o["enabled"] = enabled;
    o["verify"] = verify;
    o["lastRun"] = lastRun.toString(Qt::ISODate);
    o["lastSuccess"] = lastSuccess.toString(Qt::ISODate);
    o["lastStatus"] = lastStatus;
    if (lastVerified.isValid()) {
        o["lastVerified"] = lastVerified.toString(Qt::ISODate);
        o["lastVerifyOk"] = lastVerifyOk;
        o["lastVerifyDeep"] = lastVerifyDeep;
    }
    return o;
}

BackupSet BackupSet::fromJson(const QJsonObject &o)
{
    BackupSet s;
    s.id = o["id"].toString();
    s.name = o["name"].toString();
    s.sources = fromArray(o["sources"]);
    for (const QJsonValue &v : o["folders"].toArray()) {
        const QJsonObject f = v.toObject();
        if (!f["folder"].toString().isEmpty())
            s.labels.insert(labelKey(f["path"].toString()), f["folder"].toString());
    }
    s.keptFolders = fromArray(o["keptFolders"]);
    s.adoptFolders = fromArray(o["adoptFolders"]);
    s.fixLabels();
    s.driveUuid = o["driveUuid"].toString();
    s.driveLabel = o["driveLabel"].toString();
    s.targetDir = o["targetDir"].toString();
    const QString m = o["mode"].toString();
    s.mode = m == "scheduled" ? Scheduled : m == "onConnect" ? OnConnect : Manual;
    const QString per = o["period"].toString();
    s.period = per == "weekly" ? Weekly : per == "hourly" ? Hourly : Daily;
    s.everyHours = qBound(1, o["everyHours"].toInt(2), 24);
    s.keepDeleted = o["keepDeleted"].toBool(false);
    s.keepVersions = qBound(0, o["keepVersions"].toInt(0), 1000);
    s.at = QTime::fromString(o["at"].toString("20:00"), "HH:mm");
    if (!s.at.isValid())
        s.at = QTime(20, 0);
    s.weekday = qBound(1, o["weekday"].toInt(5), 7);
    s.excludes = fromArray(o["excludes"]);
    s.enabled = o["enabled"].toBool(true);
    s.verify = o["verify"].toBool(false);
    s.lastRun = QDateTime::fromString(o["lastRun"].toString(), Qt::ISODate);
    s.lastSuccess = QDateTime::fromString(o["lastSuccess"].toString(), Qt::ISODate);
    s.lastStatus = o["lastStatus"].toString();
    s.lastVerified = QDateTime::fromString(o["lastVerified"].toString(), Qt::ISODate);
    s.lastVerifyOk = o["lastVerifyOk"].toBool(false);
    s.lastVerifyDeep = o["lastVerifyDeep"].toBool(false);
    return s;
}

QString BackupSet::modeText() const
{
    switch (mode) {
    case OnConnect:
        return "автоматично, щойно підключено диск";
    case Scheduled: {
        const QString t = at.toString("HH:mm");
        if (period == Hourly)
            return everyHours == 1 ? QString("автоматично щогодини")
                                   : QString("автоматично кожні %1 год").arg(everyHours);
        if (period == Daily)
            return QString("автоматично щодня о %1").arg(t);
        const QString day = QLocale(QLocale::Ukrainian).dayName(weekday, QLocale::LongFormat);
        return QString("автоматично щотижня: %1 о %2").arg(day, t);
    }
    case Manual:
        return "лише за командою";
    }
    return {};
}

QString BackupSet::labelKey(const QString &source)
{
    return QDir::cleanPath(QDir::fromNativeSeparators(source)).toLower();
}

QString BackupSet::safeFolderName(QString name, const QString &fallback)
{
    static const QString bad = "<>:\"/\\|?*";
    for (QChar &ch : name)
        if (bad.contains(ch) || ch.unicode() < 32)
            ch = '_';
    name = name.trimmed();
    // Windows drops them when it opens the folder: Explorer then cannot reach it.
    while (name.endsWith('.') || name.endsWith(' '))
        name.chop(1);
    if (name.isEmpty())
        return fallback;
    // Device names, alone or before an extension, even with spaces before the dot.
    const int dot = name.indexOf('.');
    const QString stem = (dot < 0 ? name : name.left(dot)).trimmed().toUpper();
    static const QStringList devices = {"CON", "PRN", "AUX", "NUL", "CONIN$", "CONOUT$"};
    const bool numbered = stem.size() == 4 && (stem.startsWith("COM") || stem.startsWith("LPT"))
                          && (QString("123456789").contains(stem[3])
                              || QString::fromUtf8("¹²³").contains(stem[3]));
    if (devices.contains(stem) || numbered)
        name.insert(dot < 0 ? name.size() : dot, '_');
    return name;
}

QStringList BackupSet::sourceLabels() const
{
    BackupSet fixed = *this;
    fixed.fixLabels();
    QStringList out;
    for (const QString &src : sources)
        out << fixed.labels.value(labelKey(src));
    return out;
}

void BackupSet::fixLabels(const QStringList &reserved, const QString &thisComputer)
{
    QHash<QString, QString> kept;
    QStringList used = keptFolders;
    for (const QString &src : sources) {
        const QString key = labelKey(src);
        const QString label = labels.value(key);
        if (!label.isEmpty() && !kept.contains(key) && !used.contains(label, Qt::CaseInsensitive)) {
            kept.insert(key, label);
            used << label;
        }
    }
    // New sources (and every source of a set saved before labels existed, which gives the
    // same names as before): folder name, "(2)", "(3)" ... on a clash.
    for (const QString &src : sources) {
        const QString key = labelKey(src);
        if (kept.contains(key))
            continue;
        // A folder of the computer may be called "Фото." or "CON" (made through "\\?\"): its
        // subfolder on the drive gets a name Explorer can open.
        QString base = safeFolderName(QFileInfo(QDir::cleanPath(src)).fileName(),
                                      QString("Диск %1").arg(src.left(1).toUpper()));
        if (reserved.contains(base, Qt::CaseInsensitive) && !thisComputer.isEmpty())
            base = QString("%1 (%2)").arg(base, thisComputer);
        QString label = base;
        int k = 2;
        // Never the name of a service folder of the program («_Версії», «_Видалені»).
        while (used.contains(label, Qt::CaseInsensitive) || reserved.contains(label, Qt::CaseInsensitive)
               || isServiceFolder(label))
            label = QString("%1 (%2)").arg(base).arg(k++);
        kept.insert(key, label);
        used << label;
    }
    labels = kept;
}

bool BackupSet::scheduleDue(const QDateTime &now) const
{
    if (mode != Scheduled)
        return false;
    if (period == Hourly)
        return !lastRun.isValid() || lastRun.secsTo(now) >= qint64(everyHours) * 3600;
    QDateTime slot(now.date(), at);
    if (period == Daily) {
        if (slot > now)
            slot = slot.addDays(-1);
    } else {
        int back = (now.date().dayOfWeek() - weekday + 7) % 7;
        slot = QDateTime(now.date().addDays(-back), at);
        if (slot > now)
            slot = slot.addDays(-7);
    }
    return !lastRun.isValid() || lastRun < slot;
}

QDateTime BackupSet::nextRun(const QDateTime &now) const
{
    if (mode != Scheduled)
        return {};
    if (scheduleDue(now))
        return now;
    if (period == Hourly)
        return lastRun.addSecs(qint64(everyHours) * 3600);
    QDateTime slot(now.date(), at);
    if (period == Daily)
        return slot > now ? slot : slot.addDays(1);
    const int ahead = (weekday - now.date().dayOfWeek() + 7) % 7;
    slot = QDateTime(now.date().addDays(ahead), at);
    return slot > now ? slot : slot.addDays(7);
}

QVector<QPair<QString, QStringList>> excludePresets()
{
    return {
        {"Проєкт Qt/C++", {"build-*", "*.pro.user", "*.pro.user.*", "CMakeLists.txt.user",
                           ".qmake.stash", "*.o", "*.obj"}},
        {"Python", {"__pycache__", ".venv", "venv", "*.pyc", ".pytest_cache"}},
        {"Node та веб", {"node_modules", ".next", ".parcel-cache"}},
        {"Тимчасові файли", {"*.tmp", "~$*", "Thumbs.db", "desktop.ini", ".DS_Store"}},
        {"Службові теки Git", {".git"}},
    };
}
