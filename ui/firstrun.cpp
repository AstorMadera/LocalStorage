/*
 * LocalStorage - project folders backup to an external drive
 * File:    firstrun.cpp
 * Author:  Astor
 * Created: 13.12.2026   Version: 1.0   Modified: 13.12.2026
 */
#include "firstrun.h"
#include "controller.h"
#include "engine.h"
#include "folderactions.h"
#include "folderpicker.h"
#include "format.h"
#include "platform.h"
#include "seteditor.h"

#include <QAbstractButton>
#include <QCheckBox>
#include <QDir>
#include <QDragEnterEvent>
#include <QFileInfo>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMimeData>
#include <QPushButton>
#include <QRadioButton>
#include <QShortcut>
#include <QTreeWidget>
#include <QVBoxLayout>

// ---------------------------------------------------------------------------------------
// Page logic
// ---------------------------------------------------------------------------------------

namespace firstrun {

static QString withSlash(const QString &p)
{
    return p.endsWith('/') ? p : p + '/';
}

static QString clean(const QString &p)
{
    return QDir::cleanPath(QDir::fromNativeSeparators(p.trimmed()));
}

static QString letter(const DriveInfo &d)
{
    return QDir::toNativeSeparators(d.root).left(2);
}

QString systemRoot()
{
    QString r = qEnvironmentVariable("SystemDrive", "C:");
    return withSlash(QDir::fromNativeSeparators(r));
}

bool sameRoot(const QString &a, const QString &b)
{
    if (a.isEmpty() || b.isEmpty())
        return false;
    return withSlash(clean(a)).compare(withSlash(clean(b)), Qt::CaseInsensitive) == 0;
}

QVector<DriveInfo> offered(const QVector<DriveInfo> &all, const QString &systemRoot)
{
    QVector<DriveInfo> marked, removable, internal;
    for (const DriveInfo &d : all) {
        if (!d.isValid() || sameRoot(d.root, systemRoot))
            continue;
        (d.marked() ? marked : d.removable ? removable : internal) << d;
    }
    return marked + removable + internal;
}

int preferred(const QVector<DriveInfo> &drives)
{
    for (int i = 0; i < drives.size(); ++i)
        if (drives[i].marked())
            return i;
    for (int i = 0; i < drives.size(); ++i)
        if (drives[i].removable)
            return i;
    return -1;
}

QString defaultLabel(const DriveInfo &d)
{
    if (!d.label.isEmpty())
        return d.label;
    return d.volumeName.isEmpty() ? QString("Резервний диск") : d.volumeName;
}

bool isFat(const DriveInfo &d)
{
    const QString fs = d.fsType.toUpper();
    return fs == "FAT32" || fs == "FAT";
}

QString defaultName(const QStringList &sources)
{
    if (sources.isEmpty())
        return "Документи";
    const QString c = clean(sources.first());
    const QString base = QFileInfo(c).fileName();
    if (!base.isEmpty())
        return base;
    // A whole drive ("D:/").
    return c.size() >= 2 && c[1] == ':' ? QString("Диск %1").arg(c[0].toUpper()) : "Документи";
}

// The rules of the main window (folderactions::folderProblem), in the wording of the wizard.
QString folderProblem(const QStringList &sources, const QString &cleanPath, const DriveInfo &d,
                      const QString &targetDir)
{
    QStringList cleaned;
    for (const QString &src : sources)
        cleaned << clean(src);
    BackupSet s;
    s.targetDir = targetDir;
    return folderactions::folderProblem(cleaned, cleanPath, d,
                                        d.isValid() ? Engine::destRoot(s, d) : QString(),
                                        folderactions::Folders::Wizard);
}

QString foldersProblem(const QString &name, const QStringList &sources, const DriveInfo &d)
{
    if (name.trimmed().isEmpty())
        return "Вкажіть назву категорії.";
    if (sources.isEmpty())
        return "Додайте хоча б одну теку.";
    const QString target = SetEditor::safeFolderName(name);
    for (int i = 0; i < sources.size(); ++i) {
        // Each folder against the ones before it, so a pair is reported once.
        const QStringList others = sources.mid(0, i);
        const QString why = folderProblem(others, clean(sources[i]), d, target);
        if (!why.isEmpty())
            return QDir::toNativeSeparators(clean(sources[i])) + " - " + why + ".";
    }
    return {};
}

QStringList addFolders(QStringList *sources, const QStringList &folders, const DriveInfo &d,
                       const QString &targetDir, QStringList *problems)
{
    QStringList added;
    for (const QString &f : folders) {
        const QString c = clean(f);
        if (c.isEmpty())
            continue;
        QString why;
        if (!QFileInfo(c).isDir())
            why = "теку не знайдено";
        else
            why = folderProblem(*sources, c, d, targetDir);
        if (!why.isEmpty()) {
            if (problems)
                *problems << QDir::toNativeSeparators(c) + " - " + why;
            continue;
        }
        *sources << c;
        added << c;
    }
    return added;
}

QStringList detectedPresets(const QStringList &sources)
{
    QStringList found;
    for (const QString &src : sources)
        for (const QString &p : SetEditor::detectPresets(src))
            if (!found.contains(p))
                found << p;
    // In the order of excludePresets().
    QStringList out;
    for (const auto &p : excludePresets())
        if (found.contains(p.first))
            out << p.first;
    return out;
}

QStringList autoExcludes(const QStringList &presets)
{
    QStringList out;
    for (const auto &p : excludePresets())
        if (presets.contains(p.first))
            for (const QString &x : p.second)
                if (!out.contains(x))
                    out << x;
    return out;
}

FirstRunChoice makeChoice(const DriveInfo &d, const QString &label, const QString &name,
                          const QStringList &sources, BackupSet::Mode mode, bool keepDeleted,
                          bool syncNow)
{
    FirstRunChoice c;
    c.drive = d;
    c.needsMark = d.isValid() && !d.marked();
    c.label = d.marked() ? d.label : label.trimmed();
    c.syncNow = syncNow;
    BackupSet &s = c.set;
    s.name = name.trimmed();
    s.targetDir = SetEditor::safeFolderName(s.name);
    for (const QString &src : sources)
        s.sources << clean(src);
    s.driveUuid = d.uuid;
    s.driveLabel = c.label;
    s.mode = mode == BackupSet::Manual ? BackupSet::Manual : BackupSet::OnConnect;
    s.keepDeleted = keepDeleted;
    s.excludes = autoExcludes(detectedPresets(s.sources));
    return c;
}

QString problem(const FirstRunChoice &c)
{
    if (!c.drive.isValid())
        return "Оберіть диск для копій.";
    if (c.needsMark && c.label.isEmpty())
        return "Вкажіть назву диска.";
    if (!c.needsMark && c.set.driveUuid.isEmpty())
        return "Оберіть диск для копій.";
    return foldersProblem(c.set.name, c.set.sources, c.drive);
}

bool sameDrive(const DriveInfo &a, const DriveInfo &b)
{
    if (!a.isValid() || !b.isValid() || !sameRoot(a.root, b.root) || a.uuid != b.uuid)
        return false;
    return a.marked()
           || (a.volumeName == b.volumeName
               && a.fsType.compare(b.fsType, Qt::CaseInsensitive) == 0
               && a.bytesTotal == b.bytesTotal);
}

bool sameChoice(const FirstRunChoice &a, const FirstRunChoice &b)
{
    const BackupSet &s = a.set, &t = b.set;
    return sameDrive(a.drive, b.drive) && a.needsMark == b.needsMark && a.label == b.label
           && a.syncNow == b.syncNow && s.name == t.name && s.targetDir == t.targetDir
           && s.sources == t.sources && s.driveUuid == t.driveUuid
           && s.driveLabel == t.driveLabel && s.mode == t.mode
           && s.keepDeleted == t.keepDeleted && s.excludes == t.excludes;
}

QStringList summary(const FirstRunChoice &c)
{
    const BackupSet &s = c.set;
    const DriveInfo &d = c.drive;
    QStringList out;
    out << QString("Диск для копій: «%1» (%2, %3, вільно %4 з %5)")
               .arg(c.label, letter(d), d.fsType, fmt::size(d.bytesFree), fmt::size(d.bytesTotal));
    out << (c.needsMark ? QString("    Стане диском для копій: на ньому з'явиться прихована "
                                  "службова тека .localstorage; інші файли не змінюються.")
                        : QString("    Уже диск для копій."));
    out << QString("Категорія: «%1», тека на диску %2")
               .arg(s.name, QDir::toNativeSeparators(Engine::destRoot(s, d)));
    out << QString("Теки з цього комп'ютера (%1):").arg(s.sources.size());
    for (const QString &src : s.sources)
        out << "    " + QDir::toNativeSeparators(src);
    if (!s.excludes.isEmpty())
        out << "Не копіювати: " + s.excludes.join(", ");
    out << "Коли: " + s.modeText();
    out << (s.keepDeleted ? QString("Видалене на комп'ютері переноситься в «_Видалені» на диску.")
                          : QString("Видалене на комп'ютері прибирається і з копії."));
    out << (c.syncNow ? QString("Після «Готово» почнеться перша синхронізація.")
                      : QString("Синхронізувати можна буде кнопкою «Синхронізувати» в "
                                "головному вікні."));
    return out;
}

bool apply(Controller *c, const FirstRunChoice &choice, QString *setId, QString *error)
{
    QString err;
    const QString why = problem(choice);
    if (!why.isEmpty()) {
        if (error)
            *error = why;
        return false;
    }
    BackupSet s = choice.set;
    if (choice.needsMark) {
        if (!c->markDrive(choice.drive.root, choice.label, &err)) {
            if (error)
                *error = err.isEmpty() ? QString("Не вдалося зробити диск диском для копій.") : err;
            return false;
        }
        // markDrive refreshed the volumes: the drive has its uuid now.
        for (const DriveInfo &d : c->volumes())
            if (sameRoot(d.root, choice.drive.root) && d.marked()) {
                s.driveUuid = d.uuid;
                s.driveLabel = d.label;
            }
        if (s.driveUuid.isEmpty()) {
            if (error)
                *error = "Диск став диском для копій, але програма його не бачить. Перевірте, чи диск "
                         "підключено, і натисніть «Готово» ще раз.";
            return false;
        }
    }
    const QString id = c->addSet(s);
    if (setId)
        *setId = id;
    return true;
}

} // namespace firstrun

