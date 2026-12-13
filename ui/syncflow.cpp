/*
 * LocalStorage - project folders backup to an external drive
 * File:    syncflow.cpp
 * Author:  Astor
 * Created: 13.12.2026   Version: 1.0   Modified: 13.12.2026
 */
#include "syncflow.h"
#include "format.h"
#include "historydialog.h"
#include "previewdialog.h"
#include "verifier.h"

#include <QDir>
#include <QMessageBox>
#include <QPushButton>
#include <QTimer>
#include <QWidget>

// ---------------------------------------------------------------------------------------
// Rules
// ---------------------------------------------------------------------------------------

namespace syncflow {

bool planCovers(const QString &planId, const QStringList &planSources, const QString &id,
                const QString &source)
{
    return planId == id
           && (planSources.isEmpty() || (!source.isEmpty() && planSources.contains(source)));
}

QStringList pausedAmong(const QStringList &only, const QStringList &paused)
{
    QStringList out;
    for (const QString &src : only)
        if (paused.contains(src))
            out << src;
    return out;
}

PlanStep planStep(BackupSet::Mode mode, const Plan &plan, const Verdict &v)
{
    if (mode != BackupSet::Manual && v.ok && !v.needConfirm && v.reasons.isEmpty()
        && plan.valid())
        return plan.hasWork() ? PlanStep::Execute : PlanStep::NotifyNothing;
    // Nothing to copy or remove and nothing to warn about: no plan to look at. A folder taken
    // over into an existing subfolder (files already the same) is just recorded.
    if (plan.valid() && plan.isEmpty() && v.ok && !v.needConfirm && v.reasons.isEmpty())
        return plan.hasWork() ? PlanStep::Execute : PlanStep::StatusNothing;
    return PlanStep::Show;
}

QString repairPlanText(BackupSet::Mode mode)
{
    return mode == BackupSet::Manual
               ? QString("її план буде показано перед копіюванням")
               : QString("вона піде сама, план буде показано, лише якщо в ньому є "
                         "попередження чи потрібне ваше рішення");
}

QString planTitle(const QString &setName, const Plan &plan)
{
    return plan.onlyFolders.isEmpty() ? setName : setName + " / " + plan.onlyFolders.join(", ");
}

QString verifyWhat(const QString &setName, const QStringList &folders)
{
    QString what = QString("копію категорії «%1»").arg(setName);
    if (folders.size() == 1)
        what = QString("копію теки «%1» категорії «%2»").arg(folders.first(), setName);
    else if (folders.size() > 1)
        what = QString("копію тек «%1» категорії «%2»").arg(folders.join("», «"), setName);
    return what;
}

} // namespace syncflow

// ---------------------------------------------------------------------------------------
// SyncFlow
// ---------------------------------------------------------------------------------------

using namespace syncflow;

SyncFlow::SyncFlow(Controller *c, QWidget *parent) : QObject(parent), m_c(c), m_parent(parent)
{
}

