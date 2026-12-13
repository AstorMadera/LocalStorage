/*
 * LocalStorage - project folders backup to an external drive
 * File:    sourcetree.h
 * Author:  Astor
 * Created: 12.12.2026   Version: 1.0   Modified: 13.12.2026
 */
#pragma once

#include "backupset.h"
#include "controller.h"
#include "drivewatcher.h"
#include "folderguard.h"

#include <QDateTime>
#include <QHash>
#include <QIcon>
#include <QPointer>
#include <QSet>
#include <QWidget>

#include <atomic>
#include <functional>
#include <memory>

class QAction;
class QPushButton;
class QThreadPool;
class QTimer;
class QTreeWidget;
class QTreeWidgetItem;

// Folders of a category as a tree: the category folder on the drive, its subfolders and
// the folders on this computer they are copied from. Subfolders open on demand; excluded
// ones are shown greyed. Everything else in the category folder on the drive is listed
// too, coloured by origin: another computer, a kept copy, or copied by hand. Folder sizes
// are counted in the background. Adds and removes folders of the category.
// Left of the category folder and of each folder of the category a mark shows what a sync
// does there: a rotor coloured by stage, a dot while waiting, a tick or an error sign after.
class SourceTree : public QWidget
{
    Q_OBJECT
public:
    explicit SourceTree(QWidget *parent = nullptr);
    ~SourceTree() override;

    // What the tree shows from the disks, read by readDisk() on any thread (a worker: the
    // backup drive may be slow) and shown by showCategory() without touching any disk.
    struct DiskView {
        struct Entry {
            QString name;
            QString path;   // absolute
            bool dir = false;
            qint64 size = 0;
        };
        QString destRoot;                           // the category folder the view is of
        bool driveRead = false;                     // the category folder was listed
        QVector<Entry> onDrive;                     // its entries: folders first, by name
        QStringList sources;                        // the sources looked at, in set order
        QVector<bool> sourceDirs;                   // ... each one a folder on this computer
        QVector<FolderGuard::Check> checks;         // ... FolderGuard result (connected only)
        QVector<marker::DriveCategory> sharing;     // categories sharing the drive folder
    };
    // Reads what showCategory needs. driveRoot: the root of the connected drive, empty when
    // it is not connected (then only the sources are looked at). Any thread; plain values.
    static DiskView readDisk(const BackupSet &set, const QString &destRoot,
                             const QString &driveRoot);
    // destRoot: the category folder on the drive, or a description when it is not connected.
    // view: what was read for it (readDisk), maybe for an older version of set or not at all
    // (a default DiskView): sources not in it are shown without their state until the next.
    // Never touches a disk; rebuilds the rows only when something shown has changed.
    void showCategory(const BackupSet &set, const QString &destRoot, bool driveConnected,
                      const DiskView &view);
    // The same, reading the disks on the calling thread (with the sharing and checks given:
    // Controller::sharing, Controller::folderChecks; empty when the drive is not connected).
    void setCategory(const BackupSet &set, const QString &destRoot, bool driveConnected,
                     const QVector<marker::DriveCategory> &sharing = {},
                     const QVector<FolderGuard::Check> &checks = {});
    void clear();
    // The engine works on the backup drive of this category: its folders there are not
    // counted (folder sizes) meanwhile; counting goes on when it is free again.
    void setDriveBusy(bool busy);

    // Every read of a disk by the tree and the main window is noted here (what: a short name).
    // The hook (tests) hears those made on the GUI thread; empty: nothing is noted.
    static void noteDisk(const char *what);
    static void setDiskHook(std::function<void(const char *what)> hook);
    // What the controller does with this category now (paused: the category is paused,
    // Controller::isPaused; paused folders come in state.pausedFolders).
    void setActivity(const SetState &state, bool paused);
    // Categories a subfolder can be moved to ("Перенести в категорію").
    struct MoveTarget {
        QString id;
        QString name;
        QString why;   // empty: possible; otherwise why not (another drive...)
    };
    void setMoveTargets(const QVector<MoveTarget> &targets) { m_moveTargets = targets; }
    // Whether a sync of a folder is already running or queued: it is not offered again.
    void setPendingCheck(std::function<bool(const QString &)> f) { m_pending = std::move(f); }