// ---------------------------------------------------------------------------------------
// Pages
// ---------------------------------------------------------------------------------------

// A muted hint (style sheet QLabel#hint); `role` names it for the tests (property "role").
static QLabel *hint(const QString &text = {}, const char *role = nullptr)
{
    auto *l = new QLabel(text);
    l->setObjectName("hint");
    if (role)
        l->setProperty("role", QString::fromLatin1(role));
    l->setWordWrap(true);
    l->setTextInteractionFlags(Qt::NoTextInteraction);
    return l;
}

// A warning in a framed box (style sheet QFrame#warningBox).
static QFrame *warningBox(QLabel *text, QWidget *extra = nullptr)
{
    auto *box = new QFrame;
    box->setObjectName("warningBox");
    auto *v = new QVBoxLayout(box);
    v->setContentsMargins(10, 8, 10, 8);
    text->setWordWrap(true);
    v->addWidget(text);
    if (extra)
        v->addWidget(extra);
    return box;
}

class FrWelcomePage : public QWizardPage
{
public:
    FrWelcomePage()
    {
        setTitle("Ласкаво просимо до LocalStorage");
        auto *text = new QLabel(
            "LocalStorage копіює вибрані теки з цього комп'ютера на зовнішній диск. Копіювання "
            "йде лише в один бік - з комп'ютера на диск, тож на диску завжди свіжа копія ваших "
            "файлів, а самі файли на комп'ютері програма не змінює.<br><br>"
            "Налаштування займе три кроки:"
            "<ol><li>оберіть диск для копій;</li>"
            "<li>додайте теки, які треба берегти;</li>"
            "<li>виберіть, коли копіювати.</li></ol>"
            "Доки ви не натиснете «Готово», нічого не змінюється. Усе обране можна пізніше "
            "змінити в головному вікні.");
        text->setObjectName("welcomeText");
        text->setWordWrap(true);
        text->setTextFormat(Qt::RichText);
        auto *v = new QVBoxLayout(this);
        v->addWidget(text);
        v->addStretch();
    }
};

