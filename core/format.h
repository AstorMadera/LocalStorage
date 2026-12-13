/*
 * LocalStorage - project folders backup to an external drive
 * File:    format.h
 * Author:  Astor
 * Created: 04.12.2026   Version: 1.1   Modified: 04.12.2026
 */
#pragma once

#include <QDateTime>
#include <QString>

// Ukrainian formatting of sizes, durations and dates.
namespace fmt {
QString size(qint64 bytes);
QString duration(qint64 ms);
QString when(const QDateTime &t);
QString files(int n);
QString plural(int n, const char *one, const char *few, const char *many);
}
