/*
 * LocalStorage - project folders backup to an external drive
 * File:    previewdialog.cpp
 * Author:  Astor
 * Created: 04.12.2026   Version: 1.1   Modified: 04.12.2026
 */
#include "previewdialog.h"
#include "format.h"

#include <QDialogButtonBox>
#include <QDir>
#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QTabWidget>
#include <QTreeWidget>
#include <QVBoxLayout>

static constexpr int kShowMax = 5000;

static QTreeWidget *itemList(const QVector<PlanItem> &items)
{
    auto *t = new QTreeWidget;
    t->setHeaderLabels({"Файл", "Розмір"});
    t->setRootIsDecorated(false);
    t->setUniformRowHeights(true);
    QList<QTreeWidgetItem *> rows;
    for (int i = 0; i < items.size() && i < kShowMax; ++i) {
        auto *w = new QTreeWidgetItem({QDir::toNativeSeparators(items[i].rel),
                                       fmt::size(items[i].size)});
        w->setTextAlignment(1, Qt::AlignRight | Qt::AlignVCenter);
        rows << w;
    }
    if (items.size() > kShowMax)
        rows << new QTreeWidgetItem({QString("... і ще %1").arg(fmt::files(items.size() - kShowMax))});
    t->addTopLevelItems(rows);
    t->header()->setStretchLastSection(false);
    t->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    t->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    t->headerItem()->setTextAlignment(1, Qt::AlignRight | Qt::AlignVCenter);
    return t;
}

PreviewDialog::PreviewDialog(const QString &setName, const Plan &plan, const Verdict &v,
                             const DriveInfo &drive, bool keepDeleted, QWidget *parent)
    : QDialog(parent)
{
    setWindowTitle("План синхронізації «" + setName + "»");
    resize(720, 520);
    auto *lay = new QVBoxLayout(this);

    if (!plan.valid()) {
        auto *box = new QFrame;
        box->setObjectName("errorBox");
        auto *bl = new QVBoxLayout(box);
        auto *l = new QLabel(plan.error);
        l->setWordWrap(true);
        bl->addWidget(l);
        lay->addWidget(box);
        lay->addStretch();
        auto *bb = new QDialogButtonBox(QDialogButtonBox::Close);
        bb->button(QDialogButtonBox::Close)->setText("Закрити");
        connect(bb, &QDialogButtonBox::rejected, this, &QDialog::reject);
        lay->addWidget(bb);
        return;
    }

    QStringList dirs;
    if (!plan.makeDirs.isEmpty())
        dirs << QString("порожніх тек створити: <b>%1</b>").arg(plan.makeDirs.size());
    if (!plan.removeDirs.isEmpty())
        dirs << QString("порожніх тек, яких на комп'ютері вже немає, прибрати: <b>%1</b>")
                    .arg(plan.removeDirs.size());
    QString summary;
    if (plan.isEmpty() && !dirs.isEmpty()) {
        summary = "Файли на диску вже однакові. Буде синхронізовано " + dirs.join(", ") + ".";
    } else if (plan.isEmpty() && plan.adopting > 0) {
        summary = QString("<b>Файли на диску вже однакові.</b> Буде записано, що %1 тепер "
                          "синхронізуються в наявні підтеки.")
                      .arg(fmt::plural(plan.adopting, "тека", "теки", "тек"));
    } else if (plan.isEmpty()) {
        summary = "<b>Змін немає</b> - на диску остання версія.";
    } else {
        QStringList parts;
        if (!plan.copyNew.isEmpty())
            parts << QString("нових: <b>%1</b> (%2)").arg(fmt::files(plan.copyNew.size()),
                                                          fmt::size(plan.bytesNew));
        if (!plan.copyChanged.isEmpty())
            parts << QString("змінених: <b>%1</b> (%2)").arg(fmt::files(plan.copyChanged.size()),
                                                             fmt::size(plan.bytesChanged))
                         + (plan.keepVersions > 0
                                ? QString(" - їхні старі копії буде збережено в «%1»")
                                      .arg(versionsFolderName())
                                : QString());
        if (!plan.remove.isEmpty())
            parts << QString(keepDeleted ? "видалених у теці: <b>%1</b> - буде перенесено в «_Видалені»"
                                         : "видалених у теці: <b>%1</b> - буде прибрано з копії")
                         .arg(fmt::files(plan.remove.size()));
        summary = "Буде синхронізовано " + (parts + dirs).join(", ") + ".";
    }
    summary += QString("<br>Без змін: %1. На диску «%2» вільно %3")
                   .arg(fmt::files(plan.unchanged.size()), drive.label, fmt::size(drive.bytesFree));
    if (plan.bytesToCopy() > 0)
        summary += QString(", після копіювання лишиться близько %1")
                       .arg(fmt::size(qMax<qint64>(0, drive.bytesFree - plan.bytesToCopy())));
    summary += ".";
    auto *sum = new QLabel(summary);
    sum->setWordWrap(true);
    sum->setTextFormat(Qt::RichText);
    lay->addWidget(sum);

    if (!v.reasons.isEmpty()) {
        auto *box = new QFrame;
        box->setObjectName(v.ok ? "warningBox" : "errorBox");
        auto *bl = new QVBoxLayout(box);
        for (const QString &r : v.reasons) {
            auto *l = new QLabel(r);
            l->setWordWrap(true);
            bl->addWidget(l);
        }
        lay->addWidget(box);
    }

    auto *tabs = new QTabWidget;
    if (!plan.copyNew.isEmpty())
        tabs->addTab(itemList(plan.copyNew), QString("Нові (%1)").arg(plan.copyNew.size()));
    if (!plan.copyChanged.isEmpty())
        tabs->addTab(itemList(plan.copyChanged), QString("Змінені (%1)").arg(plan.copyChanged.size()));
    if (!plan.remove.isEmpty()) {
        QVector<PlanItem> rem;
        for (const QString &r : plan.remove)
            rem << PlanItem{r, {}, 0, 0};
        auto *t = itemList(rem);
        t->hideColumn(1);
        tabs->addTab(t, QString(keepDeleted ? "У «_Видалені» (%1)" : "Прибрати з копії (%1)")
                            .arg(plan.remove.size()));
    }
    if (!plan.tooLarge.isEmpty())
        tabs->addTab(itemList(plan.tooLarge), QString("Пропущено (%1)").arg(plan.tooLarge.size()));
    if (!plan.scanErrors.isEmpty()) {
        auto *t = new QTreeWidget;
        t->setHeaderHidden(true);
        t->setRootIsDecorated(false);
        for (const QString &e : plan.scanErrors)
            t->addTopLevelItem(new QTreeWidgetItem({e}));
        tabs->addTab(t, QString("Помилки читання (%1)").arg(plan.scanErrors.size()));
    }
    if (tabs->count())
        lay->addWidget(tabs, 1);
    else {
        delete tabs;
        lay->addStretch();
    }

    auto *bb = new QDialogButtonBox;
    auto *go = bb->addButton(v.needConfirm ? "Синхронізувати попри попередження" : "Синхронізувати",
                             QDialogButtonBox::AcceptRole);
    go->setObjectName("primary");
    go->setEnabled(v.ok && plan.hasWork());
    bb->addButton("Скасувати", QDialogButtonBox::RejectRole);
    connect(bb, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, this, &QDialog::reject);
    lay->addWidget(bb);
    if (!v.needConfirm && go->isEnabled())
        go->setDefault(true);
}
