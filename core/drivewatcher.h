/*
 * LocalStorage - project folders backup to an external drive
 * File:    drivewatcher.h
 * Author:  Astor
 * Created: 04.12.2026   Version: 1.1   Modified: 04.12.2026
 */
#pragma once

#include "backupset.h"
#include "types.h"

#include <QHash>
#include <QObject>
#include <QTimer>

// Paths and marker file in the hidden .localstorage folder of a backup drive.
namespace marker {
QString dir(const QString &root);                       // <root>/.localstorage
QString manifestPath(const QString &root, const QString &setId);
QString setCopyPath(const QString &root, const QString &setId);
QString read(const QString &root, QString *label = nullptr);
bool write(const QString &root, const QString &label, QString *uuid, QString *error);

// This computer as named in the category descriptions on drives. aliases: ids this computer
// had before (a random id of versions before 0.20, kept in its settings and on the drives):
// descriptions and copies written under them are this computer's too.
void setThisComputer(const QString &id, const QString &name,
                     const QStringList &aliases = QStringList());
QString thisComputerId();
QString thisComputerName();
QStringList thisComputerAliases();
// id is this computer's (its id now or an earlier one). Empty: false.
bool isThisComputer(const QString &id);

// A category description found on the drive (.localstorage/sets/<id>.set.json).
struct DriveCategory {
    BackupSet set;
    QString computerId;      // empty: written by LocalStorage before 0.11
    QString computerName;
    QDateTime updated;
    bool deleted = false;    // the category was deleted in the program (0.20 and later)
    // Written by another computer. Descriptions without a computer (older versions) or of
    // categories deleted on this computer are not "other": they never block a sync.
    bool otherComputer() const { return !computerId.isEmpty() && !isThisComputer(computerId); }
};
// Writes the description of a category of this computer.
bool writeSetCopy(const QString &root, const BackupSet &set);
// Marks the description of a category as deleted in the program; it stays on the drive (the
// subfolders it owned are still named by it) but is never restored. false: no description
// there, or it cannot be written.
bool markSetDeleted(const QString &root, const QString &setId);
// The computer id the description of setId names; empty when there is none.
QString setCopyComputer(const QString &root, const QString &setId);
QVector<DriveCategory> categories(const QString &root);

// This computer on the drive: .localstorage/computers/<id>.json with its name and the ids it
// had before. Read back after its settings are lost, so that the categories it wrote under an
// earlier id are still found to be its own.
bool writeComputer(const QString &root);
QStringList computerAliases(const QString &root, const QString &id);
// Categories of other computers (or other categories) using the same folder on the drive.
QVector<DriveCategory> sharing(const QString &root, const BackupSet &set);
// Subfolder names other computers' categories use there, kept copies included.
QStringList reservedFolders(const QString &root, const BackupSet &set);
}

// Polls volumes and reports backup drives being plugged in or removed.
class DriveWatcher : public QObject
{
    Q_OBJECT
public:
    explicit DriveWatcher(QObject *parent = nullptr);

    void start(int intervalMs = 2000);
    void refresh();

    QVector<DriveInfo> volumes() const;
    DriveInfo find(const QString &uuid) const;
    bool isConnected(const QString &uuid) const { return find(uuid).isValid(); }

signals:
    void driveAppeared(const DriveInfo &d);
    void driveRemoved(const QString &uuid);
    void volumesChanged();

private:
    QTimer m_timer;
    QVector<DriveInfo> m_volumes;
    QHash<QString, DriveInfo> m_marked;
    bool m_first = true;
};
