/*
 * LocalStorage - project folders backup to an external drive
 * File:    drivesdialog.cpp
 * Author:  Astor
 * Created: 04.12.2026   Version: 1.1   Modified: 04.12.2026
 */
#include "drivesdialog.h"
#include "controller.h"
#include "format.h"

#include <QDialogButtonBox>
#include <QDir>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QTableWidget>
#include <QVBoxLayout>

DrivesDialog::DrivesDialog(Controller *c, QWidget *parent) : QDialog(parent), m_c(c)
{
    setWindowTitle("Диски");
    resize(720, 380);
    m_table = new QTableWidget(0, 6);
    m_table->setHorizontalHeaderLabels({"Диск", "Мітка тому", "Файлова система", "Вільно",
                                        "Тип", "Диск для копій"});
    m_table->verticalHeader()->hide();
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setSelectionMode(QAbstractItemView::SingleSelection);
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);

    auto *hint = new QLabel("Щоб програма впізнавала диск для копій незалежно від літери, на "
                            "ньому створюється прихована службова тека «.localstorage» з "
                            "міткою. Інші файли на диску не змінюються.");
    hint->setObjectName("hint");
    hint->setWordWrap(true);

    m_mark = new QPushButton("Зробити диском для копій...");
    m_mark->setObjectName("primary");
    m_eject = new QPushButton("Безпечно вийняти диск");
    m_import = new QPushButton("Категорії з цього диска...");
    m_optimize = new QPushButton("Оптимізація диска...");
    m_optimize->setToolTip("Оптимізація диска засобами Windows: дефрагментація жорсткого диска "
                           "або TRIM для SSD");
    auto *refresh = new QPushButton("Оновити");
    auto *bb = new QDialogButtonBox;
    bb->addButton(m_mark, QDialogButtonBox::ActionRole);
    bb->addButton(m_eject, QDialogButtonBox::ActionRole);
    bb->addButton(m_import, QDialogButtonBox::ActionRole);
    bb->addButton(m_optimize, QDialogButtonBox::ActionRole);
    bb->addButton(refresh, QDialogButtonBox::ActionRole);
    bb->addButton("Закрити", QDialogButtonBox::RejectRole);

    auto *lay = new QVBoxLayout(this);
    lay->addWidget(m_table, 1);
    lay->addWidget(hint);
    lay->addWidget(bb);

    connect(bb, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(refresh, &QPushButton::clicked, this, [this]() { m_c->refreshDrives(); });
    connect(m_c, &Controller::drivesChanged, this, &DrivesDialog::fill);
    connect(m_table, &QTableWidget::currentCellChanged, this, &DrivesDialog::updateButtons);
    connect(m_optimize, &QPushButton::clicked, this, [this]() {
        const int r = currentRow();
        const auto vols = m_c->volumes();
        if (r >= 0 && r < vols.size())
            optimize(m_c, vols[r], this);
        updateButtons();
    });
    connect(m_mark, &QPushButton::clicked, this, [this]() {
        const int r = currentRow();
        const auto vols = m_c->volumes();
        if (r < 0 || r >= vols.size())
            return;
        const DriveInfo d = vols[r];
        if (!d.marked() && !d.removable) {
            if (QMessageBox::question(this, windowTitle(),
                                      "Це внутрішній (незнімний) диск. Копія на тому самому "
                                      "комп'ютері не захистить від його поломки чи крадіжки. "
                                      "Усе одно використовувати?")
                != QMessageBox::Yes)
                return;
        }
        bool ok = false;
        const QString def = d.label.isEmpty() ? (d.volumeName.isEmpty() ? "Резервний диск"
                                                                         : d.volumeName)
                                              : d.label;
        const QString label = QInputDialog::getText(this, windowTitle(),
                                                    "Назва диска для копій (наприклад, "
                                                    "«Синій USB» або «Backup 1 ТБ»):",
                                                    QLineEdit::Normal, def, &ok).trimmed();
        if (!ok || label.isEmpty())
            return;
        QString err;
        if (!m_c->markDrive(d.root, label, &err))
            QMessageBox::warning(this, windowTitle(), err);
    });
    connect(m_eject, &QPushButton::clicked, this, [this]() {
        const int r = currentRow();
        const auto vols = m_c->volumes();
        if (r < 0 || r >= vols.size())
            return;
        QString err;
        if (m_c->eject(vols[r].uuid, &err))
            QMessageBox::information(this, "Безпечно вийняти диск",
                                     "Диск «" + vols[r].label + "» можна від'єднати."
                                     + (err.isEmpty() ? QString() : "\n" + err));
        else
            QMessageBox::warning(this, "Безпечно вийняти диск", err);
    });
    connect(m_import, &QPushButton::clicked, this, [this]() {
        const int r = currentRow();
        const auto vols = m_c->volumes();
        if (r < 0 || r >= vols.size())
            return;
        const DriveInfo d = vols[r];
        // This computer's categories first: they come back as they were.
        const auto own = m_c->ownSetsOnDrive(d);
        if (!own.isEmpty()) {
            QStringList names;
            for (const auto &s : own)
                names << "  - " + s.name;
            if (QMessageBox::question(
                    this, windowTitle(),
                    "На диску є категорії цього комп'ютера, яких немає в налаштуваннях:\n"
                        + names.join('\n')
                        + "\n\nВідновити їх? Теки, розклад і винятки буде відновлено такими, "
                          "якими їх записано на диску; копії на диску не змінюються.")
                == QMessageBox::Yes)
                m_c->restoreSets(own, d);
        }
        const auto sets = m_c->foreignSets(d);
        if (sets.isEmpty()) {
            updateButtons();
            return;
        }
        QStringList names;
        for (const auto &s : sets)
            names << "  - " + s.name;
        if (QMessageBox::question(this, windowTitle(),
                                  "На диску є категорії інших комп'ютерів:\n"
                                      + names.join('\n')
                                      + "\n\nДодати їх? Кожна з'явиться тут порожньою і "
                                        "писатиме в ту саму теку на диску. Додайте в неї теки "
                                        "цього комп'ютера: вони стануть поруч, а теки інших "
                                        "комп'ютерів у копії залишаться недоторкані.")
            == QMessageBox::Yes)
            m_c->importSets(sets);
        updateButtons();
    });
    fill();
}

