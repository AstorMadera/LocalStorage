/*
 * LocalStorage - project folders backup to an external drive
 * File:    folderactions.h
 * Author:  Astor
 * Created: 13.12.2026   Version: 1.0   Modified: 13.12.2026
 */
#pragma once

#include "controller.h"

#include <QObject>

#include <functional>

class QWidget;

// Rules of the category and folder actions: plain data in, a result out. No widgets, no
// Controller, no drives: CategoryActions asks the questions and makes the calls.
namespace folderactions {

// Whose folders folderProblem() checks: a category of the main window, or the folder list of
// the first-run wizard (its own wording). Both refuse a folder on the backup drive itself.
enum class Folders { Category, Wizard };

// Why folder `clean` (cleaned, '/') cannot join `cleanSources` (cleaned) whose copy goes to
// copyRoot on drive d (copyRoot is used only when d is valid), or empty.
QString folderProblem(const QStringList &cleanSources, const QString &clean, const DriveInfo &d,
                      const QString &copyRoot, Folders whose);
// The same for category s (its sources, its folder on drive d).
QString folderProblem(const BackupSet &s, const QString &clean, const DriveInfo &d);

// «Нова категорія» for folders (dropped on the window; may be none): on the first marked drive,
// named after the first folder, with the excludes of the presets found in the folders.
BackupSet newCategory(const QVector<DriveInfo> &markedDrives, const QStringList &folders);
QString deleteQuestion(const BackupSet &s);

// Folders added to category s (from the folder tree).
struct AddResult {
    BackupSet set;          // s with the folders that may join, kept copies taken back, excludes
    QStringList added;      // those folders, cleaned, in the given order
    QStringList problems;   // "folder - why" of the refused ones
};
AddResult addFolders(const BackupSet &s, const QStringList &folders, const DriveInfo &d);
// Status-bar text after adding: now is the category as saved after the name clashes. Only
// the folders of `added` that are in it count (one left out at a name clash is not added);
// empty when none is.
QString addedMessage(const BackupSet &now, const QStringList &added);
// The category of an action was deleted while its question was open: nothing was changed.
QString goneMessage(const QString &setName);
// Removing a category, dropping or deleting its folders while the program works with it (a
// sync, a verification, a repair, a move of a folder: Controller::busyWith). A check of
// changes alone does not refuse.
QString busyRefusal();
QString notAddedText(const QStringList &problems);

// «Прибрати теку»: what happens to its copy on the drive.
enum class CopyFate { Keep, Drop, Cancel };
struct RemovePrompt {
    int index = -1;       // of the folder in s.sources; -1: not in the category
    QString label;        // its subfolder on the drive
    QString text;         // the question
    QString dropButton;   // the button that gives the copy up
};
RemovePrompt removePrompt(const BackupSet &s, const QString &source);
// s without folder p.index; Keep: its subfolder becomes a kept copy. Cancel: s unchanged.
BackupSet removeFolder(const BackupSet &s, const RemovePrompt &p, CopyFate fate);

// The same for several folders at once (from the folder tree): one question for all, with
// the choices and wording of the question about one folder.
struct RemoveManyPrompt {
    QStringList sources;   // those of the category, in the given order
    QStringList labels;    // their subfolders on the drive
    QString text;          // the question; a long list goes to details
    QString details;       // empty: the list is in the text
    QString keepButton;
    QString dropButton;
    QString info;
};
RemoveManyPrompt removeManyPrompt(const BackupSet &s, const QStringList &sources);
// s without `sources`; Keep: their subfolders become kept copies. Cancel: s unchanged.
BackupSet removeFolders(const BackupSet &s, const QStringList &sources, CopyFate fate);
// Status-bar text after n folders of s were taken out.
QString removedMessage(const BackupSet &s, int n, CopyFate fate);

// A new folder whose subfolder name is already taken on the drive.
enum class ClashChoice { Adopt, Separate, Skip };
// Folder src of s and its subfolder when checks (folderChecks of s, one per source, in the
// order of s.sources) say the subfolder is taken. Found by its path: empty src when src is
// not in s or its subfolder is free.
struct Clash {
    QString src;
    QString label;
    FolderGuard::Check check;
    bool valid() const { return !src.isEmpty(); }
};
Clash clashOf(const BackupSet &s, const QString &src, const QVector<FolderGuard::Check> &checks);
struct ClashPrompt {
    QString text;
    QString adoptButton;    // empty: the subfolder cannot be adopted
    QString adoptInfo;
    QString separateButton;
};
ClashPrompt clashPrompt(const QString &src, const QString &label, const FolderGuard::Check &c,
                        const QString &other);
// Folder src of s: Adopt syncs it into the existing `label`, Separate into `other`, Skip
// takes it out of the category.
void applyClash(BackupSet &s, const QString &src, const QString &label, const QString &other,
                ClashChoice choice);
// The questions about the folders `added` to s whose subfolder is taken, one after another:
// their subfolders and checks are those s had before the first answer (by path: a folder
// left out does not change what is asked about the next one). freeName(s now, label): the
// subfolder offered instead; ask: the answer. Returns s with the answers; *asked: whether
// anything was asked.
BackupSet resolveClashes(
    const BackupSet &s, const QStringList &added, const QVector<FolderGuard::Check> &checks,
    const std::function<QString(const BackupSet &, const QString &)> &freeName,
    const std::function<ClashChoice(const Clash &, const ClashPrompt &)> &ask,
    bool *asked = nullptr);

// «У наявну підтеку».
QString adoptQuestion(const QString &source, const QString &label);
BackupSet adoptFolder(const BackupSet &s, const QString &label);
// «В окрему підтеку»: folder `source` of s (subfolder `label`) goes into `other`.
BackupSet separateFolder(const BackupSet &s, const QString &source, const QString &label,
                         const QString &other);
QString separatedMessage(const QString &setName, const QString &source, const QString &other);

// Link of subfolder driveFolder (on the drive, copied by hand) to a folder on this computer.
struct LinkTarget {
    int index = -1;   // the folder in s.sources (the last match); -1: not in the category yet
    QString clean;    // cleaned, '/'
    QString native;
};
LinkTarget linkTarget(const BackupSet &s, const QString &pcFolder);
// A folder not in the category yet (index -1) that cannot join it: the text, else empty.
QString linkProblem(const BackupSet &s, const LinkTarget &t, const DriveInfo &d);
// A folder of the category already synced elsewhere (checks: folderChecks of s): relinking
// would delete that copy at the next sync. The refusal, else empty.
QString linkRefusal(const BackupSet &s, const LinkTarget &t, const QString &driveFolder,
                    const QVector<FolderGuard::Check> &checks);
QString linkQuestion(const LinkTarget &t, const QString &driveFolder);
BackupSet linkFolder(const BackupSet &s, const LinkTarget &t, const QString &driveFolder);
QString linkedMessage(const QString &setName, const LinkTarget &t, const QString &driveFolder);

// «Перенести в категорію»: subfolder `folder` of category from.
struct MoveSource {
    int index = -1;   // the source synced into it; -1: none (kept or copied by hand)
    QString pc;       // that source, native
    bool kept = false;
};
MoveSource moveSource(const BackupSet &from, const QString &folder);
// The new category offered for the folder, and the title of its dialog.
BackupSet newCategoryFor(const BackupSet &from, const QString &folder);
QString newCategoryTitle(const QString &folder);
// The new category ns is on another drive: the folder is not moved. The text, else empty.
QString otherDriveText(const BackupSet &from, const BackupSet &ns, const QString &folder);
// The question; d: the drive of from (paths on it shown when connected), name: the folder's
// name in `to`.
QString moveQuestion(const BackupSet &from, const BackupSet &to, const QString &folder,
                     const QString &name, const MoveSource &m, const DriveInfo &d);
// Exclude patterns of the presets found in the source moved with the folder.
QStringList moveExcludes(const BackupSet &from, const MoveSource &m);
struct StatusText {
    QString text;
    int msec = 0;
};
StatusText moveStarted(Controller::MoveWhen when, const QString &folder, const QString &toName);
QString movedText(const QString &folder, const QString &toName, const QString &name);

// «Перенести вибрані теки в категорію»: subfolders `folders` of category from, one question
// and (to a new category) one new category for all.
BackupSet newCategoryFor(const BackupSet &from, const QStringList &folders);
QString newCategoryTitle(const QStringList &folders);
QString otherDriveText(const BackupSet &from, const BackupSet &ns, const QStringList &folders);
struct ManyPrompt {
    QString text;
    QString details;   // empty: the list is in the text
};
// names: the name of each folder in `to`; d: the drive of from (paths shown when connected).
ManyPrompt moveManyQuestion(const BackupSet &from, const BackupSet &to,
                            const QStringList &folders, const QStringList &names,
                            const DriveInfo &d);
// first: how soon the first of the n moves accepted is made (the others follow it).
StatusText moveManyStarted(Controller::MoveWhen first, int n, const QString &toName);
// The moves refused: "«folder» - why" each.
QString notMovedText(const QStringList &refusals);

// «Збережена копія»: dropped at the next sync.
QString dropKeptQuestion(const BackupSet &s, const QString &folder);
BackupSet dropKept(const BackupSet &s, const QString &folder);
// Several kept copies at once: one question for all (those of `folders` that are kept
// copies of s).
struct DropKeptPrompt {
    QStringList folders;
    QString text;
    QString details;   // empty: the list is in the text
};
DropKeptPrompt dropKeptManyPrompt(const BackupSet &s, const QStringList &folders);
BackupSet dropKept(const BackupSet &s, const QStringList &folders);
QString droppedKeptMessage(const BackupSet &s, int n);

// Pause and resume.
enum class PauseCall { PauseSet, Resume, PauseFolders, ResumeFolders };
// From the folder tree: sources empty - the whole category.
PauseCall pauseCall(const QStringList &sources, bool pause);
// The «Призупинити категорію» item: a paused category goes on, any other is paused.
PauseCall toggleCall(bool paused);
struct MenuItem {
    QString text;
    bool enabled = false;
    QString tip;   // when it is available and what it does (also while disabled)
};
MenuItem pauseItem(const SetState &st);
}

