/*
 * LocalStorage - project folders backup to an external drive
 * File:    seteditor.cpp
 * Author:  Astor
 * Created: 04.12.2026   Version: 1.1   Modified: 04.12.2026
 */
#include "seteditor.h"
#include "controller.h"
#include "drivesdialog.h"
#include "folderpicker.h"
#include "format.h"
#include "scheduleedit.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QDragEnterEvent>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QTimeEdit>
#include <QToolButton>
#include <QVBoxLayout>

QString SetEditor::safeFolderName(QString name)
{
    return BackupSet::safeFolderName(name, QString("Копія"));
}

SetEditor::SetEditor(Controller *c, const BackupSet &s, bool isNew, QWidget *parent)
    : QDialog(parent), m_c(c), m_set(s)
{
    setWindowTitle(isNew ? "Нова категорія" : "Категорія «" + s.name + "»");
    setAcceptDrops(true);
    setMinimumWidth(560);
    m_targetEdited = !isNew;

    auto *form = new QFormLayout;
    form->setLabelAlignment(Qt::AlignLeft);
    form->setRowWrapPolicy(QFormLayout::DontWrapRows);

    m_name = new QLineEdit(s.name);
    m_name->setPlaceholderText("Напр., Проєкти");
    form->addRow("Назва:", m_name);

    m_sources = new QListWidget;
    m_sources->setMinimumHeight(90);
    for (const QString &src : s.sources)
        m_sources->addItem(QDir::toNativeSeparators(src));
    auto *addBtn = new QPushButton("Додати теки...");
    auto *delBtn = new QPushButton("Прибрати");
    auto *srcButtons = new QVBoxLayout;
    srcButtons->addWidget(addBtn);
    srcButtons->addWidget(delBtn);
    srcButtons->addStretch();
    auto *srcRow = new QHBoxLayout;
    srcRow->addWidget(m_sources, 1);
    srcRow->addLayout(srcButtons);
    auto *srcHint = new QLabel("Теки можуть бути на різних дисках; кожна копіюється в окрему "
                               "підтеку категорії. Їх можна перетягнути сюди з Провідника або "
                               "додати пізніше в головному вікні.");
    srcHint->setWordWrap(true);
    srcHint->setObjectName("hint");
    auto *srcBox = new QVBoxLayout;
    srcBox->addLayout(srcRow);
    srcBox->addWidget(srcHint);
    form->addRow("Теки з комп'ютера:", srcBox);

    m_drive = new QComboBox;
    auto *prepare = new QPushButton("Зробити диском для копій...");
    auto *driveRow = new QHBoxLayout;
    driveRow->addWidget(m_drive, 1);
    driveRow->addWidget(prepare);
    m_driveHint = new QLabel;
    m_driveHint->setObjectName("hint");
    m_driveHint->setWordWrap(true);
    auto *driveBox = new QVBoxLayout;
    driveBox->addLayout(driveRow);
    driveBox->addWidget(m_driveHint);
    form->addRow("Диск для копій:", driveBox);

    m_target = new QLineEdit(s.targetDir);
    form->addRow("Тека на диску:", m_target);

    m_schedule = new ScheduleEdit;
    m_schedule->setFrom(s);
    auto *whenHint = new QLabel("«Лише за командою» - синхронізація кнопкою: на диску завжди "
                                "остання версія проєкту. Для розкладу: якщо в цей час диск не "
                                "підключено, синхронізація почнеться, щойно його підключать. "
                                "Теці зі своїм розкладом створіть окрему категорію.");
    whenHint->setObjectName("hint");
    whenHint->setWordWrap(true);
    auto *whenBox = new QVBoxLayout;
    whenBox->addWidget(m_schedule);
    whenBox->addWidget(whenHint);
    form->addRow("Коли синхронізувати:", whenBox);

    m_excludes = new QPlainTextEdit(s.excludes.join('\n'));
    m_excludes->setPlaceholderText("Один шаблон у рядку, напр. build-*  або  *.tmp");
    m_excludes->setFixedHeight(90);
    auto *presets = new QToolButton;
    presets->setText("Додати шаблони");
    presets->setPopupMode(QToolButton::InstantPopup);
    auto *menu = new QMenu(presets);
    for (const auto &p : excludePresets()) {
        const QStringList pats = p.second;
        menu->addAction(p.first + "  (" + pats.join(", ") + ")", this, [this, pats]() {
            QStringList cur = m_excludes->toPlainText().split('\n', Qt::SkipEmptyParts);
            for (const QString &x : pats)
                if (!cur.contains(x))
                    cur << x;
            m_excludes->setPlainText(cur.join('\n'));
        });
    }
    presets->setMenu(menu);
    auto *exBox = new QVBoxLayout;
    exBox->addWidget(m_excludes);
    auto *exRow = new QHBoxLayout;
    exRow->addWidget(presets);
    auto *exHint = new QLabel("Шаблон без «/» - ім'я файла або теки, з «/» - шлях усередині теки.");
    exHint->setObjectName("hint");
    exHint->setWordWrap(true);
    exRow->addWidget(exHint, 1);
    exBox->addLayout(exRow);
    m_autoHint = new QLabel;
    m_autoHint->setObjectName("hint");
    m_autoHint->setWordWrap(true);
    m_autoHint->hide();
    exBox->addWidget(m_autoHint);
    form->addRow("Не копіювати:", exBox);

    m_deleted = new QComboBox;
    m_deleted->addItem("Прибирати з копії (на диску лише остання версія)");
    m_deleted->addItem("Переносити в «_Видалені» на диску (страховка)");
    m_deleted->setCurrentIndex(s.keepDeleted ? 1 : 0);
    form->addRow("Видалене в теці:", m_deleted);

    m_versions = new QComboBox;
    m_versions->setObjectName("keepVersions");
    m_versions->addItem("не зберігати", 0);
    for (int n : {1, 3, 5, 10})
        m_versions->addItem(QString::number(n), n);
    if (m_versions->findData(s.keepVersions) < 0)   // set outside this list: kept as it is
        m_versions->addItem(QString::number(s.keepVersions), s.keepVersions);
    m_versions->setCurrentIndex(m_versions->findData(s.keepVersions));
    auto *verRow = new QHBoxLayout;
    verRow->addWidget(new QLabel("Зберігати попередні версії змінених файлів:"));
    verRow->addWidget(m_versions);
    verRow->addStretch();
    auto *verHint = new QLabel("Стара копія зміненого файла переноситься в «_Версії» на диску; "
                               "кожна версія займає на диску стільки ж місця, скільки сам файл.");
    verHint->setObjectName("hint");
    verHint->setWordWrap(true);
    auto *verBox = new QVBoxLayout;
    verBox->addLayout(verRow);
    verBox->addWidget(verHint);
    form->addRow("Змінене в теці:", verBox);

    m_verify = new QCheckBox("Звіряти копію з оригіналом за контрольною сумою (повільніше)");
    m_verify->setChecked(s.verify);
    m_enabled = new QCheckBox("Категорію ввімкнено");
    m_enabled->setChecked(s.enabled);
    auto *optBox = new QVBoxLayout;
    optBox->addWidget(m_verify);
    optBox->addWidget(m_enabled);
    form->addRow("Параметри:", optBox);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    buttons->button(QDialogButtonBox::Ok)->setText(isNew ? "Створити" : "Зберегти");
    buttons->button(QDialogButtonBox::Ok)->setObjectName("primary");
    buttons->button(QDialogButtonBox::Cancel)->setText("Скасувати");

    auto *v = new QVBoxLayout(this);
    v->addLayout(form);
    v->addWidget(buttons);

    connect(buttons, &QDialogButtonBox::accepted, this, &SetEditor::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(addBtn, &QPushButton::clicked, this, [this]() {
        const QString start = m_sources->count() == 0
                                  ? QString()
                                  : QFileInfo(QDir::cleanPath(QDir::fromNativeSeparators(
                                        m_sources->item(m_sources->count() - 1)->text())))
                                        .absolutePath();
        for (const QString &d : pickFolders(this, "Теки для копіювання (Ctrl або Shift - кілька тек)",
                                            start))
            addSource(d);
    });
    connect(delBtn, &QPushButton::clicked, this, [this]() {
        qDeleteAll(m_sources->selectedItems());
    });
    connect(m_name, &QLineEdit::textEdited, this, [this](const QString &t) {
        if (!m_targetEdited)
            m_target->setText(safeFolderName(t));
    });
    connect(m_target, &QLineEdit::textEdited, this, [this]() { m_targetEdited = true; });
    connect(prepare, &QPushButton::clicked, this, [this]() {
        DrivesDialog dlg(m_c, this);
        dlg.exec();
        fillDrives();
    });
    connect(m_drive, &QComboBox::currentIndexChanged, this, &SetEditor::updateEnabled);

    fillDrives();
    updateEnabled();
}

void SetEditor::fillDrives()
{
    const QString keep = m_drive->currentData().toString().isEmpty() ? m_set.driveUuid
                                                                      : m_drive->currentData().toString();
    m_drive->clear();
    bool haveKeep = false;
    for (const DriveInfo &d : m_c->markedDrives()) {
        m_drive->addItem(QString("%1  (%2, вільно %3)")
                             .arg(d.label, QDir::toNativeSeparators(d.root.left(2)),
                                  fmt::size(d.bytesFree)),
                         d.uuid);
        haveKeep |= d.uuid == keep;
    }
    if (!keep.isEmpty() && !haveKeep)
        m_drive->addItem(QString("%1  (не підключено)").arg(m_set.driveLabel), keep);
    const int i = m_drive->findData(keep);
    m_drive->setCurrentIndex(i >= 0 ? i : 0);
    updateEnabled();
}

void SetEditor::updateEnabled()
{
    if (m_drive->count() == 0)
        m_driveHint->setText("Немає диска для копій. Підключіть зовнішній диск і натисніть "
                             "«Зробити диском для копій»: на ньому з'явиться мітка, за якою "
                             "програма впізнає диск навіть зі зміненою літерою.");
    else
        m_driveHint->setText(QString());
    m_driveHint->setVisible(!m_driveHint->text().isEmpty());
}

void SetEditor::addSource(const QString &path)
{
    const QString native = QDir::toNativeSeparators(QDir::cleanPath(path));
    for (int i = 0; i < m_sources->count(); ++i)
        if (m_sources->item(i)->text().compare(native, Qt::CaseInsensitive) == 0)
            return;
    m_sources->addItem(native);
    QStringList cur = m_excludes->toPlainText().split('\n', Qt::SkipEmptyParts);
    const QStringList found = detectPresets(path);
    if (!found.isEmpty()) {
        for (const auto &p : excludePresets())
            if (found.contains(p.first))
                for (const QString &x : p.second)
                    if (!cur.contains(x))
                        cur << x;
        m_excludes->setPlainText(cur.join('\n'));
        m_autoHint->setText("Винятки підібрано за вмістом теки: " + found.join(", ") + ".");
        m_autoHint->show();
    }
    if (m_name->text().isEmpty()) {
        m_name->setText(QFileInfo(QDir::cleanPath(path)).fileName());
        if (!m_targetEdited)
            m_target->setText(safeFolderName(m_name->text()));
    }
}

QStringList SetEditor::detectPresets(const QString &dir)
{
    const QDir d(dir);
    auto has = [&](const QStringList &patterns) {
        return !d.entryList(patterns, QDir::Files | QDir::Hidden).isEmpty();
    };
    QStringList out;
    if (has({"*.pro", "CMakeLists.txt", "*.qbs"}))
        out << "Проєкт Qt/C++";
    if (has({"*.py", "requirements.txt", "pyproject.toml"}) || d.exists("__pycache__"))
        out << "Python";
    if (has({"package.json"}))
        out << "Node та веб";
    if (!out.isEmpty())
        out << "Тимчасові файли";
    return out;
}

void SetEditor::dragEnterEvent(QDragEnterEvent *e)
{
    if (e->mimeData()->hasUrls())
        e->acceptProposedAction();
}

void SetEditor::dropEvent(QDropEvent *e)
{
    for (const QUrl &u : e->mimeData()->urls())
        if (u.isLocalFile() && QFileInfo(u.toLocalFile()).isDir())
            addSource(u.toLocalFile());
}

void SetEditor::accept()
{
    BackupSet s = m_set;
    s.name = m_name->text().trimmed();
    s.sources.clear();
    for (int i = 0; i < m_sources->count(); ++i)
        s.sources << QDir::fromNativeSeparators(m_sources->item(i)->text());
    s.driveUuid = m_drive->currentData().toString();
    for (const DriveInfo &d : m_c->markedDrives())
        if (d.uuid == s.driveUuid)
            s.driveLabel = d.label;
    s.targetDir = safeFolderName(m_target->text().isEmpty() ? s.name : m_target->text());
    m_schedule->applyTo(s);
    s.keepDeleted = m_deleted->currentIndex() == 1;
    s.keepVersions = m_versions->currentData().toInt();
    s.excludes = m_excludes->toPlainText().split('\n', Qt::SkipEmptyParts);
    for (QString &x : s.excludes)
        x = x.trimmed();
    s.excludes.removeAll(QString());
    s.verify = m_verify->isChecked();
    s.enabled = m_enabled->isChecked();

    QString problem;
    if (s.name.isEmpty())
        problem = "Вкажіть назву категорії.";
    else if (s.driveUuid.isEmpty())
        problem = "Оберіть диск для копій (або підготуйте новий).";
    for (int i = 0; problem.isEmpty() && i < s.sources.size(); ++i)
        for (int j = 0; j < s.sources.size(); ++j) {
            auto slash = [](const QString &p) {
                const QString c = QDir::cleanPath(p);
                return c.endsWith('/') ? c : c + '/';
            };
            const QString a = slash(s.sources[i]);
            const QString b = slash(s.sources[j]);
            if (i != j && b.startsWith(a, Qt::CaseInsensitive) && a.size() < b.size()) {
                problem = QString("Тека %1 лежить усередині %2 і вже копіюється в її складі. "
                                  "Приберіть одну з них.")
                              .arg(QDir::toNativeSeparators(s.sources[j]),
                                   QDir::toNativeSeparators(s.sources[i]));
                break;
            }
        }
    if (problem.isEmpty()) {
        // Folders already in the category may be missing now (unplugged drive): they are
        // skipped during sync. Only newly added ones must exist.
        for (const QString &src : s.sources)
            if (!m_set.sources.contains(src) && !QFileInfo(src).isDir()) {
                problem = "Теку не знайдено: " + QDir::toNativeSeparators(src);
                break;
            }
    }
    if (problem.isEmpty()) {
        for (const DriveInfo &d : m_c->markedDrives())
            if (d.uuid == s.driveUuid) {
                const QString dest = QDir::cleanPath(QDir(d.root).filePath(s.targetDir)) + '/';
                for (const QString &src : s.sources)
                    if (dest.startsWith(QDir::cleanPath(src) + '/', Qt::CaseInsensitive))
                        problem = "Тека на диску для копій лежить усередині теки, яку "
                                  "копіюємо. Оберіть інший диск або теку.";
            }
    }
    if (!problem.isEmpty()) {
        QMessageBox::warning(this, windowTitle(), problem);
        return;
    }
    m_set = s;
    QDialog::accept();
}
