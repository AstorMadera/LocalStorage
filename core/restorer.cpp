/*
 * LocalStorage - project folders backup to an external drive
 * File:    restorer.cpp
 * Author:  Astor
 * Created: 13.12.2026   Version: 1.0   Modified: 13.12.2026
 */
#include "restorer.h"
#include "copier.h"
#include "format.h"
#include "platform.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QSet>
#include <QStorageInfo>

#include <algorithm>

static QString clean(const QString &p)
{
    return QDir::cleanPath(QDir::fromNativeSeparators(p));
}

static QString native(const QString &p)
{
    return QDir::toNativeSeparators(p);
}

// path is root or lies below it (both cleaned, case ignored as on Windows).
static bool under(const QString &path, const QString &root)
{
    if (root.isEmpty())
        return false;
    if (path.compare(root, Qt::CaseInsensitive) == 0)
        return true;
    const QString r = root.endsWith('/') ? root : root + '/';
    return path.startsWith(r, Qt::CaseInsensitive);
}

// "C:/", "//server/share/" or "/".
static QString volumeRoot(const QString &path)
{
    const QString p = clean(path);
    if (p.size() >= 2 && p[1] == ':')
        return p.left(2) + '/';
    if (p.startsWith("//")) {
        const QStringList parts = p.mid(2).split('/', Qt::SkipEmptyParts);
        if (parts.size() >= 2)
            return "//" + parts[0] + '/' + parts[1] + '/';
    }
    return "/";
}

static bool rootPresent(const QString &root)
{
    return QDir(root).exists();
}

static bool existsAny(const QString &path)
{
    const QFileInfo fi(path);
    return fi.exists() || fi.isSymLink();
}

// The nearest folder above path that exists.
static QString existingAncestor(QString path)
{
    for (;;) {
        if (QFileInfo(path).isDir())
            return path;
        const QString up = QFileInfo(path).absolutePath();
        if (up == path || up.isEmpty())
            return path;
        path = up;
    }
}

// Where path really is: junctions, symbolic links and mount points followed; empty when it
// does not exist.
static QString canonical(const QString &path)
{
    const QString c = platform::finalPath(path);
    return c.isEmpty() ? QString() : clean(c);
}

static const char *kOnDrive = "веде на диск для копій (через посилання або точку підключення)";

namespace {
// The backup drive as the file system sees it. A folder of the computer can lead onto it by a
// junction, a symbolic link or a volume mounted at a folder; comparing path strings misses
// those, so the nearest existing folder is resolved to its final path and, for a whole
// drive, its volume is compared too.
class DriveGuard
{
public:
    DriveGuard(const QString &guard, const QString &categoryRoot)
    {
        for (const QString &r : {guard, categoryRoot}) {
            if (r.isEmpty())
                continue;
            m_roots << r;
            const QString c = canonical(r);
            if (!c.isEmpty() && !m_roots.contains(c, Qt::CaseInsensitive))
                m_roots << c;
        }
        if (!guard.isEmpty() && volumeRoot(guard).compare(guard.endsWith('/') ? guard : guard + '/',
                                                          Qt::CaseInsensitive) == 0) {
            const QStorageInfo si(guard);
            if (si.isValid())
                m_device = si.device();
        }
    }

    // True when a file written into dir (which need not exist yet) would land on the drive.
    // Cached per folder: for the plan, made before anything exists.
    bool blocks(const QString &dir)
    {
        const auto d = m_byDir.constFind(dir);
        if (d != m_byDir.cend())
            return d.value();
        bool b = onDrive(clean(dir));
        if (!b) {
            const QString base = existingAncestor(clean(dir));
            auto a = m_byBase.constFind(base);
            if (a == m_byBase.cend())
                a = m_byBase.insert(base, resolvesOnDrive(base));
            b = a.value();
        }
        m_byDir.insert(dir, b);
        return b;
    }
    // The same for a folder as it is now (just made), never cached.
    bool blocksNow(const QString &dir) { return onDrive(clean(dir)) || resolvesOnDrive(dir); }

private:
    bool onDrive(const QString &path) const
    {
        for (const QString &r : m_roots)
            if (under(path, r))
                return true;
        return false;
    }
    bool resolvesOnDrive(const QString &existing) const
    {
        const QString c = canonical(existing);
        if (c.isEmpty())
            return true;   // where it leads is unknown: not written
        if (onDrive(c))
            return true;
        if (!m_device.isEmpty()) {
            const QStorageInfo si(c);
            if (si.isValid() && si.device() == m_device)
                return true;
        }
        return false;
    }

