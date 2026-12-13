/*
 * LocalStorage - project folders backup to an external drive
 * File:    folderguard.cpp
 * Author:  Astor
 * Created: 12.12.2026   Version: 1.0   Modified: 12.12.2026
 */
#include "folderguard.h"
#include "drivewatcher.h"
#include "platform.h"
#include "types.h"

#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QMutex>

namespace FolderGuard {

bool Check::blocks() const
{
    return state == State::Unknown || state == State::OtherOrigin || state == State::OtherCategory
           || state == State::OtherComputer || state == State::Unreadable;
}

bool samePath(const QString &a, const QString &b)
{
    return QDir::cleanPath(QDir::fromNativeSeparators(a))
               .compare(QDir::cleanPath(QDir::fromNativeSeparators(b)), Qt::CaseInsensitive)
           == 0;
}

CopyInfo copyInfo(const Manifest &m)
{
    return {m.origins, m.foldersWithFiles()};
}

CopyInfo copyInfo(const QString &driveRoot, const QString &setId)
{
    struct Cached {
        qint64 size = -1;
        QDateTime mtime;
        CopyInfo info;
    };
    static QMutex lock;
    static QHash<QString, Cached> cache;

    const QString path = marker::manifestPath(driveRoot, setId);
    const QFileInfo fi(path);
    if (fi.isFile()) {
        QMutexLocker l(&lock);
        const auto it = cache.constFind(path);
        if (it != cache.cend() && it->size == fi.size() && it->mtime == fi.lastModified())
            return it->info;
    }
    // Not there (no sync yet): owns nothing. There but not readable (no access, damaged, a
    // folder in its place): unknown - never taken for "owns nothing".
    Manifest m;
    if (!m.load(path)) {
        CopyInfo unknown;
        unknown.unreadable = true;
        return unknown;
    }
    if (!fi.isFile())
        return copyInfo(m);
    Cached c{fi.size(), fi.lastModified(), copyInfo(m)};
    QMutexLocker l(&lock);
    cache.insert(path, c);
    return c.info;
}

static QString originText(const Manifest::Origin &o)
{
    QString t = QDir::toNativeSeparators(o.path);
    if (!o.computerId.isEmpty() && !marker::isThisComputer(o.computerId))
        t += " (комп'ютер «" + o.computerName + "»)";
    return t;
}

static QString claimText(const marker::DriveCategory &c, const QString &label)
{
    const QStringList labels = c.set.sourceLabels();
    const int i = labels.indexOf(label);
    const QString what = i >= 0 ? QDir::toNativeSeparators(c.set.sources[i])
                                : QString("збережена копія");
    if (c.otherComputer())
        return QString("комп'ютер «%1», категорія «%2»: %3").arg(c.computerName, c.set.name, what);
    return QString("категорія «%1» (видалена з програми або зі старої версії): %2")
        .arg(c.set.name, what);
}

static QString unreadableText(const BackupSet &set)
{
    return QString("список файлів копії категорії «%1» не вдалося прочитати").arg(set.name);
}

Check checkOne(const BackupSet &set, int i, const QString &driveRoot, const CopyInfo &info,
               const QVector<marker::DriveCategory> &sharing)
{
    const QString label = set.sourceLabels().value(i);
    const QString key = label.toLower();
    Check c;
    const marker::DriveCategory *claimant = nullptr;
    for (const marker::DriveCategory &other : sharing) {
        const QStringList theirs = other.set.sourceLabels() + other.set.keptFolders;
        if (theirs.contains(label, Qt::CaseInsensitive) && (!claimant || other.otherComputer()))
            claimant = &other;
    }
    const auto origin = info.origins.constFind(key);
    const QString sub = QDir(QDir(driveRoot).filePath(set.folderOnDrive())).filePath(label);
    if (claimant && claimant->otherComputer()) {
        c.state = State::OtherComputer;
        c.owner = claimText(*claimant, label);
    } else if (info.unreadable) {
        // The manifest would tell whether the subfolder is this folder's, another one's of
        // this category or nobody's: without it nothing there is written to, adopted (a
        // choice made before included) or renamed. Nothing there and unclaimed: nothing to
        // lose (the sync itself stops on the unreadable manifest).
        if (claimant || QFileInfo::exists(sub)) {
            c.state = State::Unreadable;
            c.owner = unreadableText(set);
        }
        return c;
    } else if (origin != info.origins.cend()) {
        const bool mine = samePath(origin->path, set.sources[i])
                          && (origin->computerId.isEmpty()
                              || marker::isThisComputer(origin->computerId));
        c.state = mine ? State::Ours : State::OtherOrigin;
        if (!mine)
            c.owner = originText(*origin);
    } else if (info.withFiles.contains(key)) {
        c.state = State::Ours;   // copied before origins were recorded (0.10 and older)
    } else if (claimant) {
        c.state = State::OtherCategory;
        c.owner = claimText(*claimant, label);
    } else if (const QFileInfo fi(sub); fi.exists() && !(fi.isDir() && onlyTemps(fi.filePath()))) {
        // A folder with only temps or nothing (a run stopped before the first file was in
        // place and the manifest saved) is not someone's copy.
        c.state = State::Unknown;
        c.owner = "скопійована вручну або іншою програмою";
    }
    if (c.canAdopt() && set.adoptFolders.contains(label, Qt::CaseInsensitive))
        c.state = State::Adopted;
    return c;
}

QVector<Check> check(const BackupSet &set, const QString &driveRoot, const CopyInfo &info)
{
    const QVector<marker::DriveCategory> sharing = marker::sharing(driveRoot, set);
    QVector<Check> out;
    for (int i = 0; i < set.sources.size(); ++i)
        out << checkOne(set, i, driveRoot, info, sharing);
    return out;
}

QVector<Check> check(const BackupSet &set, const QString &driveRoot)
{
    return check(set, driveRoot, copyInfo(driveRoot, set.id));
}

QString message(const BackupSet &set, int i, const Check &c)
{
    const QString label = set.sourceLabels().value(i);
    const QString src = QDir::toNativeSeparators(set.sources.value(i));
    QString why;
    switch (c.state) {
    case State::Unreadable:
        return QString("Теку %1 не синхронізовано: %2, тож невідомо, чия підтека «%3» на диску. "
                       "Копію на диску не змінено. Перевірте диск і спробуйте ще раз.")
            .arg(src, unreadableText(set), label);
    case State::Unknown:
        why = QString("на диску вже є тека «%1», яку синхронізувала не ця тека (%2)")
                  .arg(label, c.owner);
        break;
    case State::OtherOrigin:
        why = QString("у підтеці «%1» на диску лежить копія іншої теки: %2").arg(label, c.owner);
        break;
    case State::OtherCategory:
    case State::OtherComputer:
        why = QString("підтеку «%1» на диску використовує %2").arg(label, c.owner);
        break;
    default:
        return {};
    }
    QString what = c.state == State::OtherComputer
                       ? "Оберіть у дереві тек «Копіювати в окрему підтеку»."
                       : "Оберіть у дереві тек: синхронізувати в наявну підтеку або в окрему.";
    return QString("Теку %1 не синхронізовано: %2. Копію на диску не змінено. %3")
        .arg(src, why, what);
}

bool onlyTemps(const QString &dir, int maxDirs, int maxEntries)
{
    // The copier writes one file at a time and makes only the folders on its path, so a run
    // stopped before its first file was in place leaves one chain of folders and a temp or
    // two. A copy by hand nearly always shows a real file in its first listings. Past the
    // limits the folder is taken for a copy: the user can still adopt it.
    QStringList queue{dir};
    int entries = 0;
    for (int listed = 0; !queue.isEmpty(); ++listed) {
        if (listed >= maxDirs)
            return false;
        // A folder that cannot be listed (no access: a drive from another Windows, say) lists
        // as empty, yet may hold anything: never a leftover. One that is not there holds
        // nothing.
        const QString path = queue.takeFirst();
        if (!platform::canListDir(path) && QFileInfo::exists(path))
            return false;
        QDirIterator it(path,
                        QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System);
        while (it.hasNext()) {
            const QFileInfo fi = it.nextFileInfo();
            if (++entries > maxEntries)
                return false;
            if (fi.isSymLink() || fi.isJunction())
                return false;   // a link or shortcut is never written by the copier
            if (fi.isDir())
                queue << fi.filePath();
            else if (!fi.fileName().endsWith(".lstmp", Qt::CaseInsensitive))
                return false;
        }
    }
    return true;
}

QString freeName(const BackupSet &set, const QString &driveRoot, const QString &base)
{
    QStringList used = set.sourceLabels() + set.keptFolders + serviceFolders();
    for (const marker::DriveCategory &c : marker::sharing(driveRoot, set))
        used << c.set.sourceLabels() << c.set.keptFolders;
    const QDir dest(QDir(driveRoot).filePath(set.folderOnDrive()));
    used << dest.entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System);
    QString name = base;
    for (int k = 2; used.contains(name, Qt::CaseInsensitive); ++k)
        name = QString("%1 (%2)").arg(base).arg(k);
    return name;
}

} // namespace FolderGuard
