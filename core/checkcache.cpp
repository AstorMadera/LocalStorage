/*
 * LocalStorage - project folders backup to an external drive
 * File:    checkcache.cpp
 * Author:  Astor
 * Created: 13.12.2026   Version: 1.0   Modified: 13.12.2026
 */
#include "checkcache.h"
#include "backupset.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QSet>

static const int kVersion = 1;
static const qint64 kFutureSlackSecs = 60;   // checkedAt this far ahead of now is still ok

CheckCache::CheckCache(const QString &filePath) : m_path(filePath)
{
}

bool CheckCache::load()
{
    m_sets.clear();
    m_dirty = false;
    QFile f(m_path);
    if (!f.exists())
        return true;
    if (!f.open(QIODevice::ReadOnly))
        return false;
    QJsonParseError pe;
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &pe);
    if (pe.error != QJsonParseError::NoError || !doc.isObject())
        return false;
    const QJsonObject root = doc.object();
    if (root.value("version").toInt(-1) != kVersion)
        return false;
    const QJsonObject sets = root.value("sets").toObject();
    for (auto s = sets.begin(); s != sets.end(); ++s) {
        const QJsonObject folders = s.value().toObject();
        for (auto it = folders.begin(); it != folders.end(); ++it) {
            const QJsonObject o = it.value().toObject();
            Item item;
            item.source = o.value("source").toString(it.key());
            item.e.checkedAt = QDateTime::fromString(o.value("checkedAt").toString(),
                                                     Qt::ISODateWithMs);
            if (!item.e.checkedAt.isValid())
                continue;   // not usable
            item.e.pendingFiles = o.value("files").toInt();
            item.e.pendingBytes = o.value("bytes").toInteger();
            item.e.pendingRemoved = o.value("removed").toInt();
            item.e.pendingDirs = o.value("dirs").toInt();   // 0 in files of older versions
            item.e.error = o.value("error").toString();
            item.e.signature = o.value("signature").toString();
            m_sets[s.key()].insert(BackupSet::labelKey(item.source), item);
        }
    }
    return true;
}

bool CheckCache::save() const
{
    QJsonObject sets;
    for (auto s = m_sets.cbegin(); s != m_sets.cend(); ++s) {
        if (s.value().isEmpty())
            continue;
        QJsonObject folders;
        for (auto it = s.value().cbegin(); it != s.value().cend(); ++it) {
            const Entry &e = it.value().e;
            QJsonObject o;
            o["source"] = it.value().source;
            o["checkedAt"] = e.checkedAt.toUTC().toString(Qt::ISODateWithMs);
            o["files"] = e.pendingFiles;
            o["bytes"] = e.pendingBytes;
            o["removed"] = e.pendingRemoved;
            if (e.pendingDirs > 0)
                o["dirs"] = e.pendingDirs;
            if (!e.error.isEmpty())
                o["error"] = e.error;
            o["signature"] = e.signature;
            folders[it.key()] = o;
        }
        sets[s.key()] = folders;
    }
    const QJsonObject root{{"version", kVersion}, {"sets", sets}};

    QDir().mkpath(QFileInfo(m_path).absolutePath());
    QSaveFile f(m_path);
    if (!f.open(QIODevice::WriteOnly))
        return false;
    const QByteArray data = QJsonDocument(root).toJson(QJsonDocument::Indented);
    if (f.write(data) != data.size()) {
        f.cancelWriting();
        return false;
    }
    if (!f.commit())
        return false;
    m_dirty = false;
    return true;
}

void CheckCache::put(const QString &setId, const QString &source, const Entry &e)
{
    m_sets[setId].insert(BackupSet::labelKey(source), Item{source, e});
    m_dirty = true;
}

std::optional<CheckCache::Entry> CheckCache::entry(const QString &setId,
                                                   const QString &source) const
{
    const auto s = m_sets.constFind(setId);
    if (s == m_sets.cend())
        return std::nullopt;
    const auto it = s->constFind(BackupSet::labelKey(source));
    if (it == s->cend())
        return std::nullopt;
    return it->e;
}

