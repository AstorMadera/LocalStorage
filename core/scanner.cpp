/*
 * LocalStorage - project folders backup to an external drive
 * File:    scanner.cpp
 * Author:  Astor
 * Created: 04.12.2026   Version: 1.2   Modified: 13.12.2026
 */
#include "scanner.h"
#include "platform.h"

#include <QDir>
#include <QDirIterator>
#include <QFileInfo>

#include <algorithm>

// False for text holding a character that QString (Unicode 15.1) and the regex (PCRE2)
// fold differently when case is ignored: U+0390 / U+1FD3, U+03B0 / U+1FE3, U+FB05 / U+FB06.
// Every other character folds alike (tst_speedscan, excludesCaseAsRegex).
static bool foldsAlike(const QString &text)
{
    for (const QChar c : text) {
        switch (c.unicode()) {
        case 0x0390: case 0x03B0: case 0x1FD3: case 0x1FE3: case 0xFB05: case 0xFB06:
            return false;
        default:
            break;
        }
    }
    return true;
}

ExcludeMatcher::ExcludeMatcher(const QStringList &patterns)
{
    for (QString p : patterns) {
        p = p.trimmed();
        if (p.isEmpty() || p.startsWith('#'))
            continue;
        p.replace('\\', '/');
        const bool byPath = p.contains('/');
        if (p.endsWith('/'))
            p.chop(1);
        // A name holds no '/' (nor '\'), so '*' in a name pattern is any text: patterns made
        // of text and '*' at the ends only are compared as text, much faster than a regex.
        // Case is ignored as the regex does it (foldsAlike).
        if (!byPath && !p.contains('?') && !p.contains('[') && !p.contains(']')
            && foldsAlike(p)) {
            const int stars = int(p.count('*'));
            if (stars == 0) {
                m_equal << p;
                continue;
            }
            if (stars == 1 && p.startsWith('*')) {
                m_suffix << p.mid(1);
                continue;
            }
            if (stars == 1 && p.endsWith('*')) {
                m_prefix << p.left(p.size() - 1);
                continue;
            }
            if (stars == 2 && p.size() > 2 && p.startsWith('*') && p.endsWith('*')) {
                m_contains << p.mid(1, p.size() - 2);
                continue;
            }
        }
        QRegularExpression re(QRegularExpression::wildcardToRegularExpression(
                                  p, QRegularExpression::UnanchoredWildcardConversion),
                              QRegularExpression::CaseInsensitiveOption);
        re.setPattern("^(?:" + re.pattern() + ")$");
        (byPath ? m_byPath : m_byName) << re;
    }
}

bool ExcludeMatcher::excluded(const QString &name, const QString &rel) const
{
    for (const QString &s : m_equal)
        if (name.size() == s.size() && name.compare(s, Qt::CaseInsensitive) == 0)
            return true;
    for (const QString &s : m_suffix)
        if (name.endsWith(s, Qt::CaseInsensitive))
            return true;
    for (const QString &s : m_prefix)
        if (name.startsWith(s, Qt::CaseInsensitive))
            return true;
    for (const QString &s : m_contains)
        if (name.contains(s, Qt::CaseInsensitive))
            return true;
    for (const auto &re : m_byName)
        if (re.match(name).hasMatch())
            return true;
    for (const auto &re : m_byPath)
        if (re.match(rel).hasMatch())
            return true;
    return false;
}

namespace {
struct DirLists {
    QStringList *all = nullptr;
    QStringList *empty = nullptr;
};
}

// Whether QFileInfo::absoluteFilePath() of dirPath + '/' + name is that path unchanged: an
// absolute, clean "X:/..." path with an upper-case drive letter.
static bool plainPath(const QString &dirPath)
{
    return dirPath.size() >= 3 && dirPath[0] >= 'A' && dirPath[0] <= 'Z' && dirPath[1] == ':'
           && dirPath[2] == '/' && QDir::cleanPath(dirPath) == dirPath;
}

// The path of name in dirPath as QFileInfo::absoluteFilePath() gives it (what the scanner
// has always given): joined for a plain path, else through QFileInfo (relative path,
// lower-case drive letter, network path).
static QString childPath(const QString &dirPath, bool plain, const QString &name)
{
    const QString path = dirPath.endsWith('/') ? dirPath + name : dirPath + '/' + name;
    return plain ? path : QFileInfo(path).absoluteFilePath();
}