    QStringList m_roots;        // the drive (or category folder) as given and as resolved
    QByteArray m_device;        // volume of a protected whole drive
    QHash<QString, bool> m_byDir, m_byBase;
};
}

static bool isFatFamily(const QString &fs)
{
    const QString f = fs.trimmed().toUpper();
    return f == "FAT" || f == "FAT12" || f == "FAT16" || f == "FAT32" || f == "EXFAT"
           || f == "VFAT" || f == "MSDOS";
}

int RestorePlan::count(RestoreItem::State s) const
{
    return int(std::count_if(items.cbegin(), items.cend(),
                             [s](const RestoreItem &it) { return it.state == s; }));
}

int RestorePlan::conflicts() const
{
    return int(std::count_if(items.cbegin(), items.cend(),
                             [](const RestoreItem &it) { return it.conflict(); }));
}

qint64 RestorePlan::bytes() const
{
    qint64 n = 0;
    for (const RestoreItem &it : items)
        n += it.size;
    return n;
}

static bool isBlocked(const RestoreItem &it, RestorePolicy p)
{
    const bool replacing = p == RestorePolicy::ReplaceAll || p == RestorePolicy::ReplaceIfNewer;
    return replacing && it.conflict() && Restorer::writes(it, p)
           && (it.dstReadOnly || it.dstIsDir);
}

int RestorePlan::toWrite(RestorePolicy p) const
{
    int n = 0;
    for (const RestoreItem &it : items)
        if (Restorer::writes(it, p) && !isBlocked(it, p))
            ++n;
    return n;
}

qint64 RestorePlan::bytesToWrite(RestorePolicy p) const
{
    qint64 n = 0;
    for (const RestoreItem &it : items)
        if (Restorer::writes(it, p) && !isBlocked(it, p))
            n += it.size;
    return n;
}

int RestorePlan::blocked(RestorePolicy p) const
{
    return int(std::count_if(items.cbegin(), items.cend(),
                             [p](const RestoreItem &it) { return isBlocked(it, p); }));
}

int RestorePlan::newDirs() const
{
    return int(std::count_if(dirs.cbegin(), dirs.cend(),
                             [](const QString &d) { return !QFileInfo(d).isDir(); }));
}

int RestorePlan::longPaths() const
{
    return int(std::count_if(items.cbegin(), items.cend(), [](const RestoreItem &it) {
        return it.dst.size() >= Restorer::kLongPath;
    }));
}

QHash<QString, QString> Restorer::originalPlaces(const BackupSet &set, const QStringList &unknown)
{
    QHash<QString, QString> out;
    const QStringList labels = set.sourceLabels();
    for (int i = 0; i < set.sources.size() && i < labels.size(); ++i) {
        if (labels[i].isEmpty() || unknown.contains(labels[i], Qt::CaseInsensitive))
            continue;
        out.insert(labels[i].toLower(), clean(set.sources[i]));
    }
    return out;
}

QString Restorer::mirrorRel(const QString &rel)
{
    QStringList parts = clean(rel).split('/', Qt::SkipEmptyParts);
    if (!parts.isEmpty() && parts.first().compare(deletedFolder(), Qt::CaseInsensitive) == 0) {
        parts = parts.size() > 2 ? parts.mid(2) : QStringList();
    } else if (!parts.isEmpty()
               && parts.first().compare(versionsFolder(), Qt::CaseInsensitive) == 0) {
        // «_Версії/Label/dir/a.txt/2026-12-10 09-30-05.txt» -> "Label/dir/a.txt". A version
        // lies at least two levels below the subfolder: "_Версії/Label/a.txt/<date>".
        if (parts.size() >= 4 && Copier::parseVersionName(parts.last()))
            parts.removeLast();
        parts.removeFirst();
    }
    if (parts.contains("..") || parts.contains("."))
        return {};
    return parts.join('/');
}