    // Commands for the rows `rows` (the selected ones; at: the row a menu is opened at, used
    // when nothing is selected - but removing a folder or deleting a kept copy needs a real
    // selection), in menu order with separators between groups. Built from what the rows
    // recorded when they were made: no disk is read (selection changes stay quick). One source for
    // the context menu, the keys of the tree and the buttons under it. Each action is named
    // (objectName) after its command: sync, verify, check, pause, resume, pauseCategory,
    // resumeCategory, report, openPc, openDrive, remove, dropKept, adopt, separate, link,
    // move (a submenu), add; its shortcuts are the keys it has in the tree. Actions with the
    // property "keyOnly" are not in the menu but work from the keyboard. For several rows
    // only commands valid for all of them are offered. The actions belong to owner; nothing
    // is shown.
    QList<QAction *> actionsFor(const QList<QTreeWidgetItem *> &rows, QTreeWidgetItem *at,
                                QWidget *owner);
    // The same for the selected rows of the tree, in tree order.
    QList<QAction *> selectionActions(QWidget *owner);

    // Folder sizes are being counted in the background now (sizingChanged tells when that
    // changes): the category shown and the folder counted first of those still counting.
    // One walk at a time on the backup drive, at most two on this computer; the walks of a
    // category shown before stop when another one is shown.
    bool sizing() const { return !m_sizing.isEmpty(); }
    QString sizingCategory() const;
    QString sizingFolder() const;
    // Makes subfolder `folder` of the category (its name on the drive) the current row and
    // scrolls to it. Returns false when the tree has no such folder.
    bool revealFolder(const QString &folder);

signals:
    // The report of the last sync should be shown.
    void reportRequested();
    // Subfolder `folder` of the category folder on the drive should go to category toId;
    // an empty toId: to a new category.
    void moveRequested(const QString &folder, const QString &toId);
    // The same for several subfolders at once: one question, one new category for all
    // (as above).
    void moveManyRequested(const QStringList &folders, const QString &toId);
    void addRequested(const QStringList &folders);
    void removeRequested(const QString &source);
    // Several folders of the category (sources) should leave it: one question for all.
    // Offered for a multi-selection only while connected; one folder uses removeRequested.
    void removeManyRequested(const QStringList &sources);
    // A kept copy (folder removed from the category earlier) should be deleted from the drive.
    void dropKeptRequested(const QString &folder);
    // Several kept copies should be deleted from the drive: one question for all (as above).
    void dropKeptManyRequested(const QStringList &folders);
    void adoptRequested(const QString &source);
    // Sync just this folder of the category now.
    void syncRequested(const QStringList &sources);
    // Verify the copy of these folders of the category (a choice quick / full follows).
    void verifyRequested(const QStringList &sources);
    // A folder on the drive (copied by hand) should be synced from pcFolder from now on.
    void linkRequested(const QString &driveFolder, const QString &pcFolder);
    void separateRequested(const QString &source);
    // Pause (pause true) or go on with these folders of the category; empty: the category.
    void pauseRequested(const QStringList &sources, bool pause);
    // Check the changes of these folders now (at full speed).
    void checkRequested(const QStringList &sources);
    // Counting of folder sizes started or ended (sizing()).
    void sizingChanged();

protected:
    void dragEnterEvent(QDragEnterEvent *e) override;
    void dropEvent(QDropEvent *e) override;
    void showEvent(QShowEvent *e) override;
    void hideEvent(QHideEvent *e) override;
    bool eventFilter(QObject *o, QEvent *e) override;

private:
    // Opens a folder in Explorer if it is one (looked at in a worker, not on the GUI thread).
    void openFolder(const QString &path);
    // Whether the folder of a row on this computer / its copy on the drive is a folder, as
    // read when the rows were made (DiskView); never asks the disk.
    bool pcDir(const QTreeWidgetItem *item) const;
    bool driveDir(const QTreeWidgetItem *item) const;
    bool sourceDir(const QString &source) const;
    // Stops the walks counting sizes: those on the drive (drive) or all of them.
    void cancelSizing(bool driveOnly);
    // The rotor of a running mark turns only while the tree can be seen.
    void updateSpin();
    void fillChildren(QTreeWidgetItem *item);
    void updateButtons();
    QString pathOf(const QTreeWidgetItem *item) const;
    QString drivePathOf(const QTreeWidgetItem *item) const;
    QString sourceOf(const QTreeWidgetItem *item) const;
    bool isPausedSource(const QString &source) const;
    // SetState::ResultKind of the marks of a row (the last sync or verification).
    int resultKindOf(const QTreeWidgetItem *item) const;
    // Folders of the category among rows that can be synced now.
    QStringList syncableSources(const QList<QTreeWidgetItem *> &rows) const;
    QString openPathOf(const QTreeWidgetItem *item, bool preferDrive) const;
    // Selected rows in tree order.
    QList<QTreeWidgetItem *> selectedRows() const;
    // Runs the first of the commands ids offered for the selection, if it is enabled.
    bool runCommand(const QStringList &ids);
    // Key k pressed in the tree: runs its command; false if k is not a key of the tree.
    bool runKey(const QKeySequence &k);
    bool isTreeKey(const QKeySequence &k) const;
    void selectAllFolders();
    void showMenu(const QPoint &globalPos);
    void showMenuAtCurrent();
    void linkToComputer(const QString &driveFolder);
    void startSizing();
    // The tree keeps room for its header and four rows (layouts never squeeze it below).
    void updateTreeMinimum();
    void showSizes();
    void showSize(QTreeWidgetItem *item);
    // Icon of a row: its activity mark (or room for it) and then base.
    void setBaseIcon(QTreeWidgetItem *item, const QIcon &base);
    QIcon composeIcon(const QIcon &base, int mark);
    int markOf(const QTreeWidgetItem *item) const;
    void applyActivity(bool force);