void SyncFlow::copyNow(const QString &id, const QStringList &only)
{
    const BackupSet *s = m_c->set(id);
    if (!s)
        return;
    if (!m_c->driveFor(*s).isValid()) {
        emit notify(s->name, "Підключіть диск «" + s->driveLabel + "».", true);
        return;
    }
    // Started by hand, a paused category or folder goes on: its held work is asked again
    // (planned anew); what that asked is not asked a second time, without a word.
    bool resumed = false;
    if (m_c->isPaused(id)) {
        m_c->resume(id);
        resumed = true;
    }
    const QStringList pausedHere = pausedAmong(only, m_c->pausedFolders(id));
    if (!pausedHere.isEmpty()) {
        m_c->resumeFolders(id, pausedHere);
        resumed = true;
    }
    if (resumed) {
        bool all = true;
        for (const QString &src : only.isEmpty() ? QStringList{QString()} : only)
            all &= syncPending(id, src);
        if (all)
            return;
    }
    // A folder already being synced (or waiting for it) is not asked for a second time.
    QStringList todo, already, moving;
    const QStringList labels = s->sourceLabels();
    for (const QString &src : only)
        (m_c->moving(id, labels.value(s->sources.indexOf(src))) ? moving
         : syncPending(id, src)                                ? already
                                                                : todo)
            << src;
    if (!moving.isEmpty()) {
        QStringList names;
        for (const QString &src : std::as_const(moving))
            names << labels.value(s->sources.indexOf(src));
        emit message(QString("«%1»: %2 чекає на перенесення в іншу категорію і "
                             "синхронізується вже там")
                         .arg(s->name, names.join(", ")),
                     10000);
    }
    if (!already.isEmpty()) {
        QStringList names;
        for (const QString &src : std::as_const(already))
            names << labels.value(s->sources.indexOf(src));
        emit message(QString("«%1»: уже синхронізується або чекає в черзі - %2")
                         .arg(s->name, names.join(", ")),
                     10000);
    }
    if (!only.isEmpty() && todo.isEmpty())
        return;
    if (only.isEmpty() && syncPending(id, {})) {
        emit message("«" + s->name + "»: уже синхронізується або чекає в черзі", 10000);
        return;
    }
    m_c->requestManual(id, todo);
}

bool SyncFlow::syncPending(const QString &id, const QString &source) const
{
    if (m_c->isPending(id, source))
        return true;
    auto inPlan = [&](const PendingPlan &p) {
        return planCovers(p.id, p.plan.onlySources, id, source);
    };
    if (m_previewOpen && inPlan(m_shownPlan))
        return true;
    for (const PendingPlan &p : m_pendingPlans)
        if (inPlan(p))
            return true;
    return false;
}

void SyncFlow::onPlanReady(const QString &id, const Plan &plan, const Verdict &v)
{
    if (m_previewOpen) {
        m_pendingPlans.append({id, plan, v});
        return;
    }
    const BackupSet *s = m_c->set(id);
    if (!s)
        return;
    if (!plan.pausedFolders.isEmpty())
        emit message(QString("«%1»: %2 на паузі пропущено (%3)")
                         .arg(s->name,
                              fmt::plural(plan.pausedFolders.size(), "теку", "теки", "тек"),
                              plan.pausedFolders.join(", ")),
                     15000);
    const PlanStep step = planStep(s->mode, plan, v);
    const QString title = planTitle(s->name, plan);
    switch (step) {
    case PlanStep::Execute:
        m_c->startExecute(id, plan);
        return;
    case PlanStep::NotifyNothing:
        emit notify(s->name, "Змін немає, копія актуальна.", false);
        return;
    case PlanStep::StatusNothing:
        emit message("«" + title + "»: змін немає, копія актуальна", 8000);
        return;
    case PlanStep::Show:
        break;
    }
    if (m_parent->isHidden())
        emit showRequested();
    PreviewDialog dlg(title, plan, v, m_c->driveFor(*s), s->keepDeleted, m_parent);
    m_previewOpen = true;
    m_shownPlan = {id, plan, v};
    const bool go = dlg.exec() == QDialog::Accepted;
    m_previewOpen = false;
    m_shownPlan = {};
    if (go)
        m_c->startExecute(id, plan);
    if (!m_pendingPlans.isEmpty()) {
        const PendingPlan next = m_pendingPlans.takeFirst();
        QTimer::singleShot(0, this, [this, next]() { onPlanReady(next.id, next.plan, next.verdict); });
    }
}

