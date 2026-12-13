/*
 * LocalStorage - project folders backup to an external drive
 * File:    logger.h
 * Author:  Astor
 * Created: 12.12.2026   Version: 1.0   Modified: 12.12.2026
 */
#pragma once

#include <QString>
#include <QStringList>

// Diagnostic log: every Qt message (qInfo, qWarning ... and Qt's own warnings) is appended to
// <data folder>/log/localstorage.log as "yyyy-MM-dd HH:mm:ss.zzz [I|W|E|D] text", one flushed
// line each, from any thread. The previous message handler gets every message too.
// The file is rotated past maxSize(): localstorage.1.log ... localstorage.3.log, older dropped.
// If the folder cannot be written the log is silently off; nothing here throws or waits.
namespace logging {

// Starts the log in the current Config::dataDir(); debug: also write qDebug lines.
// Returns whether the file is open. Calling it again restarts it (tests).
bool install(bool debug);
// Stops writing, restores the previous handler.
void uninstall();
// Whether the file is being written.
bool active();

// LOCALSTORAGE_DEBUG=1 in the environment or "--debug" among args.
bool debugWanted(const QStringList &args);

// The log folder and the current file (they need not exist).
QString folder();
QString filePath();

// Size past which the file is rotated, 2 MB by default (tests set less).
qint64 maxSize();
void setMaxSize(qint64 bytes);

// Writes the start-up line: product, version and build, Qt, OS, data folder.
void logStartup();

}
