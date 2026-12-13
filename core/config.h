/*
 * LocalStorage - project folders backup to an external drive
 * File:    config.h
 * Author:  Astor
 * Created: 04.12.2026   Version: 1.2   Modified: 13.12.2026
 */
#pragma once

#include "backupset.h"

#include <QJsonObject>
#include <QJsonValue>
#include <QString>
#include <QVector>

// Application-wide settings.
struct AppOptions {
    bool closeToTray = true;
    bool notifications = true;
    int remindDays = 7;
    QString computerName;
    // Marks this computer's categories on drives: Config::stableComputerId() (the same after a
    // reinstall or with its settings lost), a random one only where Windows gives none.
    QString computerId;
    // Ids this computer had before (versions before 0.20 made a random one): what was written
    // under them is this computer's too.
    QStringList computerAliases;
    // Categories deleted while their drive was not connected, "<drive uuid>|<category id>":
    // their descriptions there are marked deleted when it is (never restored then).
    QStringList deletedOnDrive;
    // Automatic checks of changes (on start, when a drive appears): how hard they may load
    // the computer. Values of Throttle::Mode: 0 Fast, 1 Background, 2 WhenIdle.
    int checkMode = 1;
    int checkMaxAgeHours = 12;   // a folder checked this recently is not checked again (1-168)
    // The look, «Вигляд» (ui/theme.h): classic, modern-light, modern-dark, modern-system.
    // Read before the window is built (main.cpp, Config::readOption); applies after a restart.
    QString look = "classic";
};

// A folder move (Controller::moveFolder) whose drive part may be done while its category part
// is not saved yet. Written before anything on the drive is touched, dropped once both
// categories are saved with the result; one left at a start is settled (Controller) before
// any job of either category runs.
struct PendingMove {
    QString fromId;             // the category the folder leaves
    QString toId;               // the category it goes to
    QString folder;             // subfolder in fromId
    QString name;               // subfolder it gets in toId
    QString source;             // the folder on this computer synced into it, if any
    QStringList extraExcludes;  // added to toId with it
    // name was added to the keptFolders of toId while the move runs: a sync of toId never
    // removes what it finds there (the files may already be listed in its manifest).
    bool guard = false;

    QJsonObject toJson() const;
    static PendingMove fromJson(const QJsonObject &o);
};

// settings.json in the data folder: sets and options.
class Config
{
public:
    static QString dataDir();
    static void setDataDir(const QString &dir);
    // The id of this computer from Windows (the same after a reinstall); empty if none.
    static QString stableComputerId();

    bool load(QString *error = nullptr);
    bool save(QString *error = nullptr) const;

    // One value of "options" in settings.json, without loading the rest (main() reads the look
    // before anything else is built). Undefined if the file or the key is missing or unreadable.
    static QJsonValue readOption(const QString &key);
    // A stored look value as it is kept: one of the known values, else "classic".
    static QString normalizedLook(const QString &look);

    QVector<BackupSet> sets;
    AppOptions options;
    QVector<PendingMove> pendingMoves;

    BackupSet *find(const QString &id);
    const BackupSet *find(const QString &id) const;

    static bool autostart();
    static void setAutostart(bool on);

private:
    static QString s_dataDir;
};