QDateTime Restorer::versionAt(const QString &rel)
{
    const QStringList parts = clean(rel).split('/', Qt::SkipEmptyParts);
    QDateTime at;
    if (parts.size() < 4 || parts.first().compare(versionsFolder(), Qt::CaseInsensitive) != 0
        || !Copier::parseVersionName(parts.last(), &at))
        return {};
    return at;
}

QStringList Restorer::versionsOf(const QString &categoryRoot, const QString &rel)
{
    struct Version {
        QString rel;
        QDateTime at;
        int k = 1;
    };
    QVector<Version> found;
    const QString dirRel = versionsFolder() + '/' + clean(rel);
    const QDir dir(QDir(categoryRoot).filePath(dirRel));
    for (const QFileInfo &fi :
         dir.entryInfoList(QDir::Files | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot)) {
        Version v;
        if (!fi.isSymLink() && Copier::parseVersionName(fi.fileName(), &v.at, &v.k)) {
            v.rel = dirRel + '/' + fi.fileName();
            found << v;
        }
    }
    std::sort(found.begin(), found.end(), [](const Version &a, const Version &b) {
        return a.at != b.at ? a.at > b.at : a.k > b.k;
    });
    QStringList out;
    for (const Version &v : std::as_const(found))
        out << v.rel;
    return out;
}

QDateTime Restorer::deletedAt(const QString &rel)
{
    const QStringList parts = clean(rel).split('/', Qt::SkipEmptyParts);
    if (parts.size() < 2 || parts.first().compare(deletedFolder(), Qt::CaseInsensitive) != 0)
        return {};
    return QDateTime::fromString(parts[1], "yyyy-MM-dd HH-mm-ss");
}

QString Restorer::destination(const RestoreTarget &t, const QString &rel)
{
    const QString m = mirrorRel(rel);
    if (m.isEmpty())
        return {};
    if (!t.original())
        return clean(QDir(clean(t.folder)).filePath(m));
    const int slash = m.indexOf('/');
    if (slash <= 0)
        return {};   // a file at the top of the category folder belongs to no subfolder
    const QString place = t.places.value(m.left(slash).toLower());
    if (place.isEmpty())
        return {};
    return clean(QDir(place).filePath(m.mid(slash + 1)));
}

bool Restorer::hourShift(qint64 size, qint64 mtime, qint64 dstSize, qint64 dstMtime)
{
    return size == dstSize && qAbs(qAbs(dstMtime - mtime) - 3600 * 1000LL) <= kSameTimeMs;
}

RestoreItem::State Restorer::classify(qint64 size, qint64 mtime, qint64 dstSize, qint64 dstMtime,
                                      bool fatDrive)
{
    const qint64 d = dstMtime - mtime;
    if (qAbs(d) <= kSameTimeMs)
        return size == dstSize ? RestoreItem::Identical : RestoreItem::Different;
    // FAT keeps local time: after a change to or from summer time the copy shows its files
    // an hour off. Only for a FAT-family drive and the same size.
    if (fatDrive && hourShift(size, mtime, dstSize, dstMtime))
        return RestoreItem::Identical;
    return d > 0 ? RestoreItem::PcNewer : RestoreItem::PcOlder;
}

