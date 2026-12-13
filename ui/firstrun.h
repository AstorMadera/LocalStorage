/*
 * LocalStorage - project folders backup to an external drive
 * File:    firstrun.h
 * Author:  Astor
 * Created: 13.12.2026   Version: 1.0   Modified: 13.12.2026
 */
#pragma once

#include "backupset.h"
#include "types.h"

#include <QWizard>
#include <functional>

class Controller;
class FrDrivePage;
class FrFoldersPage;
class FrWhenPage;
class FrSummaryPage;

// Everything the first-run wizard will create, built by the pure functions below.
struct FirstRunChoice {
    DriveInfo drive;          // the chosen volume (uuid is empty when it is not marked yet)
    bool needsMark = false;   // markDrive(drive.root, label) is called on «Готово»
    QString label;            // name of the backup drive (new one when needsMark)
    BackupSet set;            // the category; driveUuid is filled in by apply() when needsMark
    bool syncNow = true;
};

// Page logic of the wizard: pure functions, no drives or settings are touched.
namespace firstrun {
// Root of the drive Windows lives on, "C:/".
QString systemRoot();
bool sameRoot(const QString &a, const QString &b);
// Volumes offered as a backup drive: all but the system drive; marked drives first,
// then removable, then internal ones.
QVector<DriveInfo> offered(const QVector<DriveInfo> &all, const QString &systemRoot);
// Index of the drive to preselect: the first marked, else the first removable, else -1.
int preferred(const QVector<DriveInfo> &drives);
// Default name for a drive being marked (as DrivesDialog proposes it).
QString defaultLabel(const DriveInfo &d);
bool isFat(const DriveInfo &d);
// Category name: the first folder's name, «Документи» when there is none.
QString defaultName(const QStringList &sources);
// Why folder `clean` (cleaned, '/') cannot join `sources` of a category in drive folder
// targetDir on drive d, or empty. The rules of the main window (folderactions::folderProblem,
// "not on the backup drive itself" included), in the wording of the wizard.
QString folderProblem(const QStringList &sources, const QString &clean, const DriveInfo &d,
                      const QString &targetDir);
// What blocks the folders page: no name, no folders, nested or duplicate folders, a folder
// that contains the category folder on the drive. Empty when all is well.
QString foldersProblem(const QString &name, const QStringList &sources, const DriveInfo &d);
// Adds folders (any separators) to *sources; the refused ones go to *problems as
// "path - why". Returns the added ones (cleaned).
QStringList addFolders(QStringList *sources, const QStringList &folders, const DriveInfo &d,
                       const QString &targetDir, QStringList *problems);
// Preset titles found in the folders (SetEditor::detectPresets) and their patterns.
QStringList detectedPresets(const QStringList &sources);
QStringList autoExcludes(const QStringList &presets);
FirstRunChoice makeChoice(const DriveInfo &d, const QString &label, const QString &name,
                          const QStringList &sources, BackupSet::Mode mode, bool keepDeleted,
                          bool syncNow);
// What blocks «Готово», or empty.
QString problem(const FirstRunChoice &c);
// One volume: the same root and uuid; an unmarked one also by volume name, file system and
// size (another stick at the same letter is another drive).
bool sameDrive(const DriveInfo &a, const DriveInfo &b);
// «Готово» with a would do what b showed: the same drive, name and category.
bool sameChoice(const FirstRunChoice &a, const FirstRunChoice &b);
// Lines of the summary page.
QStringList summary(const FirstRunChoice &c);
// Marks the drive if needed and adds the category. The only function with side effects.
bool apply(Controller *c, const FirstRunChoice &choice, QString *setId, QString *error);
}

// First-run wizard: chooses (and prepares) a backup drive, creates the first category.
// Nothing is written before «Готово»: then the drive is marked if it is not marked yet
// (hidden folder .localstorage on it) and the category is added. Cancel changes nothing.
//
// Caller, after exec() == QDialog::Accepted:
//   select(createdSetId());              // show the new category in the main window
//   if (syncNow()) copyNow(createdSetId());
// The category and the drive mark already exist then; nothing else is needed.
class FirstRunWizard : public QWizard
{
    Q_OBJECT
public:
    enum Page { Welcome, Drive, Folders, When, Summary };

    explicit FirstRunWizard(Controller *c, QWidget *parent = nullptr);
    // True when there are no categories yet.
    static bool shouldOffer(const Controller *c);
    QString createdSetId() const { return m_setId; }
    bool syncNow() const;

    // What «Готово» would create now.
    FirstRunChoice choice() const;
    // Tests: volumes instead of Controller::volumes()/refreshDrives(), system drive root.
    void setVolumeSource(std::function<QVector<DriveInfo>()> volumes,
                         std::function<void()> refresh = {});
    void setSystemRoot(const QString &root);
    // Folders dropped or picked (also used by drag-and-drop).
    void addFolders(const QStringList &folders);

    void accept() override;

private:
    friend class FrDrivePage;
    friend class FrFoldersPage;
    friend class FrWhenPage;
    friend class FrSummaryPage;

    Controller *m_c;
    std::function<QVector<DriveInfo>()> m_volumes;
    std::function<void()> m_refresh;
    QString m_systemRoot;
    QString m_setId;
    FrDrivePage *m_drive = nullptr;
    FrFoldersPage *m_folders = nullptr;
    FrWhenPage *m_when = nullptr;
    FrSummaryPage *m_summary = nullptr;
};