class FrDrivePage : public QWizardPage
{
public:
    explicit FrDrivePage(FirstRunWizard *w) : m_w(w)
    {
        setTitle("Диск для копій");
        setSubTitle("Підключіть зовнішній диск (USB-диск або флешку) і виберіть його в списку.");

        m_list = new QTreeWidget;
        m_list->setObjectName("drives");
        m_list->setColumnCount(6);
        m_list->setHeaderLabels({"Диск", "Мітка тому", "Файлова система", "Вільно", "Тип",
                                 "Диск для копій"});
        m_list->setRootIsDecorated(false);
        m_list->setItemsExpandable(false);
        m_list->setUniformRowHeights(true);
        m_list->setAllColumnsShowFocus(true);
        m_list->setSelectionMode(QAbstractItemView::SingleSelection);
        m_list->setMinimumHeight(110);

        auto *refresh = new QPushButton("&Оновити список");
        refresh->setObjectName("refresh");
        m_empty = hint({}, "emptyHint");
        m_system = hint({}, "systemNote");

        auto *listRow = new QHBoxLayout;
        listRow->addWidget(m_list, 1);
        auto *btns = new QVBoxLayout;
        btns->addWidget(refresh);
        btns->addStretch();
        listRow->addLayout(btns);

        m_label = new QLineEdit;
        m_label->setObjectName("driveLabel");
        m_label->setPlaceholderText("Напр., Синій USB або Backup 1 ТБ");
        m_labelCaption = new QLabel("На&зва диска:");
        m_labelCaption->setBuddy(m_label);
        auto *labelRow = new QHBoxLayout;
        labelRow->addWidget(m_labelCaption);
        labelRow->addWidget(m_label, 1);
        m_nameBox = new QWidget;
        auto *nb = new QVBoxLayout(m_nameBox);
        nb->setContentsMargins(0, 0, 0, 0);
        nb->addLayout(labelRow);
        nb->addWidget(hint("За цією назвою програма показуватиме диск, навіть якщо зміниться "
                           "його літера."));

        m_markNote = hint({}, "markNote");

        m_internalOk = new QCheckBox("&Так, використовувати цей диск");
        m_internalOk->setObjectName("internalOk");
        m_internalText = new QLabel(
            "Це внутрішній (незнімний) диск. Копія на тому самому комп'ютері не захистить від "
            "його поломки чи крадіжки. Деякі зовнішні USB-диски Windows теж показує як "
            "внутрішні - тоді все гаразд.");
        m_internalText->setObjectName("internalWarning");
        m_internalBox = warningBox(m_internalText, m_internalOk);

        m_fat = new QLabel;
        m_fat->setObjectName("fatWarning");
        m_fatBox = warningBox(m_fat);

        auto *v = new QVBoxLayout(this);
        v->addLayout(listRow, 1);
        v->addWidget(m_empty);
        v->addWidget(m_system);
        v->addWidget(m_nameBox);
        v->addWidget(m_markNote);
        v->addWidget(m_internalBox);
        v->addWidget(m_fatBox);

        connect(refresh, &QPushButton::clicked, this, [this]() {
            if (m_w->m_refresh)
                m_w->m_refresh();
            fill();
        });
        connect(m_list, &QTreeWidget::currentItemChanged, this, [this]() { selectionChanged(); });
        connect(m_label, &QLineEdit::textEdited, this, [this]() {
            m_labelEdited = true;
            emit completeChanged();
        });
        connect(m_internalOk, &QCheckBox::toggled, this, [this]() { emit completeChanged(); });
    }