// The category and folder actions of the main window: asks with the dialogs (parent: the
// window), then changes the categories through the Controller.
class CategoryActions : public QObject
{
    Q_OBJECT

public:
    CategoryActions(Controller *c, QWidget *parent);

    void newSet(const QStringList &folders = {});
    void editSet(const QString &id);
    void deleteSet(const QString &id);
    void addFolders(const QString &id, const QStringList &folders);
    void removeFolder(const QString &id, const QString &source);
    void dropKeptCopy(const QString &id, const QString &folder);
    // Several folders at once (from the folder tree): one question, one change of the
    // category, one status-bar message; one folder: as removeFolder, dropKeptCopy.
    void removeFolders(const QString &id, const QStringList &sources);
    void dropKeptCopies(const QString &id, const QStringList &folders);
    // A folder whose subfolder on the drive holds something else: sync into it anyway
    // (adopt) or into a subfolder of its own.
    void adoptFolder(const QString &id, const QString &source);
    void separateFolder(const QString &id, const QString &source);
    // Moves subfolder `folder` of category id into category toId (empty: a new category).
    void moveFolder(const QString &id, const QString &folder, QString toId);
    // Several subfolders: one question (or one new category for all), then a move of each.
    void moveFolders(const QString &id, const QStringList &folders, QString toId);
    // Syncs pcFolder into driveFolder, a subfolder of the category already on the drive
    // (copied by hand): adds pcFolder to the category if needed.
    void linkFolder(const QString &id, const QString &driveFolder, const QString &pcFolder);
    // Pause from the folder tree (sources empty: the category) and the category menu item.
    void pause(const QString &id, const QStringList &sources, bool pause);
    void togglePause(const QString &id);

signals:
    void message(const QString &text, int msec);   // for the status bar
    void selectRequested(const QString &id);       // show this category

private:
    // Asks what to do with new folders whose subfolder name is already on the drive.
    void resolveNewFolders(const QString &id, const QStringList &added);

    Controller *m_c;
    QWidget *m_parent;
};
