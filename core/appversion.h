/*
 * LocalStorage - project folders backup to an external drive
 * File:    appversion.h
 * Author:  Astor
 * Created: 12.12.2026   Version: 1.0   Modified: 12.12.2026
 */
#pragma once

#include <QString>

// Defined by version.pri from version.txt and git.
#ifndef APP_VERSION
#define APP_VERSION "0.0.0"
#endif
#ifndef APP_BUILD
#define APP_BUILD "local"
#endif

namespace appver {
// "0.9.0"
inline QString version() { return QStringLiteral(APP_VERSION); }
// "0.9.0 (1a2b3c4)"; '+' after the commit marks uncommitted changes.
inline QString full() { return QStringLiteral(APP_VERSION " (" APP_BUILD ")"); }
// "LocalStorage 0.9.0", written into the service files on the drive and into reports.
inline QString product() { return QStringLiteral("LocalStorage " APP_VERSION); }
}