void SyncFlow::onRunFinished(const RunResult &r)
{
    if (r.verification()) {
        onVerifyFinished(r);
        return;
    }
    if (!r.automatic && m_parent->isVisible()) {
        if (r.status == RunResult::Ok)
            emit message(QString("«%1»: скопійовано %2 (%3) за %4")
                             .arg(r.setName, fmt::files(r.copied), fmt::size(r.bytes),
                                  fmt::duration(r.started.msecsTo(r.finished)))
                             + (r.versionsSaved > 0
                                    ? QString(". Збережено попередніх версій: %1.")
                                          .arg(r.versionsSaved)
                                    : QString()),
                         15000);
        else if (r.status == RunResult::Nothing && !r.adopted.isEmpty())
            emit message(QString("«%1»: файли на диску вже однакові, синхронізація йде в наявну "
                                 "підтеку: %2")
                             .arg(r.setName, r.adopted.join(", ")),
                         15000);
        else if (r.status == RunResult::Nothing)
            emit message("«" + r.setName + "»: змін немає", 8000);
    }
    if (!r.errors.isEmpty()) {
        emit reportReady(r.setId);
        if (m_parent->isVisible())
            emit message(QString("«%1»: помилок - %2. Звіт: права кнопка миші на теці з червоним "
                                 "значком або «Журнал запусків».")
                             .arg(r.setName)
                             .arg(r.errors.size()),
                         30000);
    }
}

void SyncFlow::verifyCopy(const QString &id, const QStringList &only)
{
    const BackupSet *s = m_c->set(id);
    if (!s)
        return;
    const DriveInfo d = m_c->driveFor(*s);
    if (!d.isValid()) {
        QMessageBox::information(m_parent, s->name, "Підключіть диск «" + s->driveLabel + "».");
        return;
    }
    QStringList folders;
    const QStringList labels = s->sourceLabels();
    for (const QString &src : only)
        if (s->sources.contains(src))
            folders << labels.value(s->sources.indexOf(src));
    if (!only.isEmpty() && folders.isEmpty())
        return;
    int files = 0;
    const qint64 bytes = Verifier::bytesInCopy(d.root, s->id, folders, &files);
    const QString what = verifyWhat(s->name, folders);
    const QString name = s->name;   // s may be gone after the question (categories change)
    QMessageBox box(QMessageBox::Question, "Перевірити копію",
                    QString("Перевірити %1 на диску «%2»?").arg(what, d.label),
                    QMessageBox::NoButton, m_parent);
    box.setInformativeText(
        QString("<b>Швидка</b> - чи є на диску кожен файл копії і чи збігаються його розмір і "
                "час зміни зі списком файлів копії; вміст файлів не читається.<br><br>"
                "<b>Повна</b> - ще й читає кожен файл копії й порівнює його контрольну суму з "
                "записаною в списку файлів копії; прочитати треба %1 (%2).<br><br>"
                "Під час перевірки файли копії не змінюються; повна перевірка дописує "
                "контрольні суми до списку файлів копії. Синхронізація, яку ви запустите для "
                "цієї категорії, зупинить перевірку.")
            .arg(fmt::files(files), fmt::size(bytes)));
    auto *quick = box.addButton("Швидка перевірка", QMessageBox::AcceptRole);
    auto *full = box.addButton("Повна перевірка", QMessageBox::AcceptRole);
    box.addButton("Скасувати", QMessageBox::RejectRole);
    box.setDefaultButton(quick);
    box.exec();
    if (box.clickedButton() != quick && box.clickedButton() != full)
        return;
    QString err;
    if (m_c->isPaused(id))
        m_c->resume(id);   // asked by hand: the category goes on
    if (!m_c->requestVerify(id, box.clickedButton() == full, only, &err)) {
        QMessageBox::information(m_parent, "Перевірити копію", err);
        return;
    }
    if (m_c->activeSetId() != id || m_c->state(id).phase != SetState::Verifying)
        emit message(QString("«%1»: перевірку копії поставлено в чергу - вона "
                             "почнеться після поточної роботи з диском")
                         .arg(name),
                     10000);
    emit changed();
}

