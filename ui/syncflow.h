/*
 * LocalStorage - project folders backup to an external drive
 * File:    syncflow.h
 * Author:  Astor
 * Created: 13.12.2026   Version: 1.0   Modified: 13.12.2026
 */
#pragma once

#include "controller.h"

#include <QObject>
#include <QVector>

class QWidget;

// Rules of the sync and verification flow: plain data in, a result out.
namespace syncflow {

// Whether a plan of category planId for planSources (empty: the whole category) covers a
// sync of `source` (empty: the whole category) of category id.
bool planCovers(const QString &planId, const QStringList &planSources, const QString &id,
                const QString &source);
// Folders of `only` that are paused (paused: Controller::pausedFolders): asked by hand,
// they go on.
QStringList pausedAmong(const QStringList &only, const QStringList &paused);
// What happens to a plan that came.
enum class PlanStep {
    Execute,         // no question: started
    NotifyNothing,   // automatic, nothing to do: a notice
    StatusNothing,   // asked by hand, nothing to do: the status bar
    Show             // the plan window
};
PlanStep planStep(BackupSet::Mode mode, const Plan &plan, const Verdict &v);
// What happens to the plan of the sync a repair asks for (planStep): shown for a category
// «Лише за командою»; in the automatic modes only with warnings or a decision to make.
QString repairPlanText(BackupSet::Mode mode);
// Title of the plan window: the category, and its folders when only some are synced.
QString planTitle(const QString &setName, const Plan &plan);
// «Перевірити ...» of the verification question: folders (subfolders) empty - the category.
QString verifyWhat(const QString &setName, const QStringList &folders);
}

// Syncs and verifications asked by the user, and the plans that come for a decision: one plan
// window at a time, the others wait in turn. Dialogs and notices belong to the parent window.
class SyncFlow : public QObject
{
    Q_OBJECT

public:
    SyncFlow(Controller *c, QWidget *parent);

    // only: just these folders of the category.
    void copyNow(const QString &id, const QStringList &only = {});
    // Whether a sync of `source` (empty: the whole category) of category id is already asked
    // for: running, queued, or its plan is waiting for a decision.
    bool syncPending(const QString &id, const QString &source) const;
    // «Перевірити копію»: asks quick or full, then queues the verification.
    void verifyCopy(const QString &id, const QStringList &only = {});
    void onPlanReady(const QString &id, const Plan &plan, const Verdict &v);
    // After the window has updated its progress and details.
    void onRunFinished(const RunResult &r);
    void onRepaired(const QString &id, const Verifier::RepairResult &r);

signals:
    void message(const QString &text, int msec);   // for the status bar
    void notify(const QString &title, const QString &text, bool warning);
    void showRequested();                // a plan window opens while the window is hidden
    void reportReady(const QString &setId);   // ended with errors: the next notice opens it
    void changed();                      // the details of the category are out of date

private:
    void onVerifyFinished(const RunResult &r);

    Controller *m_c;
    QWidget *m_parent;
    // Plans that came while a plan window was open: shown one after another.
    struct PendingPlan {
        QString id;
        Plan plan;
        Verdict verdict;
    };
    QVector<PendingPlan> m_pendingPlans;
    bool m_previewOpen = false;
    PendingPlan m_shownPlan;   // the plan in the open plan window
};