QString Restorer::keepBothName(const QString &dst, const QDateTime &copyTime)
{
    const QFileInfo fi(dst);
    const QString name = fi.fileName();
    const qsizetype dot = name.lastIndexOf('.');
    const QString base = dot > 0 ? name.left(dot) : name;
    const QString ext = dot > 0 ? name.mid(dot) : QString();
    const QString tag = " (з копії " + copyTime.toString("yyyy-MM-dd HH-mm") + ")";
    const QDir dir(fi.absolutePath());
    for (int k = 1;; ++k) {
        const QString more = tag + (k > 1 ? QString(" (%1)").arg(k) : QString());
        // A file name has at most kMaxName UTF-16 units: the base is shortened (not split
        // inside a surrogate pair), and a very long "extension" is taken as part of it.
        QString b = base, e = ext;
        if (b.size() + more.size() + e.size() > kMaxName && more.size() + e.size() >= kMaxName) {
            b += e;
            e.clear();
        }
        qsizetype room = kMaxName - more.size() - e.size();
        if (b.size() > room) {
            if (room > 0 && b[room - 1].isHighSurrogate())
                --room;
            b.truncate(qMax<qsizetype>(room, 0));
        }
        const QString cand = dir.filePath(b + more + e);
        if (!existsAny(cand))
            return cand;
    }
}

bool Restorer::writes(const RestoreItem &it, RestorePolicy p)
{
    switch (it.state) {
    case RestoreItem::New:
        return true;
    case RestoreItem::Identical:
        return false;
    default:
        break;
    }
    switch (p) {
    case RestorePolicy::KeepBoth:
    case RestorePolicy::ReplaceAll:
        return true;
    case RestorePolicy::ReplaceIfNewer:
        return it.state == RestoreItem::PcOlder;
    case RestorePolicy::Skip:
        break;
    }
    return false;
}

