/*
 * LocalStorage - project folders backup to an external drive
 * File:    manifest.cpp
 * Author:  Astor
 * Created: 04.12.2026   Version: 1.1   Modified: 04.12.2026
 */
#include "manifest.h"
#include "appversion.h"
#include "platform.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>

#include <algorithm>
#include <charconv>

bool Manifest::load(const QString &path, QString *error)
{
    return load(path, error, nullptr, nullptr);
}

bool Manifest::load(const QString &path, QString *error, const std::atomic_bool *cancel,
                    bool *cancelled)
{
    if (cancelled)
        *cancelled = false;
    // Stopped: nothing of what was read is kept.
    auto stopped = [&]() {
        if (!cancel || !cancel->load())
            return false;
        m_files.clear();
        m_files.squeeze();
        origins.clear();
        dirs.clear();
        if (cancelled)
            *cancelled = true;
        return true;
    };
    m_files.clear();
    auto unreadable = [&](const QString &why) {
        m_files.clear();
        origins.clear();
        dirs.clear();
        if (error)
            *error = why;   // the callers say what could not be read
        return false;
    };
    // Not there yet (no sync so far): an empty list. There but not readable (no access, an I/O
    // error, the drive going away): no list at all - never taken for an empty one.
    {
        qint64 size = 0, mtime = 0;
        bool isDir = false;
        quint32 code = 0;
        if (!platform::fileSizeTime(path, &size, &mtime, &isDir, &code)) {
            if (platform::notFound(code))
                return true;
            return unreadable(QString("код Windows %1").arg(code));
        }
        if (isDir)
            return unreadable("на місці файлу тека");
    }
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return unreadable(f.errorString());
    // Read in parts, so a stop is noticed while a big manifest comes from a slow drive. The
    // same bytes as readAll(): up to the end, or up to a read that fails.
    QByteArray data;
    if (!cancel) {
        data = f.readAll();
    } else {
        constexpr qint64 kPart = 4 << 20;
        data.reserve(qMax<qint64>(0, f.size()));
        for (;;) {
            if (stopped())
                return false;
            const QByteArray part = f.read(kPart);
            if (part.isEmpty())
                break;
            data += part;
        }
    }
    // A read that failed half way: the part read is no list.
    const bool readFailed = f.error() != QFileDevice::NoError;
    const QString readError = f.errorString();
    f.close();
    if (stopped())
        return false;
    if (readFailed)
        return unreadable(readError);
    QJsonParseError pe;
    const QJsonDocument doc = QJsonDocument::fromJson(data, &pe);
    data = QByteArray();
    if (stopped())
        return false;
    if (pe.error != QJsonParseError::NoError || !doc.isObject()
        || (doc.object().contains("files") && !doc.object().value("files").isObject())) {
        m_files.clear();
        if (error)
            *error = "Список файлів копії пошкоджено: "
                     + (pe.error != QJsonParseError::NoError ? pe.errorString()
                                                              : QStringLiteral("невідомий вміст"));
        return false;
    }
    const QJsonObject root = doc.object();
    setId = root["setId"].toString();
    setName = root["setName"].toString();
    origins.clear();
    const QJsonObject folders = root["folders"].toObject();
    for (auto it = folders.begin(); it != folders.end(); ++it) {
        const QJsonObject o = it.value().toObject();
        origins.insert(it.key().toLower(), {o["path"].toString(), o["computerId"].toString(),
                                            o["computerName"].toString()});
    }
    dirs.clear();
    for (const QJsonValue &v : root["dirs"].toArray())
        if (!v.toString().isEmpty())
            dirs.insert(v.toString());
    const QJsonObject files = root["files"].toObject();
    m_files.reserve(files.size());
    int n = 0;
    for (auto it = files.begin(); it != files.end(); ++it) {
        if ((++n & 4095) == 0 && stopped())
            return false;
        const QJsonArray a = it.value().toArray();
        Entry e{qint64(a.at(0).toDouble()), qint64(a.at(1).toDouble()), {}};
        // Version 3: the checksum, if known; version 2 has two numbers only.
        if (a.size() > 2)
            e.setHash(QByteArray::fromHex(a.at(2).toString().toLatin1()));
        m_files.insert(it.key(), e);
    }
    return true;
}

bool Manifest::Entry::hasHash() const
{
    for (quint8 b : sha)
        if (b)
            return true;
    return false;
}

QByteArray Manifest::Entry::hash() const
{
    return hasHash() ? QByteArray(reinterpret_cast<const char *>(sha.data()), int(sha.size()))
                     : QByteArray();
}

void Manifest::Entry::setHash(const QByteArray &sha256)
{
    if (sha256.size() != int(sha.size())) {
        clearHash();
        return;
    }
    std::copy(sha256.cbegin(), sha256.cend(), sha.begin());
}

bool Manifest::setHash(const QString &rel, const QByteArray &sha256)
{
    const auto it = m_files.find(rel);
    if (it == m_files.end())
        return false;
    it->setHash(sha256);
    return true;
}

QSet<QString> Manifest::foldersWithFiles() const
{
    // key.section('/', 0, 0).toLower(), each name as written lowered once.
    QSet<QString> out, met;
    for (auto it = m_files.cbegin(); it != m_files.cend(); ++it) {
        const QString &key = it.key();
        const qsizetype k = key.indexOf(u'/');
        const QString top = k < 0 ? key : key.left(k);
        if (met.contains(top))
            continue;
        met.insert(top);
        out.insert(top.toLower());
    }
    return out;
}