void DrivesDialog::updateButtons()
{
    {   // what can be done with the selected drive
        const int r = currentRow();
        const auto vols = m_c->volumes();
        const bool valid = r >= 0 && r < vols.size();
        m_mark->setEnabled(valid);
        m_mark->setText(valid && vols[r].marked() ? "Перейменувати..." : "Зробити диском для копій...");
        m_eject->setEnabled(valid && vols[r].marked());
        m_import->setEnabled(valid && vols[r].marked()
                             && (!m_c->ownSetsOnDrive(vols[r]).isEmpty()
                                 || !m_c->foreignSets(vols[r]).isEmpty()));
        m_optimize->setEnabled(valid && vols[r].marked() && !m_c->optimizing(vols[r].uuid));
        m_optimize->setText(valid && m_c->optimizing(vols[r].uuid) ? "Оптимізується..."
                                                                    : "Оптимізація диска...");
    }
}

void DrivesDialog::optimize(Controller *c, const DriveInfo &d, QWidget *parent)
{
    const QString title = "Оптимізація диска «" + d.label + "»";
    if (c->optimizing(d.uuid)) {
        QMessageBox::information(parent, title, "Диск уже оптимізується - див. вікно оптимізації.");
        return;
    }
    QMessageBox box(QMessageBox::Question, title,
                    QString("Оптимізувати диск «%1» (%2, %3)?")
                        .arg(d.label, QDir::toNativeSeparators(d.root).left(2), d.fsType),
                    QMessageBox::NoButton, parent);
    box.setInformativeText(
        "Запуститься стандартна оптимізація Windows (defrag /O): жорсткий диск буде "
        "дефрагментовано, для SSD виконається TRIM. Файли не змінюються, лише їхнє "
        "розташування на диску.\n\n"
        "• Windows попросить права адміністратора.\n"
        "• Хід роботи видно в окремому вікні; наприкінці воно чекає натискання клавіші.\n"
        "• На великому жорсткому диску це може тривати години. Не від'єднуйте диск.\n"
        "• Поки диск оптимізується, синхронізації на нього чекають у черзі і продовжаться "
        "самі після завершення.");
    auto *go = box.addButton("Оптимізувати", QMessageBox::AcceptRole);
    box.addButton("Скасувати", QMessageBox::RejectRole);
    box.setDefaultButton(go);
    box.exec();
    if (box.clickedButton() != go)
        return;
    QString err;
    if (!c->optimizeDrive(d.uuid, &err))
        QMessageBox::warning(parent, title, err);
}

int DrivesDialog::currentRow() const
{
    return m_table->currentRow();
}

void DrivesDialog::fill()
{
    const auto vols = m_c->volumes();
    const int keep = qMax(0, m_table->currentRow());
    m_table->setRowCount(vols.size());
    for (int i = 0; i < vols.size(); ++i) {
        const DriveInfo &d = vols[i];
        const QStringList cells = {
            QDir::toNativeSeparators(d.root), d.volumeName, d.fsType,
            QString("%1 з %2").arg(fmt::size(d.bytesFree), fmt::size(d.bytesTotal)),
            d.removable ? "знімний" : "внутрішній", d.marked() ? "«" + d.label + "»" : "-"};
        for (int c = 0; c < cells.size(); ++c)
            m_table->setItem(i, c, new QTableWidgetItem(cells[c]));
    }
    m_table->resizeColumnsToContents();
    m_table->horizontalHeader()->setStretchLastSection(true);
    if (!vols.isEmpty())
        m_table->selectRow(qMin(keep, int(vols.size()) - 1));
    updateButtons();
}