    // Fills the list again, keeping the selected drive.
    void fill()
    {
        const QString keep = m_root;
        const QVector<DriveInfo> all = m_w->m_volumes ? m_w->m_volumes() : QVector<DriveInfo>();
        m_drives = firstrun::offered(all, m_w->m_systemRoot);
        bool systemHidden = false;
        for (const DriveInfo &d : all)
            systemHidden |= firstrun::sameRoot(d.root, m_w->m_systemRoot);

        const QSignalBlocker block(m_list);
        m_list->clear();
        int select = -1;
        bool swapped = false;
        for (int i = 0; i < m_drives.size(); ++i) {
            const DriveInfo &d = m_drives[i];
            auto *it = new QTreeWidgetItem(
                QStringList{firstrun::letter(d), d.volumeName, d.fsType,
                            QString("%1 з %2").arg(fmt::size(d.bytesFree), fmt::size(d.bytesTotal)),
                            d.removable ? "знімний" : "внутрішній",
                            d.marked() ? "так, «" + d.label + "»" : "ні"});
            m_list->addTopLevelItem(it);
            if (!keep.isEmpty() && firstrun::sameRoot(d.root, keep)) {
                // The letter alone is not the drive: another stick may have taken it.
                if (isChosen(d))
                    select = i;
                else
                    swapped = true;
            }
        }
        if (swapped) {
            // Nothing chosen for the old drive carries over to the new one.
            m_notice = QString("На місці вибраного диска %1 тепер інший диск. Виберіть диск для "
                               "копій ще раз.")
                           .arg(QDir::toNativeSeparators(keep).left(2));
            forget();
        }
        if (select < 0 && m_root.isEmpty() && !m_noPreselect)   // nothing chosen yet: preselect
            select = firstrun::preferred(m_drives);
        for (int c = 0; c < m_list->columnCount(); ++c)
            m_list->resizeColumnToContents(c);
        // The view makes the first row current by itself when it has the focus.
        m_list->setCurrentItem(select >= 0 ? m_list->topLevelItem(select) : nullptr);
        showHint(select < 0 && !m_root.isEmpty() ? keep : QString());
        m_system->setText(systemHidden ? QString("Системний диск %1 (на ньому Windows) не "
                                                 "показано: копія на ньому не вбереже файли, "
                                                 "якщо з комп'ютером щось станеться.")
                                             .arg(QDir::toNativeSeparators(m_w->m_systemRoot).left(2))
                                       : QString());
        m_system->setVisible(systemHidden);
        selectionChanged();
    }

    DriveInfo selected() const
    {
        const int i = m_list->currentItem() ? m_list->indexOfTopLevelItem(m_list->currentItem()) : -1;
        return i >= 0 && i < m_drives.size() ? m_drives[i] : DriveInfo();
    }
    QString label() const { return m_label->text().trimmed(); }

    void initializePage() override
    {
        if (!m_filled) {
            m_filled = true;
            fill();
        }
    }
    void cleanupPage() override {}   // Back keeps what was entered

    // A message above the list until the user picks a drive.
    void warn(const QString &text)
    {
        m_notice = text;
        fill();
    }

