/*
 * LocalStorage - project folders backup to an external drive
 * File:    historydialog.cpp
 * Author:  Astor
 * Created: 04.12.2026   Version: 1.2   Modified: 12.12.2026
 */
#include "historydialog.h"
#include "controller.h"
#include "format.h"
#include "history.h"
#include "platform.h"
#include "syncflow.h"
#include "theme.h"
#include "verifier.h"

#include <QApplication>
#include <QClipboard>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QSplitter>
#include <QTableWidget>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace {
enum Role { PcRole = Qt::UserRole, DriveRole };

// The result as listed: a verification finds problems, a sync has errors.
QString resultText(const RunResult &r)
{
    QString t = r.verification() && r.status == RunResult::Partial
                    ? QString("Знайдено проблеми")
                    : History::statusText(r.status);
    if (!r.errors.isEmpty())
        t += QString(r.verification() ? " (проблем: %1)" : " (помилок: %1)").arg(r.errors.size());
    return t;
}
}

HistoryDialog::HistoryDialog(Controller *c, const QString &setId, QWidget *parent)
    : QDialog(parent), m_c(c)
{
    // One category («Ще» → «Журнал категорії...»): its name in the title.
    const BackupSet *only = setId.isEmpty() ? nullptr : c->set(setId);
    setWindowTitle(only ? QString("Журнал запусків «%1»").arg(only->name)
                        : QString("Журнал запусків"));
    resize(920, 620);
    for (const RunResult &r : History::read(1000))
        if (setId.isEmpty() || r.setId == setId)
            m_runs << r;

    m_table = new QTableWidget(m_runs.size(), 7);
    m_table->setHorizontalHeaderLabels(
        {"Час", "Категорія", "Запуск", "Результат", "Файлів", "Обсяг", "Тривалість"});
    m_table->verticalHeader()->hide();
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setSelectionMode(QAbstractItemView::SingleSelection);
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    for (int i = 0; i < m_runs.size(); ++i) {
        const RunResult &r = m_runs[i];
        // Damage found in the copy is shown as an error, errors of a sync as a warning.
        const bool bad = r.status == RunResult::Failed
                         || (r.verification() && r.status == RunResult::Partial);
        const QColor col = r.status == RunResult::Ok || r.status == RunResult::Nothing ? theme::ok
                           : bad                                                       ? theme::error
                                                                                        : theme::warn;
        auto *status = new QTableWidgetItem(resultText(r));
        status->setForeground(col);
        // A verification: the files it looked at and their size.
        const QStringList cells = {
            r.started.toString("dd.MM.yyyy HH:mm"), r.setName, History::runText(r),
            QString(), QString::number(r.verification() ? r.checked : r.copied),
            fmt::size(r.bytes), fmt::duration(r.started.msecsTo(r.finished))};
        for (int c2 = 0; c2 < cells.size(); ++c2)
            m_table->setItem(i, c2, c2 == 3 ? status : new QTableWidgetItem(cells[c2]));
    }
    m_table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    m_table->resizeColumnsToContents();
    m_table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);

    m_summary = new QLabel("Оберіть запуск, щоб побачити подробиці.");
    m_summary->setWordWrap(true);
    m_summary->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_errors = new QTreeWidget;
    m_errors->setColumnCount(2);
    m_errors->setHeaderLabels({"Файл або тека", "Що сталося"});
    m_errors->setRootIsDecorated(false);
    m_errors->setUniformRowHeights(true);
    m_errors->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_errors->setContextMenuPolicy(Qt::CustomContextMenu);
    m_errors->header()->setStretchLastSection(true);
    m_errors->setColumnWidth(0, 480);
    m_hint = new QLabel("Права кнопка миші на рядку: показати файл у Провіднику - на комп'ютері "
                        "або його копію на диску. Подвійне клацання - на комп'ютері.");
    m_hint->setObjectName("hint");
    m_hint->setWordWrap(true);
    m_repair = new QPushButton("Виправити");
    m_repair->setToolTip("Скопіювати пошкоджені й відсутні файли заново: їх буде прибрано з "
                         "списку файлів копії, а потім запущено звичайну синхронізацію їхніх тек");
    m_repair->hide();

    auto *report = new QWidget;
    auto *rv = new QVBoxLayout(report);
    rv->setContentsMargins(0, 6, 0, 0);
    auto *top = new QHBoxLayout;
    top->addWidget(m_summary, 1);
    top->addWidget(m_repair, 0, Qt::AlignTop);
    rv->addLayout(top);
    rv->addWidget(m_errors, 1);
    rv->addWidget(m_hint);

    auto *split = new QSplitter(Qt::Vertical);
    split->addWidget(m_table);
    split->addWidget(report);
    split->setStretchFactor(0, 2);
    split->setStretchFactor(1, 3);

    auto *lay = new QVBoxLayout(this);
    if (m_runs.isEmpty()) {
        auto *l = new QLabel("Журнал порожній: ще не було жодної синхронізації чи перевірки копії.");
        l->setObjectName("hint");
        lay->addWidget(l);
    }
    lay->addWidget(split, 1);
    auto *bb = new QDialogButtonBox(QDialogButtonBox::Close);
    bb->button(QDialogButtonBox::Close)->setText("Закрити");
    connect(bb, &QDialogButtonBox::rejected, this, &QDialog::reject);
    lay->addWidget(bb);

    connect(m_table, &QTableWidget::currentCellChanged, this,
            [this](int row) { showRun(row); });
    connect(m_repair, &QPushButton::clicked, this, [this]() {
        if (m_row < 0 || m_row >= m_runs.size())
            return;
        QString err;
        if (!m_c->repair(m_runs[m_row], &err)) {
            QMessageBox::warning(this, "Виправити копію", err);
            return;
        }
        m_repair->setEnabled(false);
        const BackupSet *s = m_c->set(m_runs[m_row].setId);
        m_hint->setText("Файли прибирають зі списку файлів копії, далі почнеться синхронізація "
                        "їхніх тек - "
                        + syncflow::repairPlanText(s ? s->mode : BackupSet::Manual) + ".");
        m_hint->show();
    });
    connect(m_errors, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem *it) {
        // A verification found the file on the drive: its copy is shown first.
        const bool verify = m_row >= 0 && m_row < m_runs.size() && m_runs[m_row].verification();
        const bool drive = !it->data(0, DriveRole).toString().isEmpty();
        showInExplorer(it, (verify && drive) || it->data(0, PcRole).toString().isEmpty());
    });
    connect(m_errors, &QTreeWidget::customContextMenuRequested, this, [this](const QPoint &pos) {
        QTreeWidgetItem *it = m_errors->itemAt(pos);
        if (!it)
            return;
        const QString pc = it->data(0, PcRole).toString();
        const QString drive = it->data(0, DriveRole).toString();
        QMenu menu;
        QAction *onPc = menu.addAction("Показати у Провіднику на комп'ютері", this,
                                       [this, it]() { showInExplorer(it, false); });
        onPc->setEnabled(!pc.isEmpty());
        menu.setDefaultAction(onPc);
        menu.addAction("Показати копію на диску у Провіднику", this,
                       [this, it]() { showInExplorer(it, true); })
            ->setEnabled(!drive.isEmpty());
        menu.addSeparator();
        const QString path = pc.isEmpty() ? drive : pc;
        menu.addAction("Копіювати шлях", this, [path]() {
                QApplication::clipboard()->setText(path);
            })->setEnabled(!path.isEmpty());
        menu.addAction("Копіювати всі помилки", this, [this]() {
            QStringList lines;
            for (int i = 0; i < m_errors->topLevelItemCount(); ++i) {
                const QTreeWidgetItem *e = m_errors->topLevelItem(i);
                lines << e->text(0) + "\t" + e->text(1);
            }
            QApplication::clipboard()->setText(lines.join('\n'));
        });
        menu.exec(m_errors->viewport()->mapToGlobal(pos));
    });
    if (!m_runs.isEmpty())
        m_table->selectRow(0);
    else
        showRun(-1);
}