namespace {
// One entry of a folder as the scanner takes it.
struct Item {
    QString name;
    bool link = false;   // symbolic link or junction: not followed
    bool isDir = false;
    bool isFile = false;
    qint64 size = 0;
    qint64 mtime = 0;
    QString path;        // empty: childPath()
    bool listed = false; // size and time from the folder's listing (Scanner::Mode)
};
}

// The entry as QFileInfo gives it, which is what the scanner always took.
static Item fromInfo(const QFileInfo &fi)
{
    Item it;
    it.name = fi.fileName();
    // isSymLink() would also be true for .lnk shortcuts, which are copied as files.
    it.link = fi.isSymbolicLink() || fi.isJunction();
    if (it.link)
        return it;
    it.isDir = fi.isDir();
    it.isFile = fi.isFile();
    it.path = fi.absoluteFilePath();
    if (!it.isDir) {
        it.size = fi.size();
        it.mtime = fi.lastModified().toMSecsSinceEpoch();
    }
    return it;
}

// A name Windows takes for a device without "\\?\": "nul.txt", "CON", "com1.log", "Aux .txt".
static bool deviceName(const QString &name)
{
    const ushort first = name.isEmpty() ? 0 : name[0].unicode() | 0x20;   // ASCII lower case
    if (first != 'c' && first != 'p' && first != 'a' && first != 'n' && first != 'l')
        return false;
    qsizetype end = name.indexOf('.');
    if (end < 0)
        end = name.size();
    while (end > 0 && name[end - 1] == ' ')
        --end;
    if (end < 3 || end > 7)
        return false;
    const QString base = name.left(end);
    if (base.size() == 3)
        return base.compare(QLatin1String("CON"), Qt::CaseInsensitive) == 0
               || base.compare(QLatin1String("PRN"), Qt::CaseInsensitive) == 0
               || base.compare(QLatin1String("AUX"), Qt::CaseInsensitive) == 0
               || base.compare(QLatin1String("NUL"), Qt::CaseInsensitive) == 0;
    if (base.size() == 4) {
        const ushort d = base[3].unicode();
        return (base.startsWith(QLatin1String("COM"), Qt::CaseInsensitive)
                || base.startsWith(QLatin1String("LPT"), Qt::CaseInsensitive))
               && ((d >= '0' && d <= '9') || d == 0xB9 || d == 0xB2 || d == 0xB3);
    }
    return base.compare(QLatin1String("CONIN$"), Qt::CaseInsensitive) == 0
           || base.compare(QLatin1String("CONOUT$"), Qt::CaseInsensitive) == 0
           || base.compare(QLatin1String("CLOCK$"), Qt::CaseInsensitive) == 0;
}

// An entry of the folder's listing, with no query of its own. Except, taken through QFileInfo
// as always (one query each, rare names): a .lnk shortcut, as QFileInfo gives it its target's
// kind, size and time (the verifier reads the copy the same way); a name ending in a dot or a
// space, and a device name, as Windows trims or turns those in a path, so QFileInfo finds no
// such file (or another one) and the scanner never took them.
static Item takeEntry(const platform::DirEntry &fe, const QString &dirPath, bool plain)
{
    if (fe.isLink) {
        Item it;
        it.name = fe.name;
        it.link = true;
        return it;
    }
    const QChar last = fe.name.isEmpty() ? QChar() : fe.name.back();
    if (last == '.' || last == ' ' || fe.name.endsWith(QLatin1String(".lnk"), Qt::CaseInsensitive)
        || deviceName(fe.name))
        return fromInfo(QFileInfo(childPath(dirPath, plain, fe.name)));
    Item it;
    it.name = fe.name;
    it.isDir = fe.isDir;
    it.isFile = !fe.isDir;
    it.size = fe.size;
    it.mtime = fe.mtimeMs;
    it.listed = true;
    return it;
}

// Mode::Exact: the size and time of a file of a listing from the file's own record, as
// QFileInfo gave them (a hard link written through another name shows old ones in its
// folder's listing). A file the record cannot be asked for (I/O error, the device or the
// network gone, no access) keeps the listing's size and time, as the scanner took them before
// it asked each file: a file left out would look deleted. A file not found is looked at once
// more through QFileInfo as before (gone since the listing: left out), but only while its
// folder can still be listed: false when the folder itself is gone or cannot be listed now
// (a source unplugged half way), so none of its files is taken for deleted.
static bool confirmFile(Item *it, const QString &path, const QString &dirPath)
{
    qint64 size = 0, mtime = 0;
    bool dir = false;
    quint32 error = 0;
    if (platform::fileSizeTime(path, &size, &mtime, &dir, &error) && !dir) {
        it->size = size;
        it->mtime = mtime;
        it->path = path;
    } else if (!dir && !platform::notFound(error)) {
        it->path = path;   // the listing's size and time
    } else if (!dir && !platform::canOpenDir(dirPath)) {
        return false;
    } else {
        const QString name = it->name;
        *it = fromInfo(QFileInfo(path));
        it->name = name;
    }
    it->listed = false;
    return true;
}

