/*
 * LocalStorage - project folders backup to an external drive
 * File:    planner.cpp
 * Author:  Astor
 * Created: 04.12.2026   Version: 1.2   Modified: 13.12.2026
 */
#include "planner.h"
#include "platform.h"

#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QSet>

static bool sameTime(qint64 a, qint64 b)
{
    return qAbs(a - b) <= Planner::kTimeToleranceMs;
}

QString Planner::caseKey(const QString &path)
{
    // Per UTF-16 unit, as Windows compares: simple upper case, then case folding. Coarser
    // than both Windows' table and toLower() (KELVIN SIGN, "k" and "K" share a key).
    QString k = path;
    for (QChar &ch : k) {
        const char32_t u = QChar::toCaseFolded(QChar::toUpper(char32_t(ch.unicode())));
        if (u <= 0xFFFF && !QChar::isSurrogate(u))
            ch = QChar(char16_t(u));
    }
    return k;
}

namespace {

// A path component Windows opens exactly as written: not empty, not "." or "..", no trailing
// dot or space (Win32 trims those), no leading space, no separator, wildcard, stream colon or
// control character, no DOS device name (CON, NUL.txt ...). Anything else is looked up on the
// drive one by one, as before. tilde: '~' allowed (an 8.3 short name is possible).
bool plainName(QStringView n, bool tilde)
{
    if (n.isEmpty() || n.size() > 255)
        return false;
    const char16_t first = n.front().unicode(), last = n.back().unicode();
    if (first == u' ' || last == u' ' || last == u'.')
        return false;
    for (const QChar c : n) {
        const char16_t u = c.unicode();
        if (u < 0x20 || u == u'<' || u == u'>' || u == u':' || u == u'"' || u == u'/'
            || u == u'\\' || u == u'|' || u == u'?' || u == u'*' || (u == u'~' && !tilde))
            return false;
    }
    qsizetype end = n.indexOf(u'.');
    if (end < 0)
        end = n.size();
    while (end > 0 && n[end - 1] == u' ')
        --end;
    if (end >= 3 && end <= 7) {
        static const QStringList devices = [] {
            QStringList l{"CON", "PRN", "AUX", "NUL", "CONIN$", "CONOUT$", "CLOCK$"};
            for (const QString &p : {QStringLiteral("COM"), QStringLiteral("LPT")}) {
                for (char d = '0'; d <= '9'; ++d)
                    l << p + QLatin1Char(d);
                for (const char16_t d : {u'\u00B9', u'\u00B2', u'\u00B3'})
                    l << p + QChar(d);
            }
            return l;
        }();
        if (devices.contains(n.first(end).toString(), Qt::CaseInsensitive))
            return false;
    }
    return true;
}

// Every folder of the path a plain name ('~' allowed): Windows takes it as written.
bool plainDir(QStringView dir)
{
    if (dir.isEmpty())
        return true;
    for (const QStringView c : dir.split(u'/'))
        if (!plainName(c, true))
            return false;
    return true;
}

// Folder of the copy (destRoot itself) that can be listed as written: "X:/..." with plain names.
bool plainRoot(const QString &p)
{
    if (p.size() < 3 || p[1] != u':' || p[2] != u'/' || p[0].unicode() > 0x7F
        || !p[0].isLetter() || QDir::cleanPath(p) != p)
        return false;
    return p.size() == 3 || plainDir(QStringView(p).mid(3));
}

// Answers Planner::build's questions about files of the copy ("is it there, what size and
// time") from one listing of each folder of the copy instead of one query per file: on a USB
// hard disk each query is a seek. The answers are those the queries would give; whatever a
// listing cannot answer for sure (a name Windows reads otherwise, two names of one key, a
// link, a folder, a name in another case, a folder that cannot be listed) is answered "ask",
// and the caller asks the drive about that file as before.
class CopyIndex
{
public:
    enum class Answer { Ask, Absent, File, Stopped };

    CopyIndex(const QDir &dest, const std::function<bool()> &poll)
        : m_dest(dest), m_poll(poll), m_rootPlain(plainRoot(dest.path()))
    {
    }

    // First pass: a file of the copy (rel) that will be looked up. Returns its folder's id.
    int add(const QString &rel)
    {
        const qsizetype k = rel.lastIndexOf(u'/');
        const QStringView dir = k < 0 ? QStringView() : QStringView(rel).first(k);
        if (m_last < 0 || m_folders[m_last].rel != dir) {
            const QString d = dir.toString();
            auto it = m_ids.constFind(d);
            if (it == m_ids.cend()) {
                it = m_ids.insert(d, int(m_folders.size()));
                m_folders.append({d, 0, 0, plainDir(dir)});
            }
            m_last = it.value();
        }
        Folder &f = m_folders[m_last];
        ++f.total;
        ++f.pending;
        return m_last;
    }

