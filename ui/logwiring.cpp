/*
 * LocalStorage - project folders backup to an external drive
 * File:    logwiring.cpp
 * Author:  Astor
 * Created: 12.12.2026   Version: 1.0   Modified: 12.12.2026
 */
#include "logwiring.h"
#include "controller.h"

#include <QDir>
#include <QHash>
#include <QLocale>

#include <memory>

namespace {

const int kErrorsShown = 20;

QString bytes(qint64 n)
{
    return QLocale::c().formattedDataSize(n);
}

// "Name" [id]
QString category(Controller *c, const QString &id)
{
    const BackupSet *s = c->set(id);
    return s ? QString("\"%1\" [%2]").arg(s->name, id) : QString("[%1]").arg(id);
}

const char *phaseName(int p)
{
    switch (p) {
    case SetState::Idle:
        return "idle";
    case SetState::Queued:
        return "queued";
    case SetState::Checking:
        return "checking";
    case SetState::Preparing:
        return "preparing";
    case SetState::Running:
        return "running";
    }
    return "?";
}

const char *stageName(int s)
{
    switch (s) {
    case -1:
        return "-";
    case Progress::Scan:
        return "scan";
    case Progress::Compare:
        return "compare";
    case Progress::Copy:
        return "copy";
    case Progress::Remove:
        return "remove";
    case Progress::Finish:
        return "finish";
    }
    return "?";
}

const char *statusName(RunResult::Status s)
{
    switch (s) {
    case RunResult::Ok:
        return "ok";
    case RunResult::Partial:
        return "partial";
    case RunResult::Failed:
        return "failed";
    case RunResult::Cancelled:
        return "cancelled";
    case RunResult::Nothing:
        return "nothing to do";
    case RunResult::Stopped:
        return "stopped";
    }
    return "?";
}

// What was logged last, to write only changes.
struct Seen {
    QHash<QString, QPair<int, int>> phaseStage;   // category -> (phase, stage)
    QString drives;                               // connected marked drives
};

void stateOf(Controller *c, Seen &seen, const QString &id)
{
    const SetState st = c->state(id);
    const QPair<int, int> now(st.phase, st.stage);
    const auto it = seen.phaseStage.constFind(id);
    const QPair<int, int> was = it == seen.phaseStage.constEnd() ? QPair<int, int>(0, -1) : *it;
    if (now == was)
        return;
    seen.phaseStage.insert(id, now);
    qInfo().noquote() << QString("category %1: %2/%3 -> %4/%5")
                             .arg(category(c, id), phaseName(was.first), stageName(was.second),
                                  phaseName(now.first), stageName(now.second));
}

void drivesOf(Controller *c, Seen &seen)
{
    const QVector<DriveInfo> drives = c->markedDrives();
    QStringList keys, parts;
    for (const DriveInfo &d : drives) {
        keys << d.uuid + '|' + d.root;
        parts << QString("\"%1\" %2 %3, free %4 of %5")
                     .arg(d.label, QDir::toNativeSeparators(d.root), d.fsType, bytes(d.bytesFree),
                          bytes(d.bytesTotal));
    }
    keys.sort();
    const QString key = keys.join(';');
    if (key == seen.drives)
        return;
    seen.drives = key;
    qInfo().noquote() << (drives.isEmpty()
                              ? QString("backup drives connected: none")
                              : QString("backup drives connected (%1): %2")
                                    .arg(QString::number(drives.size()), parts.join("; ")));
}

void runFinished(Controller *c, const RunResult &r)
{
    const bool bad = r.status == RunResult::Failed || r.status == RunResult::Partial
                     || r.status == RunResult::Stopped || !r.errors.isEmpty();
    // One arg() call: a '%' in a name is not taken for a placeholder.
    QString text = QString("run finished: category %1, %2%3: %4; copied %5, removed %6, "
                           "unchanged %7, %8, %9 s, %10 errors")
                       .arg(r.setName.isEmpty() ? category(c, r.setId)
                                                : QString("\"%1\" [%2]").arg(r.setName, r.setId),
                            r.automatic ? "automatic" : "manual",
                            r.folder.isEmpty() ? QString() : ", folders: " + r.folder,
                            statusName(r.status), QString::number(r.copied),
                            QString::number(r.removed), QString::number(r.unchanged),
                            bytes(r.bytes),
                            QString::number(r.started.msecsTo(r.finished) / 1000.0, 'f', 1),
                            QString::number(r.errors.size()));
    if (!r.message.isEmpty())
        text += "; " + r.message;
    for (int i = 0; i < r.errors.size() && i < kErrorsShown; ++i) {
        const auto &e = r.errors.at(i);
        text += QString("\nerror %1: %2%3")
                    .arg(QString::number(i + 1),
                         e.first.isEmpty() ? QString() : QDir::toNativeSeparators(e.first) + ": ",
                         e.second);
    }
    if (r.errors.size() > kErrorsShown)
        text += QString("\n... and %1 more errors").arg(r.errors.size() - kErrorsShown);
    if (bad)
        qWarning().noquote() << text;
    else
        qInfo().noquote() << text;
}

void planReady(Controller *c, const QString &id, const Plan &p, const Verdict &v)
{
    QString text = QString("plan for %1: new %2 (%3), changed %4 (%5), remove %6, unchanged %7, "
                           "too large %8, scan errors %9, missing folders %10, conflicts %11, "
                           "taken over %12")
                       .arg(category(c, id), QString::number(p.copyNew.size()),
                            bytes(p.bytesNew), QString::number(p.copyChanged.size()),
                            bytes(p.bytesChanged), QString::number(p.remove.size()),
                            QString::number(p.unchanged.size()),
                            QString::number(p.tooLarge.size()),
                            QString::number(p.scanErrors.size()),
                            QString::number(p.missingSources.size()),
                            QString::number(p.conflicts.size()), QString::number(p.adopting));
    if (!p.onlyFolders.isEmpty())
        text += "; only: " + p.onlyFolders.join(", ");
    if (!p.error.isEmpty())
        text += "; error: " + p.error;
    text += QString("; verdict: %1").arg(!v.ok ? "refused" : v.needConfirm ? "needs confirmation"
                                                                        : "ok");
    for (const QString &reason : v.reasons)
        text += "\nreason: " + reason;
    if (!v.ok || !p.error.isEmpty())
        qWarning().noquote() << text;
    else
        qInfo().noquote() << text;
}

}

