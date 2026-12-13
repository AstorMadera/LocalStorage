/*
 * LocalStorage - project folders backup to an external drive
 * File:    backupset.h
 * Author:  Astor
 * Created: 04.12.2026   Version: 1.1   Modified: 04.12.2026
 */
#pragma once

#include <QDateTime>
#include <QHash>
#include <QJsonObject>
#include <QStringList>
#include <QTime>
#include <QVector>
#include <QPair>

// A category: folders from anywhere on the computer synced into one drive folder,
// each into its own subfolder, on its own schedule.
struct BackupSet {
    enum Mode { OnConnect, Scheduled, Manual };
    enum Period { Hourly, Daily, Weekly };

    QString id;
    QString name;
    QStringList sources;
    // Subfolder on the drive for each source, keyed by labelKey(source). Fixed when the
    // source is added, so removing or adding another folder never renames existing copies.
    QHash<QString, QString> labels;
    // Subfolders on the drive of folders removed from the category with "keep the copy":
    // never synced or deleted again, and their names are not given to new folders.
    QStringList keptFolders;
    // Subfolders on the drive the user chose to sync into although something else was there
    // (copied by hand, a folder moved to another place). Cleared after the first sync.
    QStringList adoptFolders;
    QString driveUuid;
    QString driveLabel;
    QString targetDir;
    Mode mode = Manual;
    Period period = Daily;
    QTime at = QTime(20, 0);
    int weekday = 5;
    int everyHours = 2;
    QStringList excludes;
    bool enabled = true;
    bool verify = false;
    bool keepDeleted = false;
    // Changed files: the last keepVersions old copies of each are kept in «_Версії» on the
    // drive (Copier); 0: a changed file replaces its copy.
    int keepVersions = 0;

    QDateTime lastRun;
    QDateTime lastSuccess;
    QString lastStatus;    // ok, partial, failed, cancelled, nothing, stopped
    // The last verification of the copy (Controller::requestVerify) of the whole category that ran
    // to the end; syncs never change these, verifications never change the three above.
    QDateTime lastVerified;
    bool lastVerifyOk = false;     // no damaged or missing files found
    bool lastVerifyDeep = false;   // full: contents checked by checksums

    QJsonObject toJson() const;
    static BackupSet fromJson(const QJsonObject &o);

    QString modeText() const;
    // Subfolder names on the drive, in the order of sources.
    QStringList sourceLabels() const;
    // Drops labels of removed sources and gives new sources a free name. reserved: folder
    // names used on the drive by other computers; a new source with such a name becomes
    // "name (thisComputer)".
    void fixLabels(const QStringList &reserved = {}, const QString &thisComputer = {});
    // Name of the category folder on the drive.
    QString folderOnDrive() const { return targetDir.isEmpty() ? name : targetDir; }
    static QString labelKey(const QString &source);
    // name made fit for a folder Explorer can open and delete: characters Windows forbids
    // become '_', trailing dots and spaces go, a device name (CON, NUL, COM1, LPT1 ..., also
    // with an extension: "nul.txt") gets '_' after it. fallback when nothing is left.
    static QString safeFolderName(QString name, const QString &fallback);
    bool scheduleDue(const QDateTime &now) const;
    QDateTime nextRun(const QDateTime &now) const;
};

// Ready-made exclude patterns: (title, patterns).
QVector<QPair<QString, QStringList>> excludePresets();