// A folder that listDir() may fail on where QDir lists it as the scanner always did: the
// target of a .lnk shortcut to a folder (QFileInfo takes the shortcut for a folder) and a name
// Windows trims in a path (a dot or a space at its end).
static bool listedThroughQDir(const QString &dirPath)
{
    const QString leaf = dirPath.mid(dirPath.lastIndexOf('/') + 1);
    return !leaf.isEmpty()
           && (leaf.endsWith('.') || leaf.endsWith(' ')
               || leaf.endsWith(QLatin1String(".lnk"), Qt::CaseInsensitive));
}

// The entries of dirPath, sorted by name (case-sensitive, not locale-aware, as QDir::Name;
// names in a folder differ). poll is called every 256 entries while the folder is open: it
// must not wait. False from it stops the listing (*stopped). False when the folder cannot be
// listed.
static bool listItems(const QString &dirPath, QVector<Item> *items,
                      const std::function<bool()> &poll, bool *stopped)
{
    *stopped = false;
    QVector<platform::DirEntry> list;
    if (platform::listDir(dirPath, &list, nullptr, poll, stopped)) {
        std::sort(list.begin(), list.end(),
                  [](const platform::DirEntry &a, const platform::DirEntry &b) {
                      return a.name < b.name;
                  });
        const bool plain = plainPath(dirPath);
        items->reserve(list.size());
        for (const platform::DirEntry &fe : std::as_const(list))
            items->append(takeEntry(fe, dirPath, plain));
        return true;
    }
    if (*stopped)
        return false;
    // Any other folder that cannot be listed (no access, an I/O error, the device gone half
    // way) is unreadable: QDir would take it for empty, or for the part it got.
    if (!listedThroughQDir(dirPath))
        return false;
    // Listed as before, through QDir. That also lists the target of a .lnk shortcut to a
    // folder (the entries found in it lead nowhere).
    QDir dir(dirPath);
    QFileInfoList infos;
    if (dir.isReadable()) {
        QDirIterator it(dirPath, QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden
                                     | QDir::System);
        int n = 0;
        while (it.hasNext()) {
            infos << it.nextFileInfo();
            if ((++n & 255) == 0 && poll && !poll()) {
                *stopped = true;
                return false;
            }
        }
        std::sort(infos.begin(), infos.end(), [](const QFileInfo &a, const QFileInfo &b) {
            return a.fileName() < b.fileName();
        });
    }
    if (infos.isEmpty() && (!dir.isReadable() || !platform::canListDir(dirPath)))
        return false;
    for (const QFileInfo &fi : std::as_const(infos))
        items->append(fromInfo(fi));
    return true;
}