    bool isComplete() const override
    {
        const DriveInfo d = selected();
        if (!d.isValid())
            return false;
        if (!d.marked() && label().isEmpty())
            return false;
        if (!d.marked() && !d.removable && !m_internalOk->isChecked())
            return false;
        return true;
    }

private:
    // No removable or marked drive: only internal ones (or none) are listed.
    bool preferredMissing() const { return firstrun::preferred(m_drives) < 0; }

    // The note above the list. goneRoot: the chosen drive that is not connected now.
    void showHint(const QString &goneRoot)
    {
        const bool gone = !goneRoot.isEmpty();
        m_empty->setVisible(m_drives.isEmpty() || preferredMissing() || gone
                            || !m_notice.isEmpty());
        m_empty->setText(
            !m_notice.isEmpty() ? m_notice
            : gone ? QString("Вибраний диск %1 від'єднано. Підключіть його знову або виберіть "
                             "інший.")
                         .arg(QDir::toNativeSeparators(goneRoot).left(2))
            : m_drives.isEmpty()
                ? QString("Не знайдено жодного диска, який можна використати. Підключіть "
                          "зовнішній диск і зачекайте кілька секунд або натисніть «Оновити "
                          "список».")
                : QString("Зовнішнього диска не видно. Якщо ви ще не підключили його - "
                          "підключіть, і він з'явиться в списку."));
    }

    // d is the drive chosen before: the same letter, volume and serial number.
    bool isChosen(const DriveInfo &d) const
    {
        return firstrun::sameDrive(d, m_chosen) && platform::volumeSerial(d.root) == m_serial;
    }

    // Drops the choice, the typed name and the confirmation for an internal drive.
    void forget()
    {
        m_root.clear();
        m_chosen = DriveInfo();
        m_serial = 0;
        m_label->clear();
        m_labelEdited = false;
        m_internalOk->setChecked(false);
        m_noPreselect = true;   // the user picks again
    }

    void selectionChanged()
    {
        const DriveInfo d = selected();
        // Another drive picked: its own confirmation and default name. A drive unplugged for
        // a moment keeps them (m_root stays and it is selected again when it is back).
        if (d.isValid() && !(firstrun::sameRoot(d.root, m_root) && isChosen(d))) {
            m_internalOk->setChecked(false);
            if (!m_labelEdited || m_label->text().trimmed().isEmpty()) {
                m_label->setText(firstrun::defaultLabel(d));
                m_labelEdited = false;
            }
            m_root = d.root;
            m_chosen = d;
            m_serial = platform::volumeSerial(d.root);
            m_noPreselect = false;
            m_notice.clear();
            showHint({});
        }
        m_nameBox->setVisible(d.isValid() && !d.marked());
        m_markNote->setVisible(d.isValid());
        m_markNote->setText(
            d.marked() ? QString("Диск «%1» уже є диском для копій.").arg(d.label)
                       : QString("Після «Готово» на диску буде створено приховану службову теку "
                                 ".localstorage, за якою програма впізнає диск. Інші файли на "
                                 "диску не змінюються."));
        m_internalBox->setVisible(d.isValid() && !d.marked() && !d.removable);
        m_fatBox->setVisible(d.isValid() && firstrun::isFat(d));
        m_fat->setText(QString("Файлова система %1: файли, більші за 4 ГБ, на цей диск не "
                               "вмістяться. З exFAT і NTFS такого обмеження немає.")
                           .arg(d.fsType));
        emit completeChanged();
    }

    FirstRunWizard *m_w;
    QTreeWidget *m_list;
    QLabel *m_empty, *m_system, *m_labelCaption, *m_markNote, *m_internalText, *m_fat;
    QLineEdit *m_label;
    QWidget *m_nameBox;
    QCheckBox *m_internalOk;
    QFrame *m_internalBox, *m_fatBox;
    QVector<DriveInfo> m_drives;
    QString m_root;             // root of the selected drive
    DriveInfo m_chosen;         // the drive as it was when selected
    quint32 m_serial = 0;       // its volume serial number (0: unknown)
    QString m_notice;           // why the choice was dropped; shown until a drive is picked
    bool m_noPreselect = false; // the choice was dropped: nothing is preselected
    bool m_labelEdited = false;
    bool m_filled = false;
};

