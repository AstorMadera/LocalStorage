/*
 * LocalStorage - project folders backup to an external drive
 * File:    mainwindow.h
 * Author:  Astor
 * Created: 04.12.2026   Version: 1.1   Modified: 04.12.2026
 */
#ifndef MAINWINDOW_H
#define MAINWINDOW_H

#include "busymap.h"
#include "sourcetree.h"
#include "types.h"

#include <QElapsedTimer>
#include <QHash>
#include <QMainWindow>
#include <QSet>
#include <QSystemTrayIcon>

#include <optional>

struct BackupSet;
struct SetState;
class BusyIndicator;
class CategoryActions;
class Controller;
class ProgressPanel;
class ScheduleEdit;
class SetListModel;
class SourceTree;
class SyncFlow;
class QAbstractButton;
class QLabel;
class QListView;
class QMenu;
class QPushButton;
class QStackedWidget;
class QThreadPool;
class QTimer;

// Main window: category list, category details with its folder tree, progress panel and tray icon,
// and at the right end of the toolbar the activity indicator of the whole program.
// The actions on categories and folders are CategoryActions, syncs and plans SyncFlow.
class MainWindow : public QMainWindow
{
    Q_OBJECT

public:
    explicit MainWindow(Controller *c, QWidget *parent = nullptr);
    ~MainWindow() override;

    void showFromTray();
    // Windows ends the session (shutdown, log-off, restart) or an installer closes the program
    // (Restart Manager, ENDSESSION_CLOSEAPP): never the tray, never a question. The running
    // job is cancelled and the program quits at once; Windows is asked to wait while the
    // engine finishes (platform::blockShutdown). Called from nativeEvent; repeats do nothing.
    void endSession();
    // Whether a native message asks for that: WM_QUERYENDSESSION (any lParam, also
    // ENDSESSION_CLOSEAPP), or WM_ENDSESSION with wParam TRUE. False off Windows.
    static bool endsSession(unsigned message, quintptr wParam);
    // What «Вийти» asks before quitting while a = Controller::activity(), or empty when it
    // quits at once: the rule of SettingsDialog::restartBlockedBy (nothing runs, a background
    // check of changes, a verification of the copy: they start again later and never change
    // the copy). Planning, copying, a check asked for, a folder moving, a repair, a job still
    // stopping and a plan window waiting for a decision (planWindow) always ask.
    static QString quitQuestion(const ActivityInfo &a, bool planWindow);
    // The notice when the window first goes to the tray: what the program does there by itself,
    // by the modes of the categories (enabled and not «Лише за командою»: on connecting the
    // drive, by the schedule); none such: it waits for the user's commands.
    static QString trayHint(const QVector<BackupSet> &sets);
    // «Перевірка копії» of a category never verified whole: «перевірено частково: N з M тек»
    // when some of its folders were verified on their own in this session (their marks are of
    // a verification: SetState::markKind, with a result in folderDone or folderErrors); empty
    // otherwise. The program keeps no per-folder verification across restarts.
    static QString partialVerifyText(const BackupSet &s, const SetState &st);

protected:
    void closeEvent(QCloseEvent *e) override;
    void dragEnterEvent(QDragEnterEvent *e) override;
    void dropEvent(QDropEvent *e) override;
    bool nativeEvent(const QByteArray &type, void *message, qintptr *result) override;

private:
    void buildUi();
    void buildTray();
    QString currentId() const;
    void select(const QString &id);
public:
    // Offers the first-run wizard when there are no categories yet.
    void firstRun();

private:
    void updateDetails();
    // updateDetails once, within 250 ms, for any number of calls (stateChanged comes per folder).
    void scheduleDetails();
    // The folder tree of the category shown. What it shows from the disks is read in
    // m_diskPool on copies of the category and its drive (SourceTree::readDisk), never on
    // this thread; meanwhile the tree shows what was read last. reread: read again although
    // nothing the tree is built from has changed (the drive, a run, a move, a minute passed).
    void refreshTree(bool reread);
    struct TreeRead {
        quint64 gen = 0;
        QString key;        // what the tree is built from (treeKey and the drive)
        BackupSet set;
        QString destRoot;   // the category folder on the drive, or a description
        QString driveRoot;  // the drive's root; empty: not connected
    };
    void startRead(const TreeRead &r);
    void onTreeRead(const TreeRead &r, const SourceTree::DiskView &v);
    // Whether the engine works on the drive of category s now.
    bool busyOnDrive(const BackupSet &s) const;
    // A plan window waits for a decision.
    bool planWindowOpen() const;
    void updateStatusBar();
    void updateTray();
    void onRunFinished(const RunResult &r);
    void onFolderMoved(const QString &fromId, const QString &folder, const QString &toId,
                       const QString &name, const QString &error);
    void notify(const QString &title, const QString &text, bool warning);
    void quitApp();
    // The activity indicator: Controller::activity() (and the folder sizes being counted, the
    // speed, the result of the job that ended) shown on m_busy.
    void updateBusy();
    void noteResult(const BusyActivity &result, const QString &setId, const QString &folder);
    // A click on the indicator: the category of the job running or waiting is selected and its
    // folder made visible in the tree.
    void revealActivity();

    Controller *m_c;
    CategoryActions *m_actions;   // the actions on categories and folders, with their questions
    SyncFlow *m_sync;             // syncs and verifications asked by hand, plan windows
    SetListModel *m_model;
    QListView *m_list;
    QStackedWidget *m_stack;
    QLabel *m_title, *m_status, *m_dest, *m_nextRun, *m_excludes, *m_last, *m_changes;
    QLabel *m_verified;
    ScheduleEdit *m_schedule;
    SourceTree *m_tree;
    QPushButton *m_copy, *m_check, *m_eject;
    QAbstractButton *m_more;   // «Ще»: a menu button (QToolButton, QPushButton in the classic look)
    ProgressPanel *m_progress;
    QLabel *m_drivesLabel;
    BusyIndicator *m_busy;
    QTimer *m_busyTimer;              // refreshes the speed while a job measured in bytes runs
    QTimer *m_resultTimer;            // the result shown changes by time (ResultHold::changesAt)
    QElapsedTimer m_busyClock;
    busymap::SpeedMeter m_speed;
    busymap::ResultHold m_result;
    BusyActivity m_busyNow;           // the controller's activity as shown before any result
    BusyActivity::Kind m_lastJob = BusyActivity::Idle;
    QString m_resultSetId, m_resultFolder;
    QSystemTrayIcon *m_tray = nullptr;
    QMenu *m_trayRunMenu = nullptr;
    bool m_quitting = false;
    bool m_endingSession = false;   // endSession() was called
    bool m_trayHintShown = false;
    QTimer *m_detailsTimer;           // scheduleDetails
    QThreadPool *m_diskPool;          // reads of the disks for the tree, one at a time
    quint64 m_treeGen = 0;            // the last read asked for
    quint64 m_shownGen = 0;           // the read the tree shows
    bool m_reading = false;
    std::optional<TreeRead> m_nextRead;   // asked while another read runs
    QString m_treeKey;                // what the tree was last built for
    QHash<QString, SourceTree::DiskView> m_views;   // category id -> its last read
    // Category whose last sync ended with errors: a click on the notice opens its report.
    QString m_reportSetId;
    QDateTime m_reportAt;
};
#endif // MAINWINDOW_H