    // Second pass, once for each add(): rel in folder id. File: *size and *mtime set.
    Answer find(int id, const QString &rel, qint64 *size, qint64 *mtime)
    {
        const State st = state(id);
        if (st == Stopped)
            return Answer::Stopped;
        Answer a = Answer::Ask;
        const QStringView leaf = QStringView(rel).mid(rel.lastIndexOf(u'/') + 1);
        // A name with '~' may be the 8.3 name of another file: in a missing folder it is
        // missing too, in a listing it is not found.
        if ((st == Absent || st == Listed) && plainName(leaf, st == Absent)) {
            if (st == Absent) {
                a = Answer::Absent;
            } else {
                const auto map = m_maps.constFind(id);
                if (map != m_maps.cend()) {
                    const auto hit = map->constFind(Planner::caseKey(leaf.toString()));
                    if (hit == map->cend()) {
                        a = Answer::Absent;
                    } else if (hit->count == 1 && hit->plain && hit->name == leaf) {
                        *size = hit->size;
                        *mtime = hit->mtime;
                        a = Answer::File;
                    }
                }
            }
        }
        if (--m_folders[id].pending == 0)
            m_maps.remove(id);   // done with this folder: memory stays bounded
        return a;
    }

private:
    enum State : quint8 { Listed, Absent, Unlisted, Unsafe, Stopped };
    // Fewer looked-up files than this in a folder: asked one by one (a listing costs at least
    // as much as one query), unless the folder is known to be missing.
    static constexpr int kListMin = 2;

    struct Folder {
        QString rel;
        int total = 0;
        int pending = 0;
        bool plain = false;
    };
    struct Node {
        State st = Unlisted;
        QSet<QString> subKeys;   // Listed: case keys of its folders and links
    };
    struct Hit {
        QString name;
        qint64 size = 0;
        qint64 mtime = 0;
        bool plain = false;   // neither a folder nor a link
        int count = 0;        // names with this key
    };

    QString path(const QString &dir) const { return dir.isEmpty() ? m_dest.path() : m_dest.filePath(dir); }

    State state(int id)
    {
        const Folder &f = m_folders[id];
        if (!m_rootPlain || !f.plain)
            return Unsafe;
        const auto n = m_nodes.constFind(f.rel);
        if (n != m_nodes.cend())
            return n->st;
        if (f.total < kListMin)
            return known(f.rel);
        return resolve(f.rel);
    }

    // From what is listed already, without asking the drive: Absent when a folder above dir is
    // missing; Unlisted when not known.
    State known(const QString &dir) const
    {
        QStringView d = dir;
        QStringView child;
        for (;;) {
            const auto n = m_nodes.constFind(d.toString());
            if (n != m_nodes.cend()) {
                if (n->st == Absent)
                    return Absent;
                if (n->st == Listed && !child.isNull() && !child.contains(u'~')
                    && !n->subKeys.contains(Planner::caseKey(child.toString())))
                    return Absent;
                return Unlisted;
            }
            if (d.isEmpty())
                return Unlisted;
            const qsizetype k = d.lastIndexOf(u'/');
            child = d.mid(k + 1);
            d = k < 0 ? QStringView(u"") : d.first(k);
        }
    }

    // dir (plain, under a plain root) listed, or known missing, or not listable.
    State resolve(const QString &dir)
    {
        if (known(dir) == Absent) {
            m_nodes.insert(dir, {Absent, {}});
            return Absent;
        }
        QVector<platform::DirEntry> list;
        bool stopped = false;
        if (platform::listDir(path(dir), &list, nullptr, m_poll, &stopped)) {
            Node node{Listed, {}};
            for (const platform::DirEntry &e : std::as_const(list))
                if (e.isDir || e.isLink)
                    node.subKeys.insert(Planner::caseKey(e.name));
            const int id = m_ids.value(dir, -1);
            if (id >= 0 && m_folders[id].pending > 0 && m_folders[id].total >= kListMin) {
                QHash<QString, Hit> &map = m_maps[id];
                map.reserve(list.size());
                for (const platform::DirEntry &e : std::as_const(list)) {
                    Hit &h = map[Planner::caseKey(e.name)];
                    if (h.count++ == 0)
                        h = {e.name, e.size, e.mtimeMs, !e.isDir && !e.isLink, 1};
                }
            }
            m_nodes.insert(dir, node);
            return Listed;
        }
        if (stopped)
            return Stopped;
        // Not listable: missing (then so is everything in it) when the folder above has no
        // folder of that name; otherwise its files are asked about one by one.
        State st = Unlisted;
        if (dir.isEmpty()) {
            st = rootMissing();
        } else {
            const qsizetype k = dir.lastIndexOf(u'/');
            const QString parent = k < 0 ? QString() : dir.left(k);
            const QString name = dir.mid(k + 1);
            const auto pn = m_nodes.constFind(parent);
            const State ps = pn != m_nodes.cend() ? pn->st : resolve(parent);
            if (ps == Stopped)
                return Stopped;
            if (ps == Absent)
                st = Absent;
            else if (ps == Listed && !name.contains(u'~')
                     && !m_nodes.value(parent).subKeys.contains(Planner::caseKey(name)))
                st = Absent;
        }
        if (st == Stopped)
            return Stopped;
        m_nodes.insert(dir, {st, {}});
        return st;
    }