RestorePlan Restorer::plan(const QString &categoryRoot, const QStringList &selected,
                           const RestoreTarget &target, std::atomic_bool *cancel,
                           const std::function<void(int)> &onFile)
{
    RestorePlan p;
    p.categoryRoot = clean(QFileInfo(categoryRoot).absoluteFilePath());
    p.target = target;
    const QString guard = target.protectedRoot.isEmpty() ? p.categoryRoot
                                                         : clean(target.protectedRoot);
    DriveGuard drive(guard, p.categoryRoot);
    if (!QFileInfo(p.categoryRoot).isDir()) {
        p.error = "Копії категорії на диску не знайдено: " + native(p.categoryRoot);
        return p;
    }
    if (!target.original()) {
        const QString f = clean(QFileInfo(target.folder).absoluteFilePath());
        if (under(f, guard) || under(f, p.categoryRoot)) {
            p.error = "Оберіть теку на комп'ютері: на диск для копій файли не відновлюються.";
            return p;
        }
        if (!rootPresent(volumeRoot(f))) {
            p.error = QString("Диск %1 не підключено - оберіть іншу теку.")
                          .arg(native(volumeRoot(f)));
            return p;
        }
        if (drive.blocks(f)) {
            p.error = QString("Тека %1 %2: туди файли не відновлюються. Оберіть іншу теку на "
                              "комп'ютері.")
                          .arg(native(f), QString::fromUtf8(kOnDrive));
            return p;
        }
        p.target.folder = f;
    }
    const bool fat = isFatFamily(target.driveFs);

    const QDir root(p.categoryRoot);
    QSet<QString> seen;
    QHash<QString, int> byDst;
    QHash<QString, bool> roots;
    QStringList unknown, missing;
    int looked = 0;

    auto add = [&](const QFileInfo &fi) {
        if (fi.fileName().endsWith(".lstmp", Qt::CaseInsensitive) || fi.isSymLink())
            return;
        if (onFile && (++looked % 64) == 0)
            onFile(looked);
        const QString src = clean(fi.absoluteFilePath());
        if (!under(src, p.categoryRoot) || seen.contains(src.toLower()))
            return;
        seen.insert(src.toLower());
        const QString rel = root.relativeFilePath(src);
        const QString dst = destination(p.target, rel);
        if (dst.isEmpty()) {
            ++p.unknownFiles;
            const QString m = mirrorRel(rel);
            const QString label = m.contains('/') ? m.left(m.indexOf('/')) : QString();
            const QString shown = label.isEmpty() ? "файли поза підтеками" : label;
            if (!unknown.contains(shown, Qt::CaseInsensitive))
                unknown << shown;
            return;
        }
        if (under(dst, guard) || under(dst, p.categoryRoot)) {
            p.error = "Місце відновлення " + native(dst) + " лежить на диску для копій: "
                      "туди файли не відновлюються. Оберіть теку на комп'ютері.";
            return;
        }
        const QString vr = volumeRoot(dst);
        auto r = roots.constFind(vr);
        if (r == roots.cend())
            r = roots.insert(vr, rootPresent(vr));
        if (!r.value()) {
            ++p.missingFiles;
            if (!missing.contains(native(vr)))
                missing << native(vr);
            return;
        }
        if (drive.blocks(QFileInfo(dst).absolutePath())) {
            p.error = QString("Місце відновлення %1 %2: туди файли не відновлюються. Оберіть "
                              "«Відновити в теку...» і теку на комп'ютері.")
                          .arg(native(dst), QString::fromUtf8(kOnDrive));
            return;
        }
        RestoreItem it;
        it.src = src;
        it.rel = rel;
        it.dst = dst;
        it.size = fi.size();
        it.mtime = fi.lastModified().toMSecsSinceEpoch();
        const QFileInfo di(dst);
        if (di.exists() || di.isSymLink()) {
            it.dstIsDir = di.isDir();
            it.dstSize = it.dstIsDir ? 0 : di.size();
            it.dstMtime = di.lastModified().toMSecsSinceEpoch();
            it.dstReadOnly = !it.dstIsDir && !di.isWritable();
            it.state = it.dstIsDir ? RestoreItem::Different
                                   : classify(it.size, it.mtime, it.dstSize, it.dstMtime, fat);
        }
        // One place chosen twice (a file and its older versions in «_Видалені»): the newest wins.
        const QString key = dst.toLower();
        const auto d = byDst.constFind(key);
        if (d != byDst.cend()) {
            ++p.duplicates;
            if (it.mtime > p.items[d.value()].mtime)
                p.items[d.value()] = it;
            return;
        }
        byDst.insert(key, p.items.size());
        p.items << it;
    };
    // An empty folder of the copy (a folder of the computer without files to copy).
    auto addDir = [&](const QFileInfo &fi) {
        if (fi.isSymLink() || fi.isJunction()
            || !QDir(fi.absoluteFilePath())
                    .isEmpty(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System))
            return;
        const QString path = clean(fi.absoluteFilePath());
        if (!under(path, p.categoryRoot) || path.compare(p.categoryRoot, Qt::CaseInsensitive) == 0)
            return;
        const QString rel = root.relativeFilePath(path);
        if (topFolder(rel).compare(versionsFolder(), Qt::CaseInsensitive) == 0)
            return;
        const QString dst = destination(p.target, rel);
        if (dst.isEmpty() || under(dst, guard) || under(dst, p.categoryRoot)
            || !rootPresent(volumeRoot(dst)) || drive.blocks(dst))
            return;
        if (!p.dirs.contains(dst, Qt::CaseInsensitive))
            p.dirs << dst;
    };

    for (const QString &s : selected) {
        if (!p.error.isEmpty())
            break;
        if (cancel && *cancel) {
            p.cancelled = true;
            return p;
        }
        const QFileInfo fi(s);
        if (fi.isDir()) {
            if (!platform::canListDir(fi.absoluteFilePath()))
                p.readErrors << native(fi.absoluteFilePath());
            else
                addDir(fi);
            QDirIterator it(fi.absoluteFilePath(),
                            QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System,
                            QDirIterator::Subdirectories);
            while (it.hasNext() && p.error.isEmpty()) {
                if (cancel && *cancel) {
                    p.cancelled = true;
                    return p;
                }
                const QFileInfo e = it.nextFileInfo();
                if (e.isDir()) {
                    if (!e.isSymLink() && !platform::canListDir(e.absoluteFilePath()))
                        p.readErrors << native(e.absoluteFilePath());
                    else
                        addDir(e);
                } else {
                    add(e);
                }
            }
        } else if (fi.isFile()) {
            add(fi);
        }
    }
    if (!p.error.isEmpty()) {
        p.items.clear();
        p.dirs.clear();
        return p;
    }
    p.dirs.sort(Qt::CaseInsensitive);
    if (onFile)
        onFile(looked);
    std::sort(p.items.begin(), p.items.end(), [](const RestoreItem &a, const RestoreItem &b) {
        return a.dst.compare(b.dst, Qt::CaseInsensitive) < 0;
    });
    for (const RestoreItem &it : std::as_const(p.items))
        if (it.state == RestoreItem::Identical && qAbs(it.dstMtime - it.mtime) > kSameTimeMs)
            ++p.hourShifted;
    p.unknownPlace = unknown;
    p.missingRoots = missing;
    return p;
}