void HistoryDialog::showRun(int row)
{
    m_errors->clear();
    m_row = row;
    m_repair->hide();
    if (row < 0 || row >= m_runs.size()) {
        m_errors->hide();
        m_hint->hide();
        return;
    }
    const RunResult &r = m_runs[row];
    const bool verify = r.verification();
    QStringList t;
    t << QString("<b>%1</b> - %2").arg(r.setName.toHtmlEscaped(), resultText(r));
    t << QString("Початок: %1, завершення: %2").arg(r.started.toString("dd.MM.yyyy HH:mm:ss"),
                                                   r.finished.toString("HH:mm:ss"));
    t << History::summary(r).toHtmlEscaped();
    if (!r.message.isEmpty())
        t << r.message.toHtmlEscaped();
    if (r.errors.isEmpty())
        t << "<span style='color:" + theme::ok.name() + "'>"
                 + (verify ? "Проблем не знайдено." : "Помилок немає.") + "</span>";
    else
        t << QString("<span style='color:%1'>%2 (%3):</span>")
                 .arg(theme::error.name(), verify ? "Проблеми" : "Помилки")
                 .arg(r.errors.size());
    // Only the latest verification of a category is repaired: an older report may be stale.
    if (verify && !Verifier::problemFiles(r).isEmpty() && m_c->set(r.setId)) {
        const bool latest = History::latestVerification(m_runs, r.setId) == row;
        m_repair->setVisible(true);
        m_repair->setEnabled(latest);
        if (!latest)
            t << "<span style='color:" + theme::muted.name()
                     + "'>Виправити можна лише за звітом останньої перевірки цієї "
                       "категорії.</span>";
    }
    m_summary->setText(t.join("<br>"));

    auto addRow = [this, &r, verify](const QPair<QString, QString> &e, bool note) {
        const ErrorPlace place = m_c->locate(r.setId, e);
        auto *it = new QTreeWidgetItem(m_errors);
        // A verification is about the copy: its path on the drive comes first.
        const QString first = verify ? place.drive : place.pc;
        const QString second = verify ? place.pc : place.drive;
        QString shown = !first.isEmpty()    ? first
                        : !second.isEmpty() ? second
                                            : QDir::toNativeSeparators(e.first);
        if (shown.isEmpty())
            shown = "-";
        it->setText(0, shown);
        it->setText(1, e.second);
        it->setData(0, PcRole, place.pc);
        it->setData(0, DriveRole, place.drive);
        QStringList tip;
        if (!place.pc.isEmpty())
            tip << "На комп'ютері: " + place.pc;
        if (!place.drive.isEmpty())
            tip << "На диску: " + place.drive;
        tip << e.second;
        it->setToolTip(0, tip.join('\n'));
        it->setToolTip(1, e.second);
        if (note) {
            it->setForeground(0, theme::muted);
            it->setForeground(1, theme::muted);
        } else if (!verify && !place.pc.isEmpty() && !QFileInfo::exists(place.pc)) {
            it->setForeground(0, theme::muted);
        }
    };
    for (const auto &e : r.errors)
        addRow(e, false);
    for (const auto &e : r.notes)
        addRow(e, true);
    const bool rows = !r.errors.isEmpty() || !r.notes.isEmpty();
    m_errors->setVisible(rows);
    m_hint->setVisible(rows);
    m_hint->setText(verify ? "Права кнопка миші на рядку: показати файл у Провіднику - копію на "
                             "диску або оригінал на комп'ютері. Подвійне клацання - копію на "
                             "диску. Сірим - примітки, не проблеми."
                           : "Права кнопка миші на рядку: показати файл у Провіднику - на "
                             "комп'ютері або його копію на диску. Подвійне клацання - на "
                             "комп'ютері.");
}

void HistoryDialog::showInExplorer(QTreeWidgetItem *item, bool onDrive)
{
    if (!item)
        return;
    const QString path = item->data(0, onDrive ? DriveRole : PcRole).toString();
    if (path.isEmpty())
        return;
    if (!platform::showInExplorer(path))
        m_hint->setText(QString("<span style='color:%1'>%2 вже немає - відкрито найближчу "
                                "теку вище.</span>")
                            .arg(theme::warn.name(), path.toHtmlEscaped()));
}