bool Manifest::Origin::operator==(const Origin &o) const
{
    return path == o.path && computerId == o.computerId && computerName == o.computerName;
}

bool Manifest::sameContent(const Manifest &o) const
{
    if (setId != o.setId || setName != o.setName || origins != o.origins || dirs != o.dirs
        || m_files.size() != o.m_files.size())
        return false;
    for (auto it = m_files.cbegin(); it != m_files.cend(); ++it) {
        const auto other = o.m_files.constFind(it.key());
        if (other == o.m_files.cend() || other->size != it->size || other->mtime != it->mtime
            || other->sha != it->sha)
            return false;
    }
    return true;
}

namespace {
// A JSON string (RFC 8259): '"', '\' and control characters escaped, everything else written
// as UTF-8 as it is. Runs without anything to escape are appended whole.
void appendString(QByteArray &out, const QString &s)
{
    static const char hex[] = "0123456789abcdef";
    const QByteArray u = s.toUtf8();
    out += '"';
    qsizetype run = 0;
    for (qsizetype i = 0; i < u.size(); ++i) {
        const uchar c = uchar(u[i]);
        if (c >= 0x20 && c != '"' && c != '\\')
            continue;
        out.append(u.constData() + run, i - run);
        run = i + 1;
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\b': out += "\\b"; break;
        case '\f': out += "\\f"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            out += "\\u00";
            out += hex[c >> 4];
            out += hex[c & 15];
        }
    }
    out.append(u.constData() + run, u.size() - run);
    out += '"';
}

void appendNumber(QByteArray &out, qint64 n)
{
    char digits[24];
    const auto r = std::to_chars(digits, digits + sizeof digits, n);
    out.append(digits, r.ptr - digits);
}
}

bool Manifest::save(const QString &path, QString *error) const
{
    // Written by hand in one pass: building a QJsonObject of n files costs O(n^2) (each
    // insert keeps its keys sorted), minutes for a few hundred thousand files. The output is
    // the same compact standard JSON (what QJsonDocument and older versions read), keys in
    // sorted order at every level, integers written as integers.
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly)) {
        if (error)
            *error = f.errorString();
        return false;
    }
    constexpr qsizetype kFlush = 1 << 20;
    QByteArray buf;
    buf.reserve(kFlush + 64 * 1024);
    bool ok = true;
    auto flush = [&](bool force) {
        if (ok && (force || buf.size() >= kFlush)) {
            ok = f.write(buf) == buf.size();
            buf.clear();
        }
    };
    auto key = [&](const char *k) {
        buf += '"';
        buf += k;
        buf += "\":";
    };

    buf += '{';
    if (!dirs.isEmpty()) {
        QStringList sorted(dirs.cbegin(), dirs.cend());
        sorted.sort();
        key("dirs");
        buf += '[';
        for (qsizetype i = 0; i < sorted.size(); ++i) {
            if (i)
                buf += ',';
            appendString(buf, sorted[i]);
        }
        buf += "],";
    }
    key("files");
    buf += '{';
    QList<QString> names = m_files.keys();
    std::sort(names.begin(), names.end());
    for (qsizetype i = 0; i < names.size(); ++i) {
        const Entry &e = *m_files.constFind(names[i]);
        if (i)
            buf += ',';
        appendString(buf, names[i]);
        buf += ":[";
        appendNumber(buf, e.size);
        buf += ',';
        appendNumber(buf, e.mtime);
        if (e.hasHash()) {
            static const char hex[] = "0123456789abcdef";
            char text[2 * 32 + 3];
            char *p = text;
            *p++ = ',';
            *p++ = '"';
            for (quint8 b : e.sha) {
                *p++ = hex[b >> 4];
                *p++ = hex[b & 15];
            }
            *p++ = '"';
            buf.append(text, p - text);
        }
        buf += ']';
        flush(false);
    }
    buf += "},";
    key("folders");
    buf += '{';
    QList<QString> folders = origins.keys();
    std::sort(folders.begin(), folders.end());
    for (qsizetype i = 0; i < folders.size(); ++i) {
        const Origin &o = *origins.constFind(folders[i]);
        if (i)
            buf += ',';
        appendString(buf, folders[i]);
        buf += ":{\"computerId\":";
        appendString(buf, o.computerId);
        buf += ",\"computerName\":";
        appendString(buf, o.computerName);
        buf += ",\"path\":";
        appendString(buf, o.path);
        buf += '}';
    }
    buf += "},";
    key("program");
    appendString(buf, appver::product());
    buf += ',';
    key("setId");
    appendString(buf, setId);
    buf += ',';
    key("setName");
    appendString(buf, setName);
    buf += ',';
    key("updated");
    appendString(buf, QDateTime::currentDateTime().toString(Qt::ISODate));
    buf += ',';
    key("version");
    buf += "3}";
    flush(true);
    if (!ok) {
        if (error)
            *error = f.errorString();
        f.cancelWriting();
        return false;
    }
    if (!f.commit()) {
        if (error)
            *error = f.errorString();
        return false;
    }
    return true;
}