QString Restorer::checkSpace(const RestorePlan &plan, RestorePolicy p)
{
    QHash<QString, QString> volumeOf;   // parent folder -> volume root
    QHash<QString, qint64> need;
    QStringList order;
    for (const RestoreItem &it : plan.items) {
        if (!writes(it, p) || isBlocked(it, p))
            continue;
        const QString vr = volumeRoot(it.dst);
        if (!rootPresent(vr))
            return QString("Диск %1 не підключено - відновити туди файли не можна.")
                .arg(native(vr));
        const QString parent = QFileInfo(it.dst).absolutePath();
        auto v = volumeOf.constFind(parent);
        if (v == volumeOf.cend())
            v = volumeOf.insert(parent, QStorageInfo(existingAncestor(parent)).rootPath());
        if (!need.contains(v.value()))
            order << v.value();
        // Whole clusters, and the whole file even when it replaces one: the temp file and the
        // old file exist side by side until the replace.
        need[v.value()] += (it.size + 4095) / 4096 * 4096;
    }
    for (const QString &vol : order) {
        const QStorageInfo si(vol);
        if (!si.isValid() || !si.isReady())
            return QString("Диск %1 недоступний.").arg(native(vol));
        if (si.isReadOnly())
            return QString("Диск %1 доступний лише для читання - відновити туди файли не можна.")
                .arg(native(vol));
        if (need.value(vol) > si.bytesAvailable())
            return QString("Недостатньо місця на диску %1: потрібно %2, вільно %3. "
                           "Звільніть місце або оберіть іншу теку.")
                .arg(native(vol), fmt::size(need.value(vol)), fmt::size(si.bytesAvailable()));
    }
    return {};
}

// Makes dir and notes the folders it had to create, top first.
static bool makePath(const QString &dir, QStringList *created)
{
    QStringList missing;
    for (QString d = dir; !existsAny(d);) {
        missing.prepend(d);
        const QString up = QFileInfo(d).absolutePath();
        if (up == d || up.isEmpty())
            break;
        d = up;
    }
    if (!QDir().mkpath(dir) || !QFileInfo(dir).isDir())
        return false;
    *created << missing;
    return true;
}