    // destRoot cannot be listed: Absent when the folder above it has no folder of its name.
    State rootMissing()
    {
        const QString p = m_dest.path();
        const qsizetype k = p.lastIndexOf(u'/');
        const QString leaf = p.mid(k + 1);
        if (k < 2 || leaf.isEmpty() || leaf.contains(u'~'))
            return Unlisted;
        const QString parent = k == 2 ? p.left(3) : p.left(k);
        QVector<platform::DirEntry> list;
        bool stopped = false;
        if (!platform::listDir(parent, &list, nullptr, m_poll, &stopped))
            return stopped ? Stopped : Unlisted;
        const QString key = Planner::caseKey(leaf);
        for (const platform::DirEntry &e : std::as_const(list))
            if ((e.isDir || e.isLink) && Planner::caseKey(e.name) == key)
                return Unlisted;
        return Absent;
    }

    const QDir m_dest;
    const std::function<bool()> m_poll;
    const bool m_rootPlain;
    QVector<Folder> m_folders;
    QHash<QString, int> m_ids;              // folder rel -> index in m_folders
    int m_last = -1;
    QHash<QString, Node> m_nodes;           // folders resolved ("" = destRoot)
    QHash<int, QHash<QString, Hit>> m_maps;   // listed folders with lookups to come
};

} // namespace