    QVector<MoveTarget> m_moveTargets;
    std::function<bool(const QString &)> m_pending;
    SetState m_activity;
    bool m_paused = false;
    int m_angle = 0;
    QTimer *m_spin;
    bool m_spinning = false;              // a mark of a row turns
    QPointer<QWidget> m_watchedWindow;    // the window whose minimising stops the rotor
    // base icon key + mark (+ frame of a turning mark) + pixel ratio -> composed icon
    QHash<QString, QIcon> m_iconCache;

    // Sizes of every folder of one source, counted with the excludes in excludesSig.
    struct SourceSizes {
        QString excludesSig;
        QDateTime at;
        QHash<QString, qint64> dirs;   // dirKey(path) -> bytes that are copied
    };
    QHash<QString, SourceSizes> m_sizes;   // dirKey(source) -> sizes
    struct SizingJob {
        QString category, folder;   // for sizingCategory(), sizingFolder()
        quint64 seq = 0;            // order of starting
        bool drive = false;         // a folder on the backup drive
        std::shared_ptr<std::atomic_bool> token;   // false: stop
    };
    // dirKey(source) + '\n' + excludesSig in progress -> its walk.
    QHash<QString, SizingJob> m_sizing;
    quint64 m_sizingSeq = 0;
    // Tokens of the walks started for the category shown (false: stop), drive and computer.
    std::shared_ptr<std::atomic_bool> m_driveToken, m_pcToken;
    QThreadPool *m_drivePool;   // one walk at a time on the backup drive
    QThreadPool *m_pcPool;      // two at most on this computer
    bool m_driveBusy = false;   // setDriveBusy

    QTreeWidget *m_tree;
    QPushButton *m_add, *m_remove, *m_open;
    QPushButton *m_action;   // what to do with the selected row: adopt, separate, link
    QString m_actionId;      // its command
    BackupSet m_set;
    QString m_destRoot;
    bool m_connected = false;
    QString m_signature;
    // Per source of m_set: known to be a folder on this computer (DiskView; false while not read).
    QHash<QString, bool> m_sourceDirs;
};