// Copies the file to a temp file next to target, then puts it in place in one step.
static bool copyOne(const RestoreItem &it, const QString &target, bool replace,
                    std::atomic_bool *cancel, const std::function<void(qint64)> &onChunk,
                    QString *error)
{
    QFile in(it.src);
    if (!in.open(QIODevice::ReadOnly)) {
        *error = "Не вдалося прочитати файл на диску для копій: " + in.errorString();
        return false;
    }
    // A short name: "<target>.lstmp" would not fit for a name of 250+ characters.
    const QString tmp = Copier::tempPath(target);
    QFile out(tmp);
    if (!out.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
        *error = "Не вдалося створити файл: " + out.errorString();
        return false;
    }
    auto fail = [&](const QString &why) {
        *error = why;
        out.close();
        QFile::remove(tmp);
        return false;
    };
    QByteArray buf(Restorer::kChunk, Qt::Uninitialized);
    qint64 read = 0;
    for (;;) {
        if (cancel && *cancel)
            return fail("Скасовано");
        const qint64 n = in.read(buf.data(), buf.size());
        if (n < 0)
            return fail("Помилка читання з диска для копій: " + in.errorString());
        if (n == 0)
            break;
        read += n;
        if (out.write(buf.constData(), n) != n)
            return fail("Помилка запису: " + out.errorString());
        if (onChunk)
            onChunk(n);
    }
    in.close();
    if (read != it.size)
        return fail("Файл на диску для копій змінився або прочитався не повністю");
    if (!out.flush())
        return fail("Помилка запису: " + out.errorString());
    if (!out.setFileTime(QDateTime::fromMSecsSinceEpoch(it.mtime),
                         QFileDevice::FileModificationTime))
        return fail("Не вдалося встановити час зміни файла");
    out.close();
    if (out.error() != QFileDevice::NoError) {
        QFile::remove(tmp);
        *error = "Помилка запису: " + out.errorString();
        return false;
    }
    if (replace) {
        if (!platform::replaceFile(tmp, target, error)) {
            QFile::remove(tmp);
            return false;
        }
    } else if (!QFile::rename(tmp, target)) {
        // Fails when something took the name meanwhile: nothing is overwritten.
        QFile::remove(tmp);
        *error = existsAny(target) ? "Файл з такою назвою з'явився під час відновлення"
                                   : "Не вдалося перейменувати тимчасовий файл";
        return false;
    }
    return true;
}