void SyncFlow::onVerifyFinished(const RunResult &r)
{
    const QStringList problems = Verifier::problemFiles(r);
    if (r.status == RunResult::Failed)
        return;   // told by the controller
    if (r.status == RunResult::Cancelled) {
        emit message(QString("«%1»: %2").arg(r.setName, r.message), 15000);
        return;
    }
    if (problems.isEmpty() && r.errors.isEmpty()) {
        if (m_parent->isVisible())
            emit message(QString("«%1»: %2").arg(r.setName, r.message), 30000);
        else
            emit notify("Перевірка копії «" + r.setName + "»", r.message, false);
        return;
    }
    emit reportReady(r.setId);
    if (!m_parent->isVisible() || problems.isEmpty()) {
        emit notify("Перевірка копії «" + r.setName + "»", r.message, true);
        return;
    }
    // Shown after the controller has gone on with its queue; it does not wait for an answer.
    auto *box = new QMessageBox(QMessageBox::Warning, "Перевірка копії «" + r.setName + "»",
                                r.message, QMessageBox::NoButton, m_parent);
    box->setAttribute(Qt::WA_DeleteOnClose);
    box->setInformativeText(
        "«Виправити» прибере ці файли зі списку файлів копії й запустить звичайну "
        "синхронізацію їхніх тек: їх буде скопійовано з комп'ютера заново, пошкоджені копії "
        "замінено. Файли, яких на комп'ютері вже немає, лишаться як є - копія може бути "
        "єдиною.");
    QStringList lines;
    for (const auto &e : r.errors)
        if (lines.size() < 200)
            lines << QDir::toNativeSeparators(e.first) + " - " + e.second;
    box->setDetailedText(lines.join('\n'));
    auto *fix = box->addButton("Виправити", QMessageBox::AcceptRole);
    auto *report = box->addButton("Звіт...", QMessageBox::ActionRole);
    box->addButton("Закрити", QMessageBox::RejectRole);
    box->setDefaultButton(fix);
    connect(box, &QMessageBox::buttonClicked, this, [this, r, fix, report](QAbstractButton *b) {
        if (b == fix) {
            QString err;
            if (!m_c->repair(r, &err))
                QMessageBox::warning(m_parent, "Виправити копію", err);
        } else if (b == report) {
            HistoryDialog(m_c, r.setId, m_parent).exec();
        }
    });
    box->open();
}

void SyncFlow::onRepaired(const QString &id, const Verifier::RepairResult &r)
{
    const BackupSet *s = m_c->set(id);
    const QString title = "Виправити копію" + (s ? " «" + s->name + "»" : QString());
    if (!r.error.isEmpty()) {
        QMessageBox::warning(m_parent, title, r.error);
        return;
    }
    QString text;
    const int n = r.removed + r.marked;
    if (n > 0)
        text = QString("%1 буде скопійовано заново: синхронізацію %2 поставлено в чергу, %3.")
                   .arg(fmt::files(n), r.sources.size() == 1 ? "теки" : "тек",
                        repairPlanText(s ? s->mode : BackupSet::Manual));
    else
        text = "Нічого не змінено.";
    QStringList kept;
    for (const auto &k : r.kept)
        kept << QDir::toNativeSeparators(k.first) + " - " + k.second;
    if (kept.isEmpty()) {
        emit message(title + ": " + text, 15000);
        return;
    }
    auto *box = new QMessageBox(QMessageBox::Information, title,
                                text + QString("\n\nЛишено як є: %1.").arg(fmt::files(kept.size())),
                                QMessageBox::Ok, m_parent);
    box->setAttribute(Qt::WA_DeleteOnClose);
    box->setInformativeText("Цих файлів уже немає на комп'ютері (або їхня тека не синхронізується "
                            "звідси), тож пошкоджена копія може бути єдиною - її не прибрано з "
                            "списку файлів копії. Перелік - у подробицях.");
    box->setDetailedText(kept.join('\n'));
    box->open();
}