std::optional<CheckCache::Entry> CheckCache::fresh(const QString &setId, const QString &source,
                                                   const QString &signature,
                                                   const QDateTime &now, int maxAgeSecs) const
{
    const std::optional<Entry> e = entry(setId, source);
    if (!e || e->signature != signature || !e->checkedAt.isValid() || !now.isValid())
        return std::nullopt;
    const qint64 age = e->checkedAt.secsTo(now);
    if (age < -kFutureSlackSecs)
        return std::nullopt;
    if (maxAgeSecs >= 0 && age > maxAgeSecs)
        return std::nullopt;
    return e;
}

bool CheckCache::forget(const QString &setId, const QString &source)
{
    bool gone = false;
    if (source.isEmpty()) {
        gone = m_sets.remove(setId) > 0;
    } else {
        const auto s = m_sets.find(setId);
        if (s != m_sets.end()) {
            gone = s->remove(BackupSet::labelKey(source)) > 0;
            if (s->isEmpty())
                m_sets.erase(s);
        }
    }
    m_dirty = m_dirty || gone;
    return gone;
}

bool CheckCache::prune(const QHash<QString, QStringList> &existing)
{
    bool gone = false;
    for (auto s = m_sets.begin(); s != m_sets.end();) {
        const auto ex = existing.constFind(s.key());
        if (ex == existing.cend()) {
            s = m_sets.erase(s);
            gone = true;
            continue;
        }
        QSet<QString> keys;
        for (const QString &src : *ex)
            keys.insert(BackupSet::labelKey(src));
        for (auto it = s->begin(); it != s->end();) {
            if (keys.contains(it.key())) {
                ++it;
            } else {
                it = s->erase(it);
                gone = true;
            }
        }
        if (s->isEmpty())
            s = m_sets.erase(s);
        else
            ++s;
    }
    m_dirty = m_dirty || gone;
    return gone;
}

void CheckCache::clear()
{
    if (!m_sets.isEmpty())
        m_dirty = true;
    m_sets.clear();
}

CheckCache::Totals CheckCache::totals(const QString &setId, const QStringList &sources,
                                      const QString &signature, const QDateTime &now,
                                      int maxAgeSecs) const
{
    return totals(setId, sources, [&signature](const QString &) { return signature; }, now,
                  maxAgeSecs);
}

CheckCache::Totals CheckCache::totals(
    const QString &setId, const QStringList &sources,
    const std::function<QString(const QString &source)> &signatureOf, const QDateTime &now,
    int maxAgeSecs) const
{
    Totals t;
    QSet<QString> seen;
    for (const QString &src : sources) {
        const QString key = BackupSet::labelKey(src);
        if (seen.contains(key))
            continue;
        seen.insert(key);
        const std::optional<Entry> e = fresh(setId, src, signatureOf(src), now, maxAgeSecs);
        if (!e) {
            t.toCheck << src;
            continue;
        }
        ++t.fresh;
        if (!t.oldest.isValid() || e->checkedAt < t.oldest)
            t.oldest = e->checkedAt;
        if (!e->error.isEmpty()) {
            t.failed << src;
            continue;
        }
        t.files += e->pendingFiles;
        t.bytes += e->pendingBytes;
        t.removed += e->pendingRemoved;
        t.dirs += e->pendingDirs;
    }
    return t;
}

int CheckCache::count(const QString &setId) const
{
    if (!setId.isEmpty())
        return m_sets.value(setId).size();
    int n = 0;
    for (const auto &s : m_sets)
        n += s.size();
    return n;
}

QString CheckCache::makeSignature(const QStringList &parts)
{
    QCryptographicHash h(QCryptographicHash::Sha1);
    for (const QString &p : parts) {
        const QByteArray b = p.toUtf8();
        // Length prefix: {"ab","c"} and {"a","bc"} differ.
        h.addData(QByteArray::number(b.size()) + ':');
        h.addData(b);
    }
    return QString::fromLatin1(h.result().toHex());
}