class FrFoldersPage : public QWizardPage
{
public:
    explicit FrFoldersPage(FirstRunWizard *w) : m_w(w)
    {
        setTitle("Що копіювати");
        setSubTitle("Додайте теки, які треба берегти. Кожна тека копіюється на диск в окрему "
                    "підтеку.");
        setAcceptDrops(true);

        m_name = new QLineEdit(firstrun::defaultName({}));
        m_name->setObjectName("categoryName");
        auto *nameCaption = new QLabel("Назва &категорії:");
        nameCaption->setBuddy(m_name);
        auto *nameRow = new QHBoxLayout;
        nameRow->addWidget(nameCaption);
        nameRow->addWidget(m_name, 1);

        m_list = new QListWidget;
        m_list->setObjectName("folders");
        m_list->setSelectionMode(QAbstractItemView::ExtendedSelection);
        m_list->setMinimumHeight(100);
        auto *listCaption = new QLabel("&Теки з цього комп'ютера:");
        listCaption->setBuddy(m_list);
        auto *add = new QPushButton("Д&одати теки...");
        add->setObjectName("addFolders");
        m_remove = new QPushButton("&Прибрати");
        m_remove->setObjectName("removeFolders");
        auto *btns = new QVBoxLayout;
        btns->addWidget(add);
        btns->addWidget(m_remove);
        btns->addStretch();
        auto *listRow = new QHBoxLayout;
        listRow->addWidget(m_list, 1);
        listRow->addLayout(btns);

        m_where = hint({}, "whereNote");
        m_excl = hint({}, "excludesNote");
        m_refused = new QLabel;
        m_refused->setObjectName("refused");
        m_refusedBox = warningBox(m_refused);
        m_problem = new QLabel;   // what blocks «Далі», in the normal text colour
        m_problem->setObjectName("problem");
        m_problem->setWordWrap(true);

        auto *v = new QVBoxLayout(this);
        v->addLayout(nameRow);
        v->addWidget(listCaption);
        v->addLayout(listRow, 1);
        v->addWidget(hint("Теки можна перетягнути сюди з Провідника. Вони можуть бути на "
                          "різних дисках."));
        v->addWidget(m_where);
        v->addWidget(m_excl);
        v->addWidget(m_refusedBox);
        v->addWidget(m_problem);
        m_refusedBox->hide();

        connect(add, &QPushButton::clicked, this, [this]() {
            const QString start = m_sources.isEmpty() ? QString()
                                                      : QFileInfo(m_sources.last()).absolutePath();
            addFolders(pickFolders(this, "Теки для копіювання (Ctrl або Shift - кілька тек)",
                                   start));
        });
        connect(m_remove, &QPushButton::clicked, this, [this]() { removeSelected(); });
        auto *del = new QShortcut(QKeySequence::Delete, m_list, nullptr, nullptr,
                                  Qt::WidgetShortcut);
        connect(del, &QShortcut::activated, this, [this]() { removeSelected(); });
        connect(m_list, &QListWidget::itemSelectionChanged, this,
                [this]() { m_remove->setEnabled(!m_list->selectedItems().isEmpty()); });
        connect(m_name, &QLineEdit::textEdited, this, [this]() {
            m_nameEdited = true;
            recheck();
        });
        recheck();
    }

    void addFolders(const QStringList &folders)
    {
        if (folders.isEmpty())
            return;
        QStringList problems;
        const bool first = m_sources.isEmpty();
        firstrun::addFolders(&m_sources, folders, drive(),
                             SetEditor::safeFolderName(name()), &problems);
        if (first && !m_sources.isEmpty() && !m_nameEdited)
            m_name->setText(firstrun::defaultName(m_sources));
        m_refused->setText("Не додано:\n" + problems.join('\n'));
        m_refusedBox->setVisible(!problems.isEmpty());
        fillList();
        recheck();
    }

    QString name() const { return m_name->text().trimmed(); }
    QStringList sources() const { return m_sources; }

    void initializePage() override { recheck(); }   // the drive may have changed
    void cleanupPage() override {}
    bool isComplete() const override
    {
        return firstrun::foldersProblem(name(), m_sources, drive()).isEmpty();
    }

protected:
    void dragEnterEvent(QDragEnterEvent *e) override
    {
        if (e->mimeData()->hasUrls())
            e->acceptProposedAction();
    }
    void dropEvent(QDropEvent *e) override
    {
        QStringList dirs;
        for (const QUrl &u : e->mimeData()->urls())
            if (u.isLocalFile() && QFileInfo(u.toLocalFile()).isDir())
                dirs << u.toLocalFile();
        addFolders(dirs);
        e->acceptProposedAction();
    }

private:
    DriveInfo drive() const;

    void removeSelected()
    {
        const auto sel = m_list->selectedItems();
        if (sel.isEmpty())
            return;
        int row = m_list->row(sel.first());
        for (QListWidgetItem *it : sel)
            m_sources.removeAll(QDir::fromNativeSeparators(it->text()));
        if (m_sources.isEmpty() && !m_nameEdited)
            m_name->setText(firstrun::defaultName({}));
        fillList();
        if (m_list->count() > 0)
            m_list->setCurrentRow(qMin(row, m_list->count() - 1));
        m_refusedBox->hide();
        recheck();
    }

    void fillList()
    {
        m_list->clear();
        for (const QString &s : std::as_const(m_sources))
            m_list->addItem(QDir::toNativeSeparators(s));
        m_remove->setEnabled(!m_list->selectedItems().isEmpty());
    }

