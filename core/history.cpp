/*
 * LocalStorage - project folders backup to an external drive
 * File:    history.cpp
 * Author:  Astor
 * Created: 04.12.2026   Version: 1.1   Modified: 04.12.2026
 */
#include "history.h"
#include "config.h"
#include "format.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <algorithm>

namespace History {
QString path()
{
    return QDir(Config::dataDir()).filePath("history.jsonl");
}

QString statusKey(RunResult::Status s)
{
    switch (s) {
    case RunResult::Ok: return "ok";
    case RunResult::Partial: return "partial";
    case RunResult::Failed: return "failed";
    case RunResult::Cancelled: return "cancelled";
    case RunResult::Nothing: return "nothing";
    case RunResult::Stopped: return "stopped";
    }
    return "ok";
}

static RunResult::Status statusFromKey(const QString &k)
{
    if (k == "partial") return RunResult::Partial;
    if (k == "failed") return RunResult::Failed;
    if (k == "cancelled") return RunResult::Cancelled;
    if (k == "nothing") return RunResult::Nothing;
    if (k == "stopped") return RunResult::Stopped;
    return RunResult::Ok;
}

QString statusText(RunResult::Status s)
{
    switch (s) {
    case RunResult::Ok: return "Успішно";
    case RunResult::Partial: return "З помилками";
    case RunResult::Failed: return "Помилка";
    case RunResult::Cancelled: return "Скасовано";
    case RunResult::Nothing: return "Змін немає";
    case RunResult::Stopped: return "Зупинено, потрібне рішення";
    }
    return {};
}

QString kindKey(RunResult::Kind k)
{
    switch (k) {
    case RunResult::Sync: return "sync";
    case RunResult::VerifyQuick: return "verify";
    case RunResult::VerifyFull: return "verifyFull";
    }
    return "sync";
}

RunResult::Kind kindFromKey(const QString &k)
{
    if (k == "verify") return RunResult::VerifyQuick;
    if (k == "verifyFull") return RunResult::VerifyFull;
    return RunResult::Sync;
}

QString runText(const RunResult &r)
{
    switch (r.kind) {
    case RunResult::VerifyQuick: return "перевірка";
    case RunResult::VerifyFull: return "повна перевірка";
    case RunResult::Sync: break;
    }
    return r.automatic ? "авто" : "вручну";
}

QString summary(const RunResult &r)
{
    if (!r.verification())
        // versionsSaved is not kept in the history: runs read from it show none.
        return QString("Скопійовано: %1 (%2), прибрано видалених: %3, без змін: %4")
                   .arg(fmt::files(r.copied), fmt::size(r.bytes))
                   .arg(r.removed)
                   .arg(r.unchanged)
               + (r.versionsSaved > 0
                      ? QString(", збережено попередніх версій: %1").arg(r.versionsSaved)
                      : QString());
    QString t = QString("%1: перевірено %2 (%3); пошкоджено: %4, немає на диску: %5")
                    .arg(r.kind == RunResult::VerifyFull ? "Повна перевірка (за вмістом)"
                                                         : "Швидка перевірка (розмір і час)",
                         fmt::files(r.checked), fmt::size(r.bytes))
                    .arg(r.damaged)
                    .arg(r.missing);
    if (r.kind == RunResult::VerifyFull)
        t += QString(", не перевірено за вмістом: %1").arg(r.unverifiable);
    t += QString(", зайвих файлів: %1").arg(r.extra);
    return t;
}

int latestVerification(const QVector<RunResult> &runs, const QString &setId)
{
    for (int i = 0; i < runs.size(); ++i)
        if (runs[i].setId == setId && runs[i].verification())
            return i;
    return -1;
}

static QJsonArray pairs(const QVector<QPair<QString, QString>> &v)
{
    QJsonArray a;
    for (const auto &e : v)
        a.append(QJsonArray{e.first, e.second});
    return a;
}

static QVector<QPair<QString, QString>> pairsFrom(const QJsonValue &v)
{
    QVector<QPair<QString, QString>> out;
    for (const QJsonValue &x : v.toArray()) {
        const QJsonArray a = x.toArray();
        out.append({a.at(0).toString(), a.at(1).toString()});
    }
    return out;
}

QJsonObject toJson(const RunResult &r)
{
    QJsonObject o;
    o["setId"] = r.setId;
    o["setName"] = r.setName;
    o["started"] = r.started.toString(Qt::ISODate);
    o["finished"] = r.finished.toString(Qt::ISODate);
    o["automatic"] = r.automatic;
    o["status"] = statusKey(r.status);
    o["copied"] = r.copied;
    o["removed"] = r.removed;
    o["unchanged"] = r.unchanged;
    o["bytes"] = double(r.bytes);
    o["message"] = r.message;
    o["errors"] = pairs(r.errors);
    if (r.verification()) {
        o["kind"] = kindKey(r.kind);
        o["folder"] = r.folder;
        o["checked"] = r.checked;
        o["damaged"] = r.damaged;
        o["missing"] = r.missing;
        o["unverifiable"] = r.unverifiable;
        o["extra"] = r.extra;
        o["notes"] = pairs(r.notes);
    }
    return o;
}

RunResult fromJson(const QJsonObject &o)
{
    RunResult r;
    r.setId = o["setId"].toString();
    r.setName = o["setName"].toString();
    r.started = QDateTime::fromString(o["started"].toString(), Qt::ISODate);
    r.finished = QDateTime::fromString(o["finished"].toString(), Qt::ISODate);
    r.automatic = o["automatic"].toBool();
    r.status = statusFromKey(o["status"].toString());
    r.copied = o["copied"].toInt();
    r.removed = o["removed"].toInt();
    r.unchanged = o["unchanged"].toInt();
    r.bytes = qint64(o["bytes"].toDouble());
    r.message = o["message"].toString();
    r.errors = pairsFrom(o["errors"]);
    r.kind = kindFromKey(o["kind"].toString());
    if (r.verification()) {
        r.folder = o["folder"].toString();
        if (!r.folder.isEmpty())
            r.folders = r.folder.split(", ");
        r.checked = o["checked"].toInt();
        r.damaged = o["damaged"].toInt();
        r.missing = o["missing"].toInt();
        r.unverifiable = o["unverifiable"].toInt();
        r.extra = o["extra"].toInt();
        r.notes = pairsFrom(o["notes"]);
    }
    return r;
}

void append(const RunResult &r)
{
    QFile f(path());
    if (f.open(QIODevice::Append)) {
        f.write(QJsonDocument(toJson(r)).toJson(QJsonDocument::Compact));
        f.write("\n");
    }
}

QVector<RunResult> read(int limit)
{
    QVector<RunResult> out;
    QFile f(path());
    if (!f.open(QIODevice::ReadOnly))
        return out;
    const QList<QByteArray> lines = f.readAll().split('\n');
    for (int i = lines.size() - 1; i >= 0 && out.size() < limit; --i) {
        const QByteArray line = lines[i].trimmed();
        if (line.isEmpty())
            continue;
        const QJsonDocument d = QJsonDocument::fromJson(line);
        if (d.isObject())
            out << fromJson(d.object());
    }
    return out;
}

} // namespace History