RestoreResult Restorer::run(const RestorePlan &plan, RestorePolicy p, std::atomic_bool *cancel,
                            const ProgressFn &progress)
{
    RestoreResult r;
    QVector<int> todo;
    qint64 total = 0;
    for (int i = 0; i < plan.items.size(); ++i) {
        if (writes(plan.items[i], p)) {
            todo << i;
            total += plan.items[i].size;
        }
    }
    r.skipped = plan.items.size() - todo.size();
    const bool replacing = p == RestorePolicy::ReplaceAll || p == RestorePolicy::ReplaceIfNewer;
    const int count = todo.size();
    qint64 done = 0;
    QStringList created;
    DriveGuard drive(plan.target.protectedRoot.isEmpty() ? plan.categoryRoot
                                                         : clean(plan.target.protectedRoot),
                     plan.categoryRoot);
    QHash<QString, bool> verdict;   // folder -> refused (it leads onto the drive)
    const QString refused = QString("Тека на комп'ютері %1 - файл не відновлено, на диску для "
                                    "копій нічого не змінено")
                                .arg(QString::fromUtf8(kOnDrive));

    for (int k = 0; k < count; ++k) {
        if (cancel && *cancel) {
            r.cancelled = true;
            break;
        }
        const RestoreItem &it = plan.items[todo[k]];
        if (progress)
            progress(done, total, k, count, it.dst);
        const qint64 before = done;
        auto failed = [&](const QString &why) {
            QString msg = why;
            // A hint only: long paths and names up to 255 characters are written fine, but
            // some drives and programs still stop at 260.
            if (it.dst.size() >= kLongPath)
                msg += QString(". Шлях до файла довгий (%1): якщо причина в цьому, оберіть для "
                               "відновлення теку з коротшим шляхом")
                           .arg(fmt::plural(int(it.dst.size()), "символ", "символи",
                                            "символів"));
            r.errors.append({native(it.dst), msg});
            done = before + it.size;
        };

        // The destination as it is now. Anything that differs from what the plan showed is
        // never overwritten: the copy is put next to it under another name.
        QString target = it.dst;
        bool replace = false;
        const QFileInfo now(it.dst);
        if (now.exists() || now.isSymLink()) {
            const bool asShown = it.state != RestoreItem::New && now.isDir() == it.dstIsDir
                                 && (it.dstIsDir
                                     || (now.size() == it.dstSize
                                         && now.lastModified().toMSecsSinceEpoch() == it.dstMtime));
            if (asShown && replacing) {
                if (it.dstIsDir) {
                    failed("На комп'ютері на цьому місці тека з такою ж назвою - не замінено");
                    continue;
                }
                if (!now.isWritable()) {
                    failed("Файл на комп'ютері лише для читання - не замінено. Зніміть атрибут "
                           "«Лише для читання» або оберіть «Зберегти обидва»");
                    continue;
                }
                replace = true;
            } else {
                target = keepBothName(it.dst, QDateTime::fromMSecsSinceEpoch(it.mtime));
            }
        }

        const QString dir = QFileInfo(target).absolutePath();
        // Checked again now, not only in the plan: a folder may have become a junction
        // since. Before anything is made (no folder on the drive either) and once more as
        // made; then the answer is kept for the folder.
        auto v = verdict.constFind(dir);
        if (v == verdict.cend() && drive.blocks(dir))
            v = verdict.insert(dir, true);
        if (v != verdict.cend() && v.value()) {
            if (!rootPresent(volumeRoot(target))) {   // unknown because the drive is gone
                r.destLost = true;
                failed(QString("Диск %1 від'єднано").arg(native(volumeRoot(target))));
                break;
            }
            failed(refused);
            continue;
        }
        if (!makePath(dir, &created)) {
            if (!rootPresent(volumeRoot(target))) {
                r.destLost = true;
                failed(QString("Диск %1 від'єднано").arg(native(volumeRoot(target))));
                break;
            }
            failed("Не вдалося створити теку " + native(dir));
            continue;
        }
        if (v == verdict.cend()) {
            const bool blocked = drive.blocksNow(dir);
            verdict.insert(dir, blocked);
            if (blocked) {
                failed(refused);
                continue;
            }
        }
        QString err;
        const bool ok = copyOne(it, target, replace, cancel,
                                [&](qint64 n) {
                                    done += n;
                                    if (progress)
                                        progress(done, total, k, count, it.dst);
                                },
                                &err);
        if (ok) {
            if (target == it.dst)
                ++r.restored;
            else
                ++r.keptBoth;
            if (replace)
                ++r.replaced;
            r.bytes += it.size;
            r.written << target;
            done = before + it.size;
        } else if (cancel && *cancel) {
            r.cancelled = true;
            break;
        } else if (!QFileInfo(plan.categoryRoot).isDir()) {
            r.sourceLost = true;
            failed("Диск для копій від'єднано");
            break;
        } else if (!rootPresent(volumeRoot(target))) {
            r.destLost = true;
            failed(QString("Диск %1 від'єднано").arg(native(volumeRoot(target))));
            break;
        } else {
            failed(err);
        }
    }
    if (progress)
        progress(done, total, count, count, QString());
    // Folders this run made and left empty (cancelled, failed) go away; nothing else is removed.
    for (int i = created.size() - 1; i >= 0; --i)
        QDir().rmdir(created[i]);
    // Then the empty folders of the copy, whatever the policy: a folder never replaces
    // anything. The same checks as for a file's folder, before and after it is made.
    if (r.cancelled || r.sourceLost || r.destLost)
        return r;
    for (const QString &dir : plan.dirs) {
        if (cancel && *cancel) {
            r.cancelled = true;
            break;
        }
        const QFileInfo now(dir);
        if (now.isDir())
            continue;
        if (now.exists() || now.isSymLink()) {
            r.errors.append({native(dir), "На цьому місці файл з такою назвою - порожню теку не "
                                          "створено"});
            continue;
        }
        if (!rootPresent(volumeRoot(dir))) {
            r.destLost = true;
            r.errors.append({native(dir), QString("Диск %1 від'єднано")
                                              .arg(native(volumeRoot(dir)))});
            break;
        }
        if (drive.blocks(dir)) {
            r.errors.append({native(dir), refused});
            continue;
        }
        QStringList made;
        if (!makePath(dir, &made)) {
            r.errors.append({native(dir), "Не вдалося створити теку " + native(dir)});
            continue;
        }
        if (drive.blocksNow(dir)) {
            for (int i = made.size() - 1; i >= 0; --i)
                QDir().rmdir(made[i]);
            r.errors.append({native(dir), refused});
            continue;
        }
        ++r.dirsMade;
    }
    return r;
}