    void recheck()
    {
        const DriveInfo d = drive();
        const QString target = SetEditor::safeFolderName(name());
        BackupSet s;
        s.targetDir = target;
        m_where->setText(d.isValid()
                             ? QString("На диску: %1, у ній - підтека для кожної теки.")
                                   .arg(QDir::toNativeSeparators(Engine::destRoot(s, d)))
                             : QString("На диску: тека «%1», у ній - підтека для кожної теки.")
                                   .arg(target));
        const QStringList presets = firstrun::detectedPresets(m_sources);
        m_excl->setText(presets.isEmpty()
                            ? QString()
                            : QString("Не копіюватимуться службові файли (%1): %2.")
                                  .arg(presets.join(", "),
                                       firstrun::autoExcludes(presets).join(", ")));
        m_excl->setVisible(!presets.isEmpty());
        const QString why = firstrun::foldersProblem(name(), m_sources, d);
        m_problem->setText(why);
        m_problem->setVisible(!why.isEmpty());
        emit completeChanged();
    }

    FirstRunWizard *m_w;
    QLineEdit *m_name;
    QListWidget *m_list;
    QPushButton *m_remove;
    QLabel *m_where, *m_excl, *m_refused, *m_problem;
    QFrame *m_refusedBox;
    QStringList m_sources;
    bool m_nameEdited = false;
};

DriveInfo FrFoldersPage::drive() const
{
    return m_w->m_drive ? m_w->m_drive->selected() : DriveInfo();
}

class FrWhenPage : public QWizardPage
{
public:
    FrWhenPage()
    {
        setTitle("Коли копіювати");
        setSubTitle("Усе це можна змінити пізніше в головному вікні.");
        m_onConnect = new QRadioButton("&Автоматично, щойно підключено диск (рекомендовано)");
        m_onConnect->setObjectName("modeOnConnect");
        m_manual = new QRadioButton("&Лише коли я натисну «Синхронізувати»");
        m_manual->setObjectName("modeManual");
        m_onConnect->setChecked(true);

        m_keep = new QCheckBox("Зберігати &видалені файли в теці «_Видалені»");
        m_keep->setObjectName("keepDeleted");
        m_keep->setChecked(BackupSet().keepDeleted);
        m_sync = new QCheckBox("&Синхронізувати зараз");
        m_sync->setObjectName("syncNow");
        m_sync->setChecked(true);

        auto *v = new QVBoxLayout(this);
        v->addWidget(m_onConnect);
        v->addWidget(m_manual);
        v->addWidget(hint("Розклад (щогодини, щодня або щотижня) можна налаштувати пізніше в "
                          "головному вікні."));
        v->addSpacing(12);
        v->addWidget(m_keep);
        v->addWidget(hint("Якщо видалити файл на комп'ютері, його копія не зникне, а перейде в "
                          "«_Видалені» на диску. Без цієї позначки копія точно повторює теки: "
                          "видалене на комп'ютері прибирається і з диска."));
        v->addSpacing(12);
        v->addWidget(m_sync);
        v->addWidget(hint("Перша копія почнеться одразу після «Готово». Вона може тривати "
                          "довго; не від'єднуйте диск, доки вона не завершиться."));
        v->addStretch();
    }
    void cleanupPage() override {}

    BackupSet::Mode mode() const
    {
        return m_manual->isChecked() ? BackupSet::Manual : BackupSet::OnConnect;
    }
    bool keepDeleted() const { return m_keep->isChecked(); }
    bool syncNow() const { return m_sync->isChecked(); }

private:
    QRadioButton *m_onConnect, *m_manual;
    QCheckBox *m_keep, *m_sync;
};

class FrSummaryPage : public QWizardPage
{
public:
    explicit FrSummaryPage(FirstRunWizard *w) : m_w(w)
    {
        setTitle("Перевірте й натисніть «Готово»");
        setSubTitle("Буде створено:");
        m_text = new QLabel;
        m_text->setObjectName("summary");
        m_text->setWordWrap(true);
        m_text->setTextFormat(Qt::RichText);
        m_text->setTextInteractionFlags(Qt::TextSelectableByMouse);
        m_error = new QLabel;
        m_errorBox = warningBox(m_error);
        m_errorBox->setObjectName("errorBox");
        m_error->setObjectName("error");
        m_errorBox->hide();
        auto *v = new QVBoxLayout(this);
        v->addWidget(m_text);
        v->addWidget(m_errorBox);
        v->addStretch();
        setFinalPage(true);
    }
    // «Готово» with c would do what this page shows.
    bool shows(const FirstRunChoice &c) const
    {
        return m_shownValid && firstrun::sameChoice(c, m_shown)
               && platform::volumeSerial(c.drive.root) == m_shownSerial;
    }