namespace logging {

void attach(Controller *c)
{
    auto seen = std::make_shared<Seen>();

    QObject::connect(c, &Controller::runFinished, c,
                     [c](const RunResult &r) { runFinished(c, r); });
    QObject::connect(c, &Controller::planReady, c,
                     [c](const QString &id, const Plan &p, const Verdict &v) {
                         planReady(c, id, p, v);
                     });
    QObject::connect(c, &Controller::notify, c,
                     [](const QString &title, const QString &text, bool warning) {
                         const QString line = QString("notification: %1: %2").arg(title, text);
                         if (warning)
                             qWarning().noquote() << line;
                         else
                             qInfo().noquote() << line;
                     });
    QObject::connect(c, &Controller::drivesChanged, c, [c, seen]() { drivesOf(c, *seen); });
    QObject::connect(c, &Controller::folderMoved, c,
                     [c](const QString &fromId, const QString &folder, const QString &toId,
                         const QString &name, const QString &error) {
                         if (error.isEmpty())
                             qInfo().noquote()
                                 << QString("folder moved: \"%1\" of %2 -> \"%3\" of %4")
                                        .arg(folder, category(c, fromId), name, category(c, toId));
                         else
                             qWarning().noquote()
                                 << QString("folder not moved: \"%1\" of %2 -> %3: %4")
                                        .arg(folder, category(c, fromId), category(c, toId),
                                             error);
                     });
    QObject::connect(c, &Controller::busyChanged, c,
                     [](bool busy) { qInfo() << (busy ? "engine busy" : "engine idle"); });
    QObject::connect(c, &Controller::stateChanged, c,
                     [c, seen](const QString &id) { stateOf(c, *seen, id); });
    QObject::connect(c, &Controller::progressChanged, c,
                     [c, seen](const QString &id) { stateOf(c, *seen, id); });
}

}
