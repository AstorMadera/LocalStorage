/*
 * LocalStorage - project folders backup to an external drive
 * File:    history.h
 * Author:  Astor
 * Created: 04.12.2026   Version: 1.1   Modified: 04.12.2026
 */
#pragma once

#include "types.h"

#include <QJsonObject>

// Run history stored as JSON lines.
namespace History {
QString path();
void append(const RunResult &r);
QVector<RunResult> read(int limit = 500);
QJsonObject toJson(const RunResult &r);
RunResult fromJson(const QJsonObject &o);
QString statusText(RunResult::Status s);
QString statusKey(RunResult::Status s);
// "sync", "verify", "verifyFull"; a line without it (older versions) is a sync.
QString kindKey(RunResult::Kind k);
RunResult::Kind kindFromKey(const QString &k);
// The run as named in the history: «вручну», «авто», «перевірка», «повна перевірка».
QString runText(const RunResult &r);
// What the run did, in one line: copied ... for a sync, checked ... for a verification.
QString summary(const RunResult &r);
// Index in runs (newest first, as read() gives them) of the latest verification of category
// setId, or -1.
int latestVerification(const QVector<RunResult> &runs, const QString &setId);
}