// True when a file to copy was found in dirPath or below (or it could not be read: then it
// is not taken for empty).
static bool walk(const QString &dirPath, const QString &relPrefix, const QString &relInSrc,
                 const ExcludeMatcher &ex, std::atomic_bool *cancel,
                 QVector<FileEntry> &out, QStringList *errors, QStringList *unreadable,
                 const std::function<void(const QString &)> &onDir, const DirLists &dirs,
                 Scanner::Mode mode)
{
    if (cancel && *cancel)
        return true;
    const QString rel = relInSrc.isEmpty() ? relPrefix : relPrefix + '/' + relInSrc;
    if (dirs.all && !relInSrc.isEmpty())
        *dirs.all << rel;
    if (onDir)
        onDir(dirPath);
    // One listing per folder: names and folder flags come from it, sizes and times too in
    // Mode::Fast (Mode::Exact asks each file once more). A folder may hold tens of thousands
    // of entries: a stop is checked while it is listed, the pacing of a background check
    // (onDir, which may wait for hours) only after, as its entries are taken - never while the
    // folder is open, which would keep its drive in use.
    QVector<Item> list;
    bool stopped = false;
    std::function<bool()> poll;
    if (cancel)
        poll = [cancel]() { return !*cancel; };
    if (!listItems(dirPath, &list, poll, &stopped)) {
        if (stopped)
            return true;
        // An unreadable folder must not look empty: its files must not look deleted.
        if (errors)
            *errors << QString("Немає доступу до теки: %1").arg(QDir::toNativeSeparators(dirPath));
        if (unreadable)
            *unreadable << rel;
        return true;
    }
    const bool plain = plainPath(dirPath);
    bool files = false;
    int n = 0;
    for (Item &it : list) {
        if ((++n & 255) == 0) {
            if (onDir)
                onDir(dirPath);   // may wait (pacing); a stop asked meanwhile counts
            if (cancel && *cancel)
                return true;
        }
        // Symbolic links and junctions are not followed; .lnk shortcuts are files (takeEntry).
        if (it.link)
            continue;
        const QString name = it.name;
        const QString relSrc = relInSrc.isEmpty() ? name : relInSrc + '/' + name;
        if (ex.excluded(name, relSrc))
            continue;
        if (!it.isDir && name.endsWith(QLatin1String(".lstmp"), Qt::CaseInsensitive))
            continue;   // a file of a run that never ended (or not a file at all: skipped too)
        if (mode == Scanner::Mode::Exact && it.listed && !it.isDir) {
            if (!confirmFile(&it, childPath(dirPath, plain, name), dirPath)) {
                // Gone (or unreadable) half way: unreadable, so the files of the copy in it
                // stay; what was taken from it before is kept as found.
                if (errors)
                    *errors << QString("Теку не вдалося дочитати: %1")
                                   .arg(QDir::toNativeSeparators(dirPath));
                if (unreadable)
                    *unreadable << rel;
                return true;
            }
            if (it.link)
                continue;
        }
        if (it.isDir) {
            files |= walk(it.path.isEmpty() ? childPath(dirPath, plain, name) : it.path,
                          relPrefix, relSrc, ex, cancel, out, errors, unreadable, onDir, dirs,
                          mode);
        } else if (it.isFile) {
            FileEntry e;
            e.rel = relPrefix + '/' + relSrc;
            e.abs = it.path.isEmpty() ? childPath(dirPath, plain, name) : it.path;
            e.size = it.size;
            e.mtime = it.mtime;
            out << e;
            files = true;
        }
    }
    if (!files && dirs.empty && !relInSrc.isEmpty() && !(cancel && *cancel))
        *dirs.empty << rel;
    return files;
}

QVector<FileEntry> Scanner::scan(const BackupSet &set, std::atomic_bool *cancel,
                                 QStringList *errors, QStringList *unreadable, const DirFn &onDir,
                                 QStringList *dirs, QStringList *emptyDirs, Mode mode)
{
    QVector<FileEntry> out;
    const ExcludeMatcher ex(set.excludes);
    const QStringList labels = set.sourceLabels();
    for (int i = 0; i < set.sources.size(); ++i) {
        std::function<void(const QString &)> dirFn;
        if (onDir)
            dirFn = [&, i](const QString &dir) { onDir(i, out.size(), dir); };
        walk(QDir::cleanPath(set.sources[i]), labels[i], QString(), ex, cancel, out, errors,
             unreadable, dirFn, {dirs, emptyDirs}, mode);
    }
    return out;
}

qint64 Scanner::folderSize(const QString &dir, const QString &rel, const ExcludeMatcher *ex,
                           const std::atomic_bool &alive, const SizeFn &done)
{
    qint64 total = 0;
    QVector<Item> list;
    bool stopped = false;
    // Unreadable: counted as empty, as before.
    listItems(dir, &list, [&alive]() { return bool(alive); }, &stopped);
    if (stopped)
        return total;
    const bool plain = plainPath(dir);
    for (const Item &it : std::as_const(list)) {
        if (!alive)
            return total;
        if (it.link)
            continue;
        const QString r = rel.isEmpty() ? it.name : rel + '/' + it.name;
        const bool skipped = ex && ex->excluded(it.name, r);
        if (it.isDir) {
            const qint64 sub = folderSize(it.path.isEmpty() ? childPath(dir, plain, it.name)
                                                            : it.path,
                                          r, skipped ? nullptr : ex, alive, done);
            if (!skipped)
                total += sub;
        } else if (!skipped) {
            total += it.size;
        }
    }
    if (done)
        done(dir, total);
    return total;
}
