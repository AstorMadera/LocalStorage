/*
 * LocalStorage - project folders backup to an external drive
 * File:    restoredialog.h
 * Author:  Astor
 * Created: 04.12.2026   Version: 1.2   Modified: 13.12.2026
 */
#pragma once

#include "backupset.h"
#include "restorer.h"
#include "types.h"

#include <QDialog>
#include <QMutex>

#include <atomic>
#include <functional>

class QButtonGroup;
class QFileSystemModel;
class QFrame;
class QGroupBox;
class QLabel;
class QProgressBar;
class QPushButton;
class QSortFilterProxyModel;
class QStackedWidget;
class QThread;
class QTimer;
class QTreeView;
class QTreeWidget;

// Restores files of the copy in steps: choose files and where to, see the plan (new files,
// conflicts and what the chosen policy does with them), run with progress, see the result.
// Work runs in a thread of its own; the drive is only read.
class RestoreDialog : public QDialog
{
    Q_OBJECT
public:
    RestoreDialog(const BackupSet &set, const DriveInfo &drive, QWidget *parent = nullptr);
    ~RestoreDialog() override;

    // Closing while work runs cancels it first.
    void reject() override;

private:
    enum Page { Browse, Working, Preview, Result };

    QWidget *makeBrowsePage(const DriveInfo &drive);
    QWidget *makeWorkingPage();
    QWidget *makePreviewPage();
    QWidget *makeResultPage();

    QStringList selectedPaths() const;
    bool knownPlace(const QString &path) const;
    void selectionChanged();
    // Selects the folder of the versions of the current file in «_Версії».
    void showVersions();
    // Selects path in the tree; the model lists folders in the background, so it tries again
    // a while until the path is there.
    void jumpTo(const QString &path, int tries);
    void startPlan(bool toOriginal);
    void planReady(const RestorePlan &plan);
    void policyChanged();
    void startRun();
    void runReady(const RestoreResult &r);
    void openDestination();
    void work(std::function<void()> job, std::function<void()> done);
    void poll();
    RestorePolicy policy() const;
    QString targetText() const;

    BackupSet m_set;
    QString m_root;
    RestoreTarget m_original;
    QString m_lastFolder;
    RestorePlan m_plan;
    RestoreResult m_result;

    QStackedWidget *m_pages = nullptr;
    QFileSystemModel *m_fs = nullptr;
    QSortFilterProxyModel *m_proxy = nullptr;
    QTreeView *m_view = nullptr;
    QLabel *m_place = nullptr;
    QPushButton *m_toOrig = nullptr;
    QPushButton *m_toDir = nullptr;
    QPushButton *m_versions = nullptr;   // «Попередні версії...» of the current file
    QString m_versionsDir;               // its folder in «_Версії»

    QLabel *m_workTitle = nullptr;
    QLabel *m_workFile = nullptr;
    QLabel *m_workCount = nullptr;
    QProgressBar *m_bar = nullptr;
    QPushButton *m_stop = nullptr;

    QLabel *m_summary = nullptr;
    QFrame *m_warnBox = nullptr;
    QLabel *m_warnings = nullptr;
    QGroupBox *m_policyBox = nullptr;
    QButtonGroup *m_policy = nullptr;
    QLabel *m_willWrite = nullptr;
    QTreeWidget *m_conflicts = nullptr;
    QPushButton *m_go = nullptr;

    QLabel *m_resultTitle = nullptr;
    QLabel *m_resultText = nullptr;
    QTreeWidget *m_errors = nullptr;
    QPushButton *m_openDest = nullptr;

    QThread *m_thread = nullptr;
    QTimer *m_poll = nullptr;
    bool m_running = false;   // restoring (not planning)
    std::atomic_bool m_cancel{false};
    std::atomic<qint64> m_done{0};
    std::atomic<qint64> m_total{0};
    std::atomic_int m_index{0};
    std::atomic_int m_count{0};
    std::atomic_int m_looked{0};
    QMutex m_mutex;
    QString m_current;
};