Plan Planner::build(const QVector<FileEntry> &source, const Manifest &manifest,
                    const QString &destRoot, const QString &fsType,
                    const std::function<bool()> &poll, bool *stopped,
                    const std::function<bool()> &listPoll)
{
    if (stopped)
        *stopped = false;
    int polled = 0;
    // Every 256 files: true when the caller says stop.
    auto stop = [&]() {
        if (!poll || (++polled & 255) != 0 || poll())
            return false;
        if (stopped)
            *stopped = true;
        return true;
    };
    auto stoppedPlan = []() {
        Plan s;
        s.error = QStringLiteral("Скасовано.");
        return s;
    };
    Plan p;
    p.manifestCount = manifest.size();
    const bool fat32 = fsType.compare("FAT32", Qt::CaseInsensitive) == 0
                       || fsType.compare("FAT", Qt::CaseInsensitive) == 0;
    const QDir dest(destRoot);
    QSet<QString> seen;
    seen.reserve(source.size());

    // What each file needs: decided first, so the folders of the copy to look into are known
    // before the drive is asked (each listed once, its listing dropped after its last file).
    enum Need : quint8 { TooLarge, Changed, Exists, Info };
    CopyIndex index(dest, listPoll);   // inside listings: a stop only, never a wait
    QVector<quint8> need(source.size());
    QVector<int> folder(source.size(), -1);
    for (qsizetype i = 0; i < source.size(); ++i) {
        const FileEntry &e = source[i];
        if (fat32 && e.size > kFat32Limit) {
            need[i] = TooLarge;
            continue;
        }
        if (manifest.contains(e.rel)) {
            const Manifest::Entry m = manifest.value(e.rel);
            if (!(m.size == e.size && sameTime(m.mtime, e.mtime))) {
                need[i] = Changed;
                continue;
            }
            need[i] = Exists;   // in the manifest as it is: is it still in the copy?
        } else {
            need[i] = Info;     // not in the manifest: an identical copy to adopt?
        }
        folder[i] = index.add(e.rel);
    }

    for (qsizetype i = 0; i < source.size(); ++i) {
        const FileEntry &e = source[i];
        if (stop())
            return stoppedPlan();
        seen.insert(e.rel);
        const PlanItem item{e.rel, e.abs, e.size, e.mtime};
        if (need[i] == TooLarge) {
            p.tooLarge << item;
            continue;
        }
        if (need[i] == Changed) {
            p.copyChanged << item;
            p.bytesChanged += e.size;
            continue;
        }
        qint64 size = 0, mtime = 0;
        CopyIndex::Answer a = index.find(folder[i], e.rel, &size, &mtime);
        if (a == CopyIndex::Answer::Stopped) {
            if (stopped)
                *stopped = true;
            return stoppedPlan();
        }
        bool exists = a == CopyIndex::Answer::File;
        if (a == CopyIndex::Answer::File && need[i] == Info && size == e.size
            && sameTime(mtime, e.mtime)) {
            // Taken over on the strength of its size and time: those of the file's own record,
            // not of its folder's listing (old for a hard link written through another name).
            // Asked only when the listing would take it over (one that differs is copied anyway):
            // rare (files a run copied but never recorded), about 0.15 ms a file here.
            bool dir = false;
            if (!platform::fileSizeTime(dest.filePath(e.rel), &size, &mtime, &dir) || dir)
                a = CopyIndex::Answer::Ask;   // asked as before
        }
        if (a == CopyIndex::Answer::Ask) {
            // The drive asked about this one file.
            const QString dst = dest.filePath(e.rel);
            if (need[i] == Exists) {
                exists = QFileInfo::exists(dst);
            } else {
                const QFileInfo di(dst);
                exists = di.exists();
                if (exists) {
                    size = di.size();
                    mtime = di.lastModified().toMSecsSinceEpoch();
                }
            }
        }
        if (need[i] == Exists) {
            if (exists) {
                p.unchanged << item;
            } else {
                p.copyNew << item;
                p.bytesNew += e.size;
            }
            continue;
        }
        // Not in the manifest: adopt an identical copy left by an interrupted run.
        if (exists && size == e.size && sameTime(mtime, e.mtime)) {
            p.unchanged << item;
        } else if (exists) {
            p.copyChanged << item;
            p.bytesChanged += e.size;
        } else {
            p.copyNew << item;
            p.bytesNew += e.size;
        }
    }

    // Windows file systems ignore case: a file renamed only in case (A.txt -> a.txt) is the
    // file just kept or copied, so it is renamed in the copy instead of removed. "Same name"
    // is what Windows says, not toLower(): KELVIN SIGN and "k" are two files on NTFS, and a
    // removal by the old name must never hit a file kept under the new one.
    QHash<QString, QStringList> seenByKey;   // built only if some file of the copy is not seen
    const QList<QString> keys = manifest.keys();
    for (const QString &rel : keys) {
        if (stop())
            return stoppedPlan();
        if (seen.contains(rel))
            continue;
        if (seenByKey.isEmpty())
            for (const QString &s : std::as_const(seen))
                seenByKey[caseKey(s)] << s;
        QString renamedTo;
        for (const QString &s : seenByKey.value(caseKey(rel)))
            if (platform::sameFileName(rel, s)) {
                renamedTo = s;
                break;
            }
        if (!renamedTo.isEmpty())
            p.caseRenamed.append({rel, renamedTo});
        else
            p.remove << rel;
    }
    p.remove.sort();
    return p;
}

bool Planner::holdsFiles(const QString &dir)
{
    QDirIterator it(dir, QDir::Files | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot,
                    QDirIterator::Subdirectories);
    return it.hasNext();
}

void Planner::planDirs(Plan &p, const QStringList &emptyDirs, const QStringList &dirs,
                       const Manifest &manifest, const QString &destRoot)
{
    const QDir dest(destRoot);
    p.emptyDirs = emptyDirs;
    p.makeDirs.clear();
    p.removeDirs.clear();
    for (const QString &rel : emptyDirs)
        if (!QFileInfo(dest.filePath(rel)).isDir())
            p.makeDirs << rel;
    if (!manifest.dirs.isEmpty()) {
        // Still on the computer, with files or without, in any case of the name.
        QSet<QString> present;
        present.reserve(dirs.size());
        for (const QString &rel : dirs)
            present.insert(caseKey(rel));
        for (const QString &rel : manifest.dirs) {
            if (present.contains(caseKey(rel)) || isServiceFolder(rel))
                continue;
            const QString path = dest.filePath(rel);
            const QFileInfo fi(path);
            // Gone from the drive already: forgotten when the manifest is written. Holding a
            // file (put there by hand, say): stays, and is looked at again next time.
            if (!fi.isDir() || fi.isSymLink() || fi.isJunction() || holdsFiles(path))
                continue;
            p.removeDirs << rel;
        }
    }
    p.makeDirs.sort();
    p.removeDirs.sort();
}