    void initializePage() override
    {
        const FirstRunChoice c = m_w->choice();
        m_shown = c;
        m_shownSerial = platform::volumeSerial(c.drive.root);
        m_shownValid = true;
        // Lines of firstrun::summary(): "Caption: text" in bold up to the colon, lines that
        // start with spaces indented under the one before.
        QString html;
        for (const QString &line : firstrun::summary(c)) {
            const bool sub = line.startsWith(' ');
            QString l = line.trimmed().toHtmlEscaped();
            const int colon = l.indexOf(':');
            if (!sub && colon > 0 && colon < 40)
                l = "<b>" + l.left(colon + 1) + "</b>" + l.mid(colon + 1);
            html += QString(sub ? "<div style='margin-left:20px'>%1</div>"
                                : "<div style='margin-top:8px'>%1</div>")
                        .arg(l);
        }
        m_text->setText(html);
        showError(firstrun::problem(c));
    }
    void cleanupPage() override {}
    void showError(const QString &e)
    {
        m_error->setText(e);
        m_errorBox->setVisible(!e.isEmpty());
    }

private:
    FirstRunWizard *m_w;
    QLabel *m_text, *m_error;
    QFrame *m_errorBox;
    FirstRunChoice m_shown;     // what the page was built from
    quint32 m_shownSerial = 0;
    bool m_shownValid = false;
};

// ---------------------------------------------------------------------------------------
// Wizard
// ---------------------------------------------------------------------------------------

FirstRunWizard::FirstRunWizard(Controller *c, QWidget *parent)
    : QWizard(parent), m_c(c), m_systemRoot(firstrun::systemRoot())
{
    setWindowTitle("LocalStorage - перший запуск");
    setWizardStyle(QWizard::ModernStyle);
    setOption(QWizard::NoBackButtonOnStartPage);
    setButtonText(QWizard::BackButton, "< &Назад");
    setButtonText(QWizard::NextButton, "&Далі >");
    setButtonText(QWizard::FinishButton, "&Готово");
    setButtonText(QWizard::CancelButton, "Скасувати");
    resize(680, 520);

    m_volumes = [c]() { return c->volumes(); };
    m_refresh = [c]() { c->refreshDrives(); };
    m_drive = nullptr;
    m_folders = nullptr;

    setPage(Welcome, new FrWelcomePage);
    m_drive = new FrDrivePage(this);
    setPage(Drive, m_drive);
    m_folders = new FrFoldersPage(this);
    setPage(Folders, m_folders);
    m_when = new FrWhenPage;
    setPage(When, m_when);
    m_summary = new FrSummaryPage(this);
    setPage(Summary, m_summary);
    setStartId(Welcome);

    connect(c, &Controller::drivesChanged, this, [this]() {
        if (m_drive)
            m_drive->fill();
    });
}

bool FirstRunWizard::shouldOffer(const Controller *c)
{
    return c && c->sets().isEmpty();
}

bool FirstRunWizard::syncNow() const
{
    return m_when->syncNow();
}

FirstRunChoice FirstRunWizard::choice() const
{
    return firstrun::makeChoice(m_drive->selected(), m_drive->label(), m_folders->name(),
                                m_folders->sources(), m_when->mode(), m_when->keepDeleted(),
                                m_when->syncNow());
}

void FirstRunWizard::setVolumeSource(std::function<QVector<DriveInfo>()> volumes,
                                     std::function<void()> refresh)
{
    m_volumes = std::move(volumes);
    m_refresh = std::move(refresh);
    m_drive->fill();
}

void FirstRunWizard::setSystemRoot(const QString &root)
{
    m_systemRoot = QDir::fromNativeSeparators(root);
    if (!m_systemRoot.endsWith('/'))
        m_systemRoot += '/';
    m_drive->fill();
}

void FirstRunWizard::addFolders(const QStringList &folders)
{
    m_folders->addFolders(folders);
}

void FirstRunWizard::accept()
{
    if (!m_setId.isEmpty()) {   // already created (a second click)
        QWizard::accept();
        return;
    }
    // The drive may have been swapped while the summary was open (another stick at the same
    // letter): the list is read again and «Готово» acts only on what the summary shows.
    m_drive->fill();
    const FirstRunChoice now = choice();
    if (!m_summary->shows(now)) {
        m_drive->warn("Диск для копій змінився, поки було відкрито останній крок (на тій самій "
                      "літері тепер інший диск або його від'єднано). Нічого не створено й не "
                      "змінено. Виберіть диск і пройдіть кроки ще раз.");
        while (currentId() > Drive)
            back();
        return;
    }
    QString id, error;
    if (!firstrun::apply(m_c, now, &id, &error)) {
        m_summary->showError(error);
        return;
    }
    m_setId = id;
    QWizard::accept();
}
