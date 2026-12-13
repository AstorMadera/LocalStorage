/*
 * LocalStorage - project folders backup to an external drive
 * File:    sourcetree.cpp
 * Author:  Astor
 * Created: 12.12.2026   Version: 1.1   Modified: 13.12.2026
 */
#include "sourcetree.h"
#include "activity.h"
#include "folderpicker.h"
#include "format.h"
#include "scanner.h"
#include "theme.h"

#include <QApplication>
#include <QDesktopServices>
#include <QDir>
#include <QDragEnterEvent>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLabel>
#include <QLocale>
#include <QMenu>
#include <QMessageBox>
#include <QMetaMethod>
#include <QMimeData>
#include <QPointer>
#include <QPushButton>
#include <QSet>
#include <QStyle>
#include <QPainter>
#include <QThread>
#include <QThreadPool>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>

namespace {
enum Role {
    PathRole = Qt::UserRole,   // folder on this computer
    DriveRelRole,              // path inside the category folder on the drive
    SrcRelRole,                // path inside the source folder, for excludes
    SourceRole,                // the source the item belongs to
    FilledRole,                // children listed
    ExcludedRole,              // not copied because of an exclude pattern
    KeptRole,                  // a kept copy of a folder no longer in the category
    StateRole,                 // FolderGuard::State of a source
    DriveKindRole,             // DriveKind of a folder found only on the drive
    SizeRootRole,              // drive items: folder counted as a whole
    BaseIconRole,              // icon without the activity mark
    MarkRole,                  // activity::Mark shown left of the icon
    BaseTipRole,               // tooltip of the name without the activity text
    PathTextRole,              // text of the path column without the pause note
    // New roles go here, at the end: tests read some of the roles above by number.
    PcDirRole,                 // the folder on this computer is a folder (as read)
    DriveDirRole,              // its copy on the drive is a folder (as read; unset: not known)
};

// Activity mark, a gap, then the folder icon.
constexpr int kMark = 16;
constexpr int kGap = 3;

const QString kDriveSig = QStringLiteral("\x01drive");

// Folders in the category folder on the drive that are not this category's.
enum DriveKind { NotDrive, ByHand, OtherComputer, OtherCategory, DeletedFiles };

enum Column { NameCol, PathCol, SizeCol };

constexpr qint64 kSizeMaxAgeSecs = 5 * 60;

// Keys of the commands of the tree (active while it has focus). The first one is shown in
// the menu. Enter is the default command of the menu (bold), as in Windows.
const QList<QKeySequence> kSyncKeys{Qt::Key_Enter, Qt::Key_Return};
const QList<QKeySequence> kCheckKeys{Qt::Key_F5, Qt::CTRL | Qt::Key_Return,
                                     Qt::CTRL | Qt::Key_Enter};
const QList<QKeySequence> kPauseKeys{Qt::CTRL | Qt::Key_P};
const QList<QKeySequence> kOpenPcKeys{Qt::CTRL | Qt::Key_O};
const QList<QKeySequence> kOpenDriveKeys{Qt::CTRL | Qt::SHIFT | Qt::Key_O};
const QList<QKeySequence> kRemoveKeys{Qt::Key_Delete};
const QList<QKeySequence> kAddKeys{Qt::Key_Insert, Qt::CTRL | Qt::Key_N};
// Keys handled by the tree itself, not by a command.
const QKeySequence kSelectAllKey(Qt::CTRL | Qt::Key_A);
const QList<QKeySequence> kMenuKeys{Qt::Key_Menu, Qt::SHIFT | Qt::Key_F10};
const QKeySequence kEscKey(Qt::Key_Escape);
// Property of the actions that only have a key, not an item in the menu.
const char *const kKeyOnly = "keyOnly";
// The row alone becomes the selection, whatever modifier keys are down.
constexpr QItemSelectionModel::SelectionFlags kSelectOnly =
    QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows;

void setKeys(QAction *a, const QList<QKeySequence> &keys)
{
    a->setShortcuts(keys);
    a->setShortcutVisibleInContextMenu(true);
}

QString dirKey(const QString &path)
{
    return QDir::cleanPath(QDir::fromNativeSeparators(path)).toLower();
}

QString megabytes(qint64 bytes)
{
    const double mb = bytes / (1024.0 * 1024.0);
    if (bytes == 0)
        return "0 МБ";
    if (mb < 0.05)
        return QLocale(QLocale::Ukrainian).toString(0.1, 'f', 1).prepend("< ") + " МБ";
    return QLocale(QLocale::Ukrainian).toString(mb, 'f', mb < 100 ? 1 : 0) + " МБ";
}

// Bytes in dir that a sync copies (Scanner::folderSize: one listing per folder). An excluded
// subfolder is counted in full on its own but not added to its parent. Every folder goes
// into out.
qint64 folderSize(const QString &dir, const ExcludeMatcher *ex, const std::atomic_bool &alive,
                  QHash<QString, qint64> &out)
{
    return Scanner::folderSize(dir, QString(), ex, alive, [&out](const QString &d, qint64 n) {
        out.insert(dirKey(d), n);
    });
}

// The tree asks for no more height than its minimum (four rows): a layout gives it the room
// that is left, and the scrolling details around it scroll only when even that does not fit.
class FolderTree : public QTreeWidget
{
public:
    QSize sizeHint() const override { return {QTreeWidget::sizeHint().width(), minimumHeight()}; }
};

std::function<void(const char *)> &diskHook()
{
    static std::function<void(const char *)> hook;
    return hook;
}
}

void SourceTree::noteDisk(const char *what)
{
    // Set and called on the GUI thread only.
    const QCoreApplication *app = QCoreApplication::instance();
    if (app && QThread::currentThread() == app->thread() && diskHook())
        diskHook()(what);
}

void SourceTree::setDiskHook(std::function<void(const char *)> hook)
{
    diskHook() = std::move(hook);
}

SourceTree::DiskView SourceTree::readDisk(const BackupSet &set, const QString &destRoot,
                                          const QString &driveRoot)
{
    DiskView v;
    v.destRoot = destRoot;
    v.sources = set.sources;
    for (const QString &src : set.sources) {
        noteDisk("isDir(source)");
        v.sourceDirs << QFileInfo(src).isDir();
    }
    if (driveRoot.isEmpty())
        return v;
    noteDisk("sharing");
    v.sharing = marker::sharing(driveRoot, set);
    noteDisk("folderChecks");
    v.checks = FolderGuard::check(set, driveRoot);
    noteDisk("list(destRoot)");
    const QFileInfoList list = QDir(destRoot).entryInfoList(
        QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System,
        QDir::Name | QDir::DirsFirst | QDir::IgnoreCase);
    for (const QFileInfo &fi : list)
        v.onDrive.append({fi.fileName(), fi.absoluteFilePath(), fi.isDir(), fi.isFile() ? fi.size() : 0});
    v.driveRead = true;
    return v;
}

SourceTree::SourceTree(QWidget *parent)
    : QWidget(parent), m_driveToken(std::make_shared<std::atomic_bool>(true)),
      m_pcToken(std::make_shared<std::atomic_bool>(true))
{
    setAcceptDrops(true);
    m_drivePool = new QThreadPool(this);
    m_drivePool->setMaxThreadCount(1);
    m_pcPool = new QThreadPool(this);
    m_pcPool->setMaxThreadCount(qBound(1, QThread::idealThreadCount(), 2));
    m_tree = new FolderTree;
    m_tree->setColumnCount(3);
    m_tree->setHeaderLabels({"На диску для копій", "На цьому комп'ютері", "Розмір"});
    m_tree->headerItem()->setTextAlignment(SizeCol, Qt::AlignRight | Qt::AlignVCenter);
    m_tree->header()->setStretchLastSection(false);
    m_tree->header()->setSectionResizeMode(NameCol, QHeaderView::Interactive);
    m_tree->header()->setSectionResizeMode(PathCol, QHeaderView::Stretch);
    m_tree->header()->setSectionResizeMode(SizeCol, QHeaderView::Interactive);
    m_tree->setColumnWidth(NameCol, 230);
    m_tree->setColumnWidth(SizeCol, 110);
    m_tree->setUniformRowHeights(true);
    m_tree->setSelectionMode(QAbstractItemView::ExtendedSelection);   // Ctrl, Shift
    m_tree->setIconSize(QSize(kMark + kGap + 16, 16));
    m_tree->setContextMenuPolicy(Qt::CustomContextMenu);
    m_spin = new QTimer(this);
    m_spin->setObjectName("spinTimer");
    m_spin->setInterval(70);
    connect(m_spin, &QTimer::timeout, this, [this]() {
        m_angle = (m_angle + 24) % 360;
        applyActivity(false);
    });
    m_tree->setMinimumHeight(150);

    m_add = new QPushButton("Додати теки...");
    m_remove = new QPushButton("Прибрати з категорії");
    m_open = new QPushButton("Відкрити в Провіднику");
    m_action = new QPushButton;
    m_action->setObjectName("primary");
    m_action->hide();
    // For screen readers and keyboard users: what the tree and its buttons are, their keys.
    m_tree->setAccessibleName("Теки категорії");
    m_tree->setAccessibleDescription(
        "Enter - синхронізувати, F5 - перевірити зміни, Ctrl+P - пауза або продовжити, Delete - "
        "прибрати з категорії, Insert - додати теки, Ctrl+O - відкрити на комп'ютері, "
        "Ctrl+Shift+O - відкрити копію на диску, Ctrl+A - усі теки категорії, Shift+F10 - меню");
    m_add->setToolTip("Додати теки з комп'ютера до категорії (Insert)");
    m_remove->setToolTip("Прибрати вибрані теки з категорії (Delete)");
    m_open->setToolTip("Відкрити вибрану теку в Провіднику (Ctrl+O)");
    for (QPushButton *b : {m_add, m_remove, m_open})
        b->setAccessibleDescription(b->toolTip());
    m_action->setAccessibleDescription("Що зробити з вибраною текою, щоб вона синхронізувалася");
    auto *hint = new QLabel("Кожна тека копіюється в окрему підтеку категорії. Теки можна "
                            "перетягнути сюди з Провідника.");
    hint->setObjectName("hint");
    hint->setWordWrap(true);
    auto *keys = new QLabel("Клавіші: Enter - синхронізувати, F5 - перевірити зміни, Ctrl+P - "
                            "пауза, Delete - прибрати, Insert - додати, Shift+F10 - усі дії.");
    keys->setObjectName("hint");
    keys->setWordWrap(true);
    auto mark = [](const QColor &c, const QString &t) {
        return QString("<span style='color:%1'>&#9632;</span>&nbsp;%2").arg(c.name(), t);
    };
    auto dot = [](activity::Mark m, const QString &t) {
        return QString("<span style='color:%1'>&#9679;</span>&nbsp;%2")
            .arg(activity::color(m).name(), t);
    };
    auto *legend = new QLabel(QStringList{
        mark(palette().color(QPalette::WindowText), "цей комп'ютер"),
        mark(theme::other, "інший комп'ютер"),
        mark(theme::warn, "на диску, але не синхронізується (скопійовано вручну)"),
        mark(theme::muted, "збережена копія, «_Видалені», «_Версії»"),
        mark(theme::error, "теки немає або конфлікт")}.join("&nbsp;&nbsp; ")
        + "<br>Значок ліворуч від теки: "
        + QStringList{
            dot(activity::Scan, "перевірка"),
            dot(activity::Compare, "порівняння з копією"),
            dot(activity::Copy, "копіювання"),
            dot(activity::Remove, "прибирання видалених"),
            dot(activity::Finish, "завершення"),
            dot(activity::Verify, "перевірка копії"),
            dot(activity::Waiting, "чекає черги в цьому запуску"),
            dot(activity::Paused, "на паузі"),
            "<span style='color:" + activity::color(activity::Queued).name()
                + "'>&#9676;</span>&nbsp;у черзі",
            "<span style='color:" + activity::color(activity::Done).name()
                + "'>&#10003;</span>&nbsp;останній запуск - без помилок",
            dot(activity::Error, "помилки")}.join("&nbsp;&nbsp; "));
    legend->setObjectName("hint");
    legend->setWordWrap(true);
    // The legend, the hint and the keys are shown on demand: the tree keeps the room.
    auto *notes = new QWidget;
    notes->setObjectName("treeNotes");
    auto *nl = new QVBoxLayout(notes);
    nl->setContentsMargins(0, 0, 0, 0);
    nl->addWidget(legend);
    nl->addWidget(hint);
    nl->addWidget(keys);
    notes->hide();
    auto *notesButton = new QToolButton;
    notesButton->setObjectName("treeNotesButton");
    notesButton->setText("Позначки");
    notesButton->setCheckable(true);
    notesButton->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    notesButton->setArrowType(Qt::DownArrow);
    notesButton->setToolTip("Що означають кольори й значки біля тек; клавіші дерева");
    notesButton->setAccessibleDescription(notesButton->toolTip());
    connect(notesButton, &QToolButton::toggled, this, [notes, notesButton](bool on) {
        notes->setVisible(on);
        notesButton->setArrowType(on ? Qt::UpArrow : Qt::DownArrow);
    });

    auto *buttons = new QHBoxLayout;
    buttons->addWidget(m_add);
    buttons->addWidget(m_remove);
    buttons->addWidget(m_open);
    buttons->addStretch();
    buttons->addWidget(m_action);
    buttons->addWidget(notesButton);
    auto *lay = new QVBoxLayout(this);
    lay->setContentsMargins(0, 0, 0, 0);
    lay->addWidget(m_tree, 1);
    lay->addLayout(buttons);
    lay->addWidget(notes);
    // Tab: the tree, then its buttons.
    setTabOrder(m_tree, m_add);
    setTabOrder(m_add, m_remove);
    setTabOrder(m_remove, m_open);
    setTabOrder(m_open, m_action);
    setTabOrder(m_action, notesButton);

    connect(m_tree, &QTreeWidget::itemExpanded, this, &SourceTree::fillChildren);
    connect(m_tree, &QTreeWidget::currentItemChanged, this, &SourceTree::updateButtons);
    connect(m_tree, &QTreeWidget::itemSelectionChanged, this, &SourceTree::updateButtons);
    // The buttons run the commands of the menu for the selection.
    connect(m_action, &QPushButton::clicked, this, [this]() { runCommand({m_actionId}); });
    connect(m_add, &QPushButton::clicked, this, [this]() { runCommand({"add"}); });
    connect(m_remove, &QPushButton::clicked, this, [this]() { runCommand({"remove"}); });
    connect(m_open, &QPushButton::clicked, this,
            [this]() { runCommand({"openPc", "openDrive"}); });
    connect(m_tree, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem *it, int col) {
        // Double click on the drive column opens the copy, otherwise the original.
        openFolder(openPathOf(it, col == NameCol));
    });
    connect(m_tree, &QTreeWidget::customContextMenuRequested, this, [this](const QPoint &pos) {
        QTreeWidgetItem *it = m_tree->itemAt(pos);
        if (!it)
            return;
        // A right click inside the selection keeps it: the menu acts on all selected folders.
        if (it->isSelected())
            m_tree->setCurrentItem(it, 0, QItemSelectionModel::NoUpdate);
        else
            m_tree->setCurrentItem(it, 0, kSelectOnly);
        showMenu(m_tree->viewport()->mapToGlobal(pos));
    });
    // Keys of the commands and the menu from the keyboard.
    m_tree->installEventFilter(this);
    updateButtons();
}

QList<QAction *> SourceTree::selectionActions(QWidget *owner)
{
    return actionsFor(selectedRows(), m_tree->currentItem(), owner);
}

QList<QAction *> SourceTree::actionsFor(const QList<QTreeWidgetItem *> &selected,
                                        QTreeWidgetItem *at, QWidget *owner)
{
    QList<QTreeWidgetItem *> rows = selected;
    // Removing acts only on rows really selected, never on the current row alone (Delete
    // after the selection was cleared). The menu selects the row it is opened at.
    const bool picked = !rows.isEmpty();
    if (rows.isEmpty() && at)
        rows << at;
    QList<QAction *> out;
    bool gap = false;   // a separator before the next action of the menu
    auto sep = [&gap]() { gap = true; };
    auto put = [&](QAction *a) {
        if (!a->property(kKeyOnly).toBool()) {
            if (gap && !out.isEmpty()) {
                auto *s = new QAction(owner);
                s->setSeparator(true);
                out << s;
            }
            gap = false;
        }
        out << a;
        return a;
    };
    auto add = [&](const QString &text, const char *id, std::function<void()> f) {
        auto *a = new QAction(text, owner);
        a->setObjectName(id);
        connect(a, &QAction::triggered, this, [f]() { f(); });
        return put(a);
    };
    // "Перенести в категорію": a submenu of the categories; go(id) moves, "" - a new one.
    auto moveMenu = [&](const QString &title, std::function<void(const QString &)> go) {
        auto *to = new QMenu(title, owner);
        to->menuAction()->setObjectName("move");
        to->setToolTipsVisible(true);
        to->setEnabled(m_connected);
        to->menuAction()->setEnabled(m_connected);
        if (!m_connected)
            to->setTitle(title + " (диск не підключено)");
        for (const MoveTarget &t : std::as_const(m_moveTargets)) {
            QAction *a = to->addAction(t.why.isEmpty() ? t.name : t.name + " - " + t.why, this,
                                       [go, id = t.id]() { go(id); });
            a->setEnabled(t.why.isEmpty());
        }
        if (!m_moveTargets.isEmpty())
            to->addSeparator();
        to->addAction("Нова категорія...", this, [go]() { go(QString()); });
        return put(to->menuAction());
    };
    auto topLevel = [](const QTreeWidgetItem *it) {
        return it->parent() && !it->parent()->parent();
    };
    auto isFolder = [&](const QTreeWidgetItem *it) {
        return topLevel(it) && !sourceOf(it).isEmpty();
    };
    auto isKept = [](const QTreeWidgetItem *it) { return it->data(0, KeptRole).toBool(); };
    // A subfolder of the category folder: a folder of this category, a kept copy or one
    // copied by hand can go to another category (or a new one) on the same drive.
    auto movable = [&](const QTreeWidgetItem *it) {
        return topLevel(it)
               && (!sourceOf(it).isEmpty() || isKept(it)
                   || (it->data(0, DriveKindRole).toInt() == ByHand && driveDir(it)));
    };
    auto checkOf = [](const QTreeWidgetItem *it) {
        FolderGuard::Check chk;
        chk.state = FolderGuard::State(it->data(0, StateRole).toInt());
        return chk;
    };
    auto reportText = [](bool verified) {
        return verified ? "Звіт перевірки копії..." : "Звіт про помилки синхронізації...";
    };
    // A list signal of several rows is offered only once something handles it.
    auto handled = [this](QMetaMethod m) { return isSignalConnected(m); };

    if (rows.size() > 1) {
        const QStringList many = syncableSources(rows);
        QAction *sync = add(QString("Синхронізувати вибрані теки (%1)").arg(many.size()), "sync",
                            [this, many]() { emit syncRequested(many); });
        sync->setEnabled(m_connected && !many.isEmpty());
        if (many.isEmpty())
            sync->setText("Синхронізувати вибрані теки (немає тек, які можна синхронізувати "
                          "зараз)");
        setKeys(sync, kSyncKeys);
        // Any folder of the category has a copy to verify, synced now or not.
        QStringList all;
        for (const QTreeWidgetItem *sel : std::as_const(rows))
            if (isFolder(sel) && !all.contains(sourceOf(sel)))
                all << sourceOf(sel);
        add(QString("Перевірити копію вибраних тек (%1)...").arg(all.size()), "verify",
            [this, all]() { emit verifyRequested(all); })
            ->setEnabled(m_connected && !all.isEmpty());
        QAction *check = add(QString("Перевірити зміни вибраних тек (%1)").arg(all.size()), "check",
                             [this, all]() { emit checkRequested(all); });
        check->setEnabled(m_connected && !all.isEmpty());
        setKeys(check, kCheckKeys);
        // Pause: of all selected, or go on with all selected that are paused.
        QStringList paused, running;
        for (const QString &src : std::as_const(all))
            (isPausedSource(src) ? paused : running) << src;
        if (!running.isEmpty())
            setKeys(add(QString("Пауза для вибраних тек (%1)").arg(running.size()), "pause",
                        [this, running]() { emit pauseRequested(running, true); }),
                    kPauseKeys);
        if (!paused.isEmpty()) {
            QAction *resume =
                add(QString("Продовжити вибрані теки (%1)").arg(paused.size()), "resume",
                    [this, paused]() { emit pauseRequested(paused, false); });
            if (running.isEmpty())
                setKeys(resume, kPauseKeys);   // Ctrl+P pauses first when some still run
        }
        sep();
        // Commands of single rows: only when every selected row has them, for all of them.
        auto every = [&rows](auto pred) { return std::all_of(rows.cbegin(), rows.cend(), pred); };
        if (every([](const QTreeWidgetItem *it) {
                return it->data(0, MarkRole).toInt() == activity::Error;
            })) {
            const bool verified = every([this](const QTreeWidgetItem *it) {
                return resultKindOf(it) == SetState::VerifyResult;
            });
            add(reportText(verified), "report", [this]() { emit reportRequested(); });
            sep();
        }
        if (picked && every(isFolder)
            && handled(QMetaMethod::fromSignal(&SourceTree::removeManyRequested))) {
            QStringList sources;
            for (const QTreeWidgetItem *it : std::as_const(rows))
                sources << sourceOf(it);
            sep();
            setKeys(add(QString("Прибрати з категорії вибрані теки (%1)...").arg(rows.size()),
                        "remove", [this, sources]() { emit removeManyRequested(sources); }),
                    kRemoveKeys);
        }
        if (picked && every(isKept) && every(topLevel)
            && handled(QMetaMethod::fromSignal(&SourceTree::dropKeptManyRequested))) {
            QStringList folders;
            for (const QTreeWidgetItem *it : std::as_const(rows))
                folders << it->text(0);
            sep();
            setKeys(add(QString("Видалити збережені копії з диска (%1)...").arg(rows.size()),
                        "dropKept", [this, folders]() { emit dropKeptManyRequested(folders); }),
                    kRemoveKeys);
        }
        if (every(movable) && handled(QMetaMethod::fromSignal(&SourceTree::moveManyRequested))) {
            QStringList folders;
            for (const QTreeWidgetItem *it : std::as_const(rows))
                folders << it->data(0, DriveRelRole).toString();
            sep();
            moveMenu(QString("Перенести вибрані теки в категорію (%1)").arg(rows.size()),
                     [this, folders](const QString &id) { emit moveManyRequested(folders, id); });
        }
    } else if (rows.size() == 1) {
        QTreeWidgetItem *it = rows.first();
        const QString src = sourceOf(it);
        const FolderGuard::Check chk = checkOf(it);
        if (isFolder(it)) {
            const bool pending = m_pending && m_pending(src);
            const bool folderPaused = isPausedSource(src);
            QAction *sync = add(pending        ? "Синхронізувати цю теку (уже в черзі)"
                                : folderPaused ? "Синхронізувати цю теку (зніме паузу)"
                                               : "Синхронізувати цю теку",
                                "sync", [this, src]() { emit syncRequested({src}); });
            sync->setEnabled(m_connected && sourceDir(src) && !chk.blocks() && !pending);
            setKeys(sync, kSyncKeys);
            add("Перевірити копію цієї теки...", "verify",
                [this, src]() { emit verifyRequested({src}); })
                ->setEnabled(m_connected);
            QAction *check = add("Перевірити зміни цієї теки", "check",
                                 [this, src]() { emit checkRequested({src}); });
            check->setEnabled(m_connected && sourceDir(src));
            setKeys(check, kCheckKeys);
            // Pause: the folder is left out of the syncs of the category until it goes on.
            if (folderPaused)
                setKeys(add("Продовжити", "resume",
                            [this, src]() { emit pauseRequested({src}, false); }),
                        kPauseKeys);
            else
                setKeys(add("Пауза", "pause", [this, src]() { emit pauseRequested({src}, true); }),
                        kPauseKeys);
            sep();
        }
        if (!it->parent()) {
            // The category: its sync or verification running or waiting stops and waits.
            if (m_paused) {
                setKeys(add("Продовжити категорію", "resumeCategory",
                            [this]() { emit pauseRequested({}, false); }),
                        kPauseKeys);
                sep();
            } else if (m_activity.phase == SetState::Queued
                       || m_activity.phase == SetState::Preparing
                       || m_activity.phase == SetState::Running
                       || m_activity.phase == SetState::Verifying) {
                setKeys(add("Пауза категорії", "pauseCategory",
                            [this]() { emit pauseRequested({}, true); }),
                        kPauseKeys);
                sep();
            }
        }
        if (it->data(0, MarkRole).toInt() == activity::Error) {
            add(reportText(resultKindOf(it) == SetState::VerifyResult), "report",
                [this]() { emit reportRequested(); });
            sep();
        }
        const QString pc = pathOf(it);
        const QString copy = drivePathOf(it);
        if (!pc.isEmpty()) {
            QAction *open = add("Відкрити теку на комп'ютері", "openPc",
                                [this, pc]() { openFolder(pc); });
            open->setEnabled(pcDir(it));
            setKeys(open, kOpenPcKeys);
        }
        QAction *open = add("Відкрити копію на диску", "openDrive",
                            [this, copy]() { openFolder(copy); });
        open->setEnabled(!copy.isEmpty() && driveDir(it));
        // Without a folder on this computer Ctrl+O opens the copy, as the button does.
        setKeys(open, pc.isEmpty() ? kOpenDriveKeys + kOpenPcKeys : kOpenDriveKeys);
        if (picked && isFolder(it)) {
            sep();
            setKeys(add("Прибрати з категорії...", "remove",
                        [this, src]() { emit removeRequested(src); }),
                    kRemoveKeys);
        }
        if (isFolder(it) && (chk.blocks() || chk.state == FolderGuard::State::Adopted)) {
            sep();
            if (chk.canAdopt())
                add("Синхронізувати в наявну підтеку на диску...", "adopt",
                    [this, src]() { emit adoptRequested(src); });
            add("Копіювати в окрему підтеку", "separate",
                [this, src]() { emit separateRequested(src); });
        }
        const int kind = it->data(0, DriveKindRole).toInt();
        if (kind == ByHand || kind == OtherCategory) {
            sep();
            add("Прив'язати до теки на комп'ютері...", "link",
                [this, f = it->text(0)]() { linkToComputer(f); });
        }
        if (picked && isKept(it)) {
            sep();
            setKeys(add("Видалити збережену копію з диска...", "dropKept",
                        [this, f = it->text(0)]() { emit dropKeptRequested(f); }),
                    kRemoveKeys);
        }
        if (movable(it)) {
            sep();
            const QString folder = it->data(0, DriveRelRole).toString();
            moveMenu("Перенести в категорію",
                     [this, folder](const QString &id) { emit moveRequested(folder, id); });
        }
    }
    // Adding folders does not depend on the selection: in the menu of the category, and
    // from the keyboard everywhere.
    if (!m_set.id.isEmpty()) {
        const bool inMenu = rows.size() == 1 && !rows.first()->parent();
        if (inMenu)
            sep();
        auto *a = new QAction("Додати теки...", owner);
        a->setObjectName("add");
        a->setProperty(kKeyOnly, !inMenu);   // not hidden: a hidden QAction is disabled
        setKeys(a, kAddKeys);
        connect(a, &QAction::triggered, this, [this]() {
            // Start next to the last folder added: its neighbours are the likely next ones.
            const QString start =
                m_set.sources.isEmpty()
                    ? QString()
                    : QFileInfo(QDir::cleanPath(m_set.sources.last())).absolutePath();
            const QStringList dirs = pickFolders(
                this, "Теки для категорії «" + m_set.name + "» (Ctrl або Shift - кілька тек)",
                start);
            if (!dirs.isEmpty())
                emit addRequested(dirs);
        });
        put(a);
    }
    return out;
}

QList<QTreeWidgetItem *> SourceTree::selectedRows() const
{
    QList<QTreeWidgetItem *> out;
    for (QTreeWidgetItemIterator it(m_tree, QTreeWidgetItemIterator::Selected); *it; ++it)
        out << *it;
    return out;
}

bool SourceTree::runCommand(const QStringList &ids)
{
    QWidget owner;   // never shown; takes the actions with it
    const QList<QAction *> actions = selectionActions(&owner);
    for (const QString &id : ids)
        for (QAction *a : actions)
            if (a->objectName() == id) {
                if (!a->isEnabled())
                    return false;
                a->trigger();
                return true;
            }
    return false;
}

bool SourceTree::isTreeKey(const QKeySequence &k) const
{
    if (k == kEscKey)   // Esc leaves a multi-selection; otherwise it is the window's
        return m_tree->selectedItems().size() > 1;
    if (k == kSelectAllKey || kMenuKeys.contains(k))
        return true;
    for (const QList<QKeySequence> *keys : {&kSyncKeys, &kCheckKeys, &kPauseKeys, &kOpenPcKeys,
                                            &kOpenDriveKeys, &kRemoveKeys, &kAddKeys})
        if (keys->contains(k))
            return true;
    return false;
}

bool SourceTree::runKey(const QKeySequence &k)
{
    if (!isTreeKey(k))
        return false;
    if (k == kSelectAllKey) {
        selectAllFolders();
        return true;
    }
    if (kMenuKeys.contains(k)) {
        showMenuAtCurrent();
        return true;
    }
    if (k == kEscKey) {
        const QList<QTreeWidgetItem *> rows = selectedRows();
        QTreeWidgetItem *cur = m_tree->currentItem() ? m_tree->currentItem() : rows.first();
        m_tree->setCurrentItem(cur, 0, kSelectOnly);
        return true;
    }
    // The command with this key for the selection; a disabled one does nothing.
    QWidget owner;
    const QList<QAction *> actions = selectionActions(&owner);
    for (QAction *a : actions)
        if (a->shortcuts().contains(k)) {
            if (a->isEnabled())
                a->trigger();
            break;
        }
    return true;
}

void SourceTree::selectAllFolders()
{
    QTreeWidgetItem *root = m_tree->topLevelItem(0);
    if (!root)
        return;
    QList<QTreeWidgetItem *> folders;
    for (int i = 0; i < root->childCount(); ++i)
        if (!sourceOf(root->child(i)).isEmpty())
            folders << root->child(i);
    if (folders.isEmpty())
        return;
    {
        const QSignalBlocker block(m_tree);   // one update of the buttons, not one per row
        QTreeWidgetItem *cur = m_tree->currentItem();
        if (!folders.contains(cur))
            m_tree->setCurrentItem(folders.first(), 0, QItemSelectionModel::NoUpdate);
        m_tree->clearSelection();
        for (QTreeWidgetItem *it : std::as_const(folders))
            it->setSelected(true);
    }
    updateButtons();
}

void SourceTree::showMenu(const QPoint &globalPos)
{
    auto *menu = new QMenu(m_tree);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    bool any = false;
    const QList<QAction *> actions = selectionActions(menu);
    for (QAction *a : actions) {
        if (a->property(kKeyOnly).toBool())
            continue;
        menu->addAction(a);
        any |= !a->isSeparator();
        if (a->objectName() == "sync")
            menu->setDefaultAction(a);
    }
    if (!any) {
        delete menu;
        return;
    }
    menu->popup(globalPos);
}

void SourceTree::showMenuAtCurrent()
{
    QTreeWidgetItem *it = m_tree->currentItem();
    if (!it) {
        const QList<QTreeWidgetItem *> rows = selectedRows();
        it = rows.isEmpty() ? m_tree->topLevelItem(0) : rows.first();
    }
    if (!it)
        return;
    // As a right click: a row outside the selection becomes the selection.
    if (it->isSelected())
        m_tree->setCurrentItem(it, 0, QItemSelectionModel::NoUpdate);
    else
        m_tree->setCurrentItem(it, 0, kSelectOnly);   // not extended by Shift of Shift+F10
    m_tree->scrollToItem(it);
    const QRect r = m_tree->visualItemRect(it);
    showMenu(m_tree->viewport()->mapToGlobal(
        QPoint(r.left() + m_tree->iconSize().width(), r.bottom())));
}

bool SourceTree::eventFilter(QObject *o, QEvent *e)
{
    if (o == m_watchedWindow.data() && o != m_tree) {
        if (e->type() == QEvent::WindowStateChange || e->type() == QEvent::Show
            || e->type() == QEvent::Hide)
            QTimer::singleShot(0, this, &SourceTree::updateSpin);   // once the state is set
        return QWidget::eventFilter(o, e);
    }
    if (o != m_tree)
        return QWidget::eventFilter(o, e);
    if (e->type() == QEvent::ContextMenu
        && static_cast<QContextMenuEvent *>(e)->reason() != QContextMenuEvent::Mouse) {
        showMenuAtCurrent();   // the menu key: at the current row, not at the mouse
        return true;
    }
    if (e->type() != QEvent::KeyPress && e->type() != QEvent::ShortcutOverride)
        return false;
    auto *ke = static_cast<QKeyEvent *>(e);
    Qt::KeyboardModifiers mods = ke->modifiers();
    mods.setFlag(Qt::KeypadModifier, false);
    QKeySequence k(QKeyCombination(mods, Qt::Key(ke->key())));
    // Ctrl+letter with another keyboard layout (Ukrainian): the letter of the key itself.
    const quint32 vk = ke->nativeVirtualKey();
    if (!isTreeKey(k) && (mods & Qt::ControlModifier) && vk >= 'A' && vk <= 'Z')
        k = QKeySequence(QKeyCombination(mods, Qt::Key(vk)));
    if (e->type() == QEvent::ShortcutOverride) {
        // Keys of the tree are not shortcuts of the window while it has focus.
        if (!isTreeKey(k))
            return false;
        e->accept();
        return true;
    }
    return runKey(k);
}

SourceTree::~SourceTree()
{
    // Folder counting in the background stops at the next entry (the pools wait for that).
    *m_driveToken = false;
    *m_pcToken = false;
    m_drivePool->clear();
    m_pcPool->clear();
    // No updates of the buttons from the tree while it goes.
    disconnect(m_tree, nullptr, this, nullptr);
}

void SourceTree::clear()
{
    cancelSizing(false);
    m_tree->clear();
    m_signature.clear();
    m_set = BackupSet();
    m_sourceDirs.clear();
    updateButtons();
    applyActivity(false);
}

void SourceTree::cancelSizing(bool driveOnly)
{
    *m_driveToken = false;
    m_driveToken = std::make_shared<std::atomic_bool>(true);
    if (!driveOnly) {
        *m_pcToken = false;
        m_pcToken = std::make_shared<std::atomic_bool>(true);
    }
    const qsizetype was = m_sizing.size();
    for (auto it = m_sizing.begin(); it != m_sizing.end();)
        it = !driveOnly || it->drive ? m_sizing.erase(it) : std::next(it);
    if (m_sizing.size() != was)
        emit sizingChanged();   // ended, or another folder is named now
}

void SourceTree::setDriveBusy(bool busy)
{
    if (busy == m_driveBusy)
        return;
    m_driveBusy = busy;
    if (busy) {
        cancelSizing(true);   // the drive is the engine's now
        showSizes();
    } else {
        startSizing();        // goes on with what was left
    }
}

void SourceTree::setCategory(const BackupSet &set, const QString &destRoot, bool driveConnected,
                             const QVector<marker::DriveCategory> &sharing,
                             const QVector<FolderGuard::Check> &checks)
{
    DiskView v = readDisk(set, destRoot, QString());
    if (driveConnected) {
        noteDisk("list(destRoot)");
        const QFileInfoList list = QDir(destRoot).entryInfoList(
            QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System,
            QDir::Name | QDir::DirsFirst | QDir::IgnoreCase);
        for (const QFileInfo &fi : list)
            v.onDrive.append({fi.fileName(), fi.absoluteFilePath(), fi.isDir(),
                              fi.isFile() ? fi.size() : 0});
        v.driveRead = true;
        v.sharing = sharing;
        v.checks = checks;
    }
    showCategory(set, destRoot, driveConnected, v);
}

void SourceTree::showCategory(const BackupSet &set, const QString &destRoot, bool driveConnected,
                              const DiskView &view)
{
    // What the view says about each source of set (it may be of an older version of set).
    const QStringList labels = set.sourceLabels();
    QVector<int> known(set.sources.size(), -1);   // index in view.sources
    for (int i = 0; i < set.sources.size(); ++i)
        known[i] = int(view.sources.indexOf(set.sources[i]));
    auto dirOf = [&](int i) { return known[i] >= 0 && view.sourceDirs.value(known[i]); };
    auto checkOf = [&](int i) {
        return driveConnected && known[i] >= 0 ? view.checks.value(known[i]) : FolderGuard::Check();
    };
    const bool listed = driveConnected && view.driveRead && view.destRoot == destRoot;
    const QVector<marker::DriveCategory> sharing =
        listed ? view.sharing : QVector<marker::DriveCategory>();
    const QVector<DiskView::Entry> onDrive = listed ? view.onDrive : QVector<DiskView::Entry>();

    // Rebuild only when something shown has changed, so opened branches stay open.
    QString sig = set.id + '|' + destRoot + '|' + (driveConnected ? "1" : "0") + '|'
                  + (listed ? "L" : "-") + '|' + set.excludes.join('/') + '|'
                  + set.keptFolders.join('/') + '|' + set.name;
    for (const DiskView::Entry &e : onDrive)
        if (!e.name.endsWith(".lstmp", Qt::CaseInsensitive))   // temps of a sync: not shown
            sig += '|' + e.name + (e.dir ? "/" : "") + QString::number(e.size);
    sig += '|' + set.adoptFolders.join('/');
    for (const marker::DriveCategory &c : sharing)
        sig += '|' + c.set.id + c.computerName + c.updated.toString(Qt::ISODate)
               + c.set.sourceLabels().join('/') + c.set.keptFolders.join('/');
    for (int i = 0; i < set.sources.size(); ++i) {
        const FolderGuard::Check c = checkOf(i);
        sig += '|' + set.sources[i] + '>' + labels[i] + (known[i] < 0 ? "?" : dirOf(i) ? "" : "!")
               + QString("%1%2").arg(int(c.state)).arg(c.owner);
    }
    m_sourceDirs.clear();
    for (int i = 0; i < set.sources.size(); ++i)
        m_sourceDirs.insert(set.sources[i], dirOf(i));
    if (sig == m_signature) {
        m_set = set;
        startSizing();   // recounts sizes older than kSizeMaxAgeSecs
        return;
    }
    const bool sameSet = m_set.id == set.id;
    if (!sameSet)
        cancelSizing(false);   // the walks of the category shown before stop
    QSet<QString> expanded;
    if (sameSet)
        for (QTreeWidgetItemIterator it(m_tree); *it; ++it)
            if ((*it)->isExpanded())
                expanded << (*it)->data(0, DriveRelRole).toString();
    const QString current = m_tree->currentItem()
                                ? m_tree->currentItem()->data(0, DriveRelRole).toString()
                                : QString();
    QStringList picked;
    for (const QTreeWidgetItem *it : selectedRows())
        picked << it->data(0, DriveRelRole).toString();

    m_signature = sig;
    m_set = set;
    m_destRoot = destRoot;
    m_connected = driveConnected;
    m_tree->clear();

    QStyle *st = style();
    auto *root = new QTreeWidgetItem(m_tree);
    root->setText(0, QDir::toNativeSeparators(destRoot));
    setBaseIcon(root, st->standardIcon(QStyle::SP_DriveHDIcon));
    QFont bold = root->font(0);
    bold.setWeight(QFont::DemiBold);
    root->setFont(0, bold);
    root->setText(1, set.sources.isEmpty() ? "тек ще немає - додайте теки з комп'ютера"
                                           : QString("категорія «%1»").arg(set.name));
    root->setForeground(1, theme::muted);
    root->setData(0, DriveRelRole, QString());
    root->setData(0, DriveDirRole, listed);

    // Who uses which subfolder of the category folder, besides this category.
    struct Owner {
        const marker::DriveCategory *cat;
        QString path;   // folder on that computer; empty for a kept copy
    };
    QHash<QString, Owner> owners;
    for (const marker::DriveCategory &c : sharing) {
        const QStringList l = c.set.sourceLabels();
        for (int i = 0; i < l.size(); ++i)
            owners.insert(l[i].toLower(), {&c, c.set.sources[i]});
        for (const QString &k : c.set.keptFolders)
            owners.insert(k.toLower(), {&c, QString()});
    }
    auto ownerText = [](const Owner &o) {
        const marker::DriveCategory &c = *o.cat;
        QString who;
        if (c.otherComputer())
            who = "комп'ютер «" + c.computerName + "»";
        else if (c.computerName.isEmpty())
            who = "категорія «" + c.set.name + "» (стара версія програми)";
        else
            who = "категорія «" + c.set.name + "», видалена з програми";
        return who + ": " + (o.path.isEmpty() ? QString("збережена копія")
                                              : QDir::toNativeSeparators(o.path));
    };
    auto ownerTip = [](const Owner &o) {
        const marker::DriveCategory &c = *o.cat;
        return QString("Категорія «%1»%2%3")
            .arg(c.set.name,
                 c.computerName.isEmpty() ? QString() : ", комп'ютер «" + c.computerName + "»",
                 c.updated.isValid() ? ", оновлено " + fmt::when(c.updated) : QString());
    };
    QSet<QString> mine;

    // Names on the drive (lower case) -> whether a folder.
    QHash<QString, bool> drive;
    for (const DiskView::Entry &e : onDrive)
        drive.insert(e.name.toLower(), e.dir);
    for (int i = 0; i < set.sources.size(); ++i) {
        const QString src = set.sources[i];
        const bool exists = dirOf(i);
        const bool missing = known[i] >= 0 && !exists;   // not read yet: no verdict
        auto *it = new QTreeWidgetItem(root);
        it->setText(0, labels[i]);
        setBaseIcon(it, st->standardIcon(QStyle::SP_DirIcon));
        it->setText(1, QDir::toNativeSeparators(src) + (missing ? "  - не знайдено" : QString()));
        if (missing)
            it->setForeground(1, theme::error);
        it->setData(0, PcDirRole, exists);
        it->setData(0, DriveDirRole, drive.value(labels[i].toLower(), false));
        it->setToolTip(1, QDir::toNativeSeparators(src));
        it->setData(0, PathRole, src);
        it->setData(0, DriveRelRole, labels[i]);
        it->setData(0, SrcRelRole, QString());
        it->setData(0, SourceRole, src);
        it->setChildIndicatorPolicy(exists ? QTreeWidgetItem::ShowIndicator
                                           : QTreeWidgetItem::DontShowIndicator);
        mine << labels[i].toLower();
        const FolderGuard::Check c = checkOf(i);
        it->setData(0, StateRole, int(c.state));
        if (c.blocks()) {
            it->setForeground(0, theme::error);
            it->setText(1, it->text(1) + "  - не синхронізується: підтеку «" + labels[i]
                               + "» на диску вже займає інше (" + c.owner + "). Виберіть рядок і "
                               + (c.canAdopt() ? "натисніть «Синхронізувати в наявну підтеку»"
                                               : "натисніть «Копіювати в окрему підтеку»"));
            it->setToolTip(0, FolderGuard::message(set, i, c));
            it->setToolTip(1, FolderGuard::message(set, i, c));
        } else if (c.state == FolderGuard::State::Adopted) {
            it->setForeground(0, theme::warn);
            it->setText(1, it->text(1) + "  - буде синхронізовано в наявну підтеку на диску");
        } else if (driveConnected && c.state == FolderGuard::State::New) {
            QFont f = it->font(0);
            f.setItalic(true);
            it->setFont(0, f);
            it->setToolTip(0, "Ще не скопійовано на диск");
        }
    }
    for (const QString &kept : set.keptFolders) {
        auto *it = new QTreeWidgetItem(root);
        it->setText(0, kept);
        setBaseIcon(it, st->standardIcon(QStyle::SP_DirClosedIcon));
        it->setText(1, "збережена копія - тека вже не в категорії і не синхронізується");
        it->setForeground(0, theme::muted);
        it->setForeground(1, theme::muted);
        it->setData(0, DriveRelRole, kept);
        it->setData(0, KeptRole, true);
        it->setData(0, DriveDirRole, drive.value(kept.toLower(), false));
        it->setChildIndicatorPolicy(QTreeWidgetItem::DontShowIndicator);
        it->setData(0, SizeRootRole, QDir(destRoot).filePath(kept));
        mine << kept.toLower();
    }

    // Everything else in the category folder on the drive.
    int files = 0;
    qint64 restBytes = 0;
    for (const DiskView::Entry &fi : onDrive) {
        const QString name = fi.name;
        if (mine.contains(name.toLower()) || name.endsWith(".lstmp", Qt::CaseInsensitive))
            continue;
        if (!fi.dir && ++files > 50) {
            restBytes += fi.size;
            continue;
        }
        auto *it = new QTreeWidgetItem(root);
        it->setText(0, name);
        it->setData(0, DriveRelRole, name);
        it->setData(0, DriveDirRole, fi.dir);
        it->setChildIndicatorPolicy(QTreeWidgetItem::DontShowIndicator);
        QColor color = theme::warn;
        if (fi.dir) {
            setBaseIcon(it, st->standardIcon(QStyle::SP_DirIcon));
            it->setData(0, SizeRootRole, fi.path);
            const auto o = owners.constFind(name.toLower());
            if (isServiceFolder(name)) {
                // The program's own: never moved, linked, removed or selected with Ctrl+A.
                it->setText(1, name.compare(versionsFolderName(), Qt::CaseInsensitive) == 0
                                   ? "попередні версії змінених файлів (страховка)"
                                   : "файли, видалені з тек категорії (страховка)");
                it->setData(0, DriveKindRole, DeletedFiles);
                color = theme::muted;
            } else if (o != owners.cend()) {
                it->setText(1, ownerText(*o));
                it->setToolTip(1, ownerTip(*o));
                it->setData(0, DriveKindRole,
                            o->cat->otherComputer() ? OtherComputer : OtherCategory);
                color = o->cat->otherComputer() ? theme::other : theme::muted;
            } else {
                it->setText(1, "не синхронізується: скопійовано вручну або іншою програмою. "
                               "«Прив'язати до теки на комп'ютері» - синхронізувати сюди");
                it->setData(0, DriveKindRole, ByHand);
            }
        } else {
            setBaseIcon(it, st->standardIcon(QStyle::SP_FileIcon));
            it->setText(1, "файл не синхронізується: скопійовано вручну");
            it->setText(SizeCol, megabytes(fi.size));
            it->setTextAlignment(SizeCol, Qt::AlignRight | Qt::AlignVCenter);
        }
        for (int col : {int(NameCol), int(PathCol), int(SizeCol)})
            it->setForeground(col, color);
    }
    if (files > 50) {
        auto *it = new QTreeWidgetItem(root);
        it->setText(0, QString("ще %1").arg(fmt::files(files - 50)));
        it->setText(1, "файли не синхронізуються: скопійовано вручну");
        it->setText(SizeCol, megabytes(restBytes));
        it->setTextAlignment(SizeCol, Qt::AlignRight | Qt::AlignVCenter);
        for (int col : {int(NameCol), int(PathCol), int(SizeCol)})
            it->setForeground(col, theme::warn);
    }
    root->setExpanded(true);

    // Restore opened branches; their children are listed on expanding.
    if (sameSet) {
        for (int depth = 0; depth < 16; ++depth) {
            QList<QTreeWidgetItem *> toOpen;
            for (QTreeWidgetItemIterator it(m_tree); *it; ++it)
                if (!(*it)->isExpanded() && (*it)->childIndicatorPolicy() == QTreeWidgetItem::ShowIndicator
                    && expanded.contains((*it)->data(0, DriveRelRole).toString()))
                    toOpen << *it;
            if (toOpen.isEmpty())
                break;
            for (QTreeWidgetItem *it : std::as_const(toOpen))
                it->setExpanded(true);
        }
        // The current row and the selection as they were.
        for (QTreeWidgetItemIterator it(m_tree); *it; ++it)
            if ((*it)->data(0, DriveRelRole).toString() == current) {
                m_tree->setCurrentItem(*it, 0, QItemSelectionModel::NoUpdate);
                break;
            }
        for (QTreeWidgetItemIterator it(m_tree); *it; ++it)
            if (picked.contains((*it)->data(0, DriveRelRole).toString()))
                (*it)->setSelected(true);
    }
    updateButtons();
    updateTreeMinimum();   // rows as the look draws them, now that there are some
    startSizing();
    applyActivity(true);
}

QStringList SourceTree::syncableSources(const QList<QTreeWidgetItem *> &rows) const
{
    QStringList out;
    for (const QTreeWidgetItem *it : rows) {
        if (!it->parent() || it->parent()->parent())
            continue;   // only folders of the category, not their subfolders
        const QString src = sourceOf(it);
        FolderGuard::Check chk;
        chk.state = FolderGuard::State(it->data(0, StateRole).toInt());
        if (!src.isEmpty() && sourceDir(src) && !chk.blocks() && !out.contains(src)
            && !(m_pending && m_pending(src)))
            out << src;
    }
    return out;
}

void SourceTree::setActivity(const SetState &state, bool paused)
{
    m_activity = state;
    m_paused = paused;
    applyActivity(false);
}

QIcon SourceTree::composeIcon(const QIcon &base, int mark)
{
    // A turning mark has a frame per angle (360 / 24 = 15 of them): each is drawn once.
    const bool spinning = activity::spins(activity::Mark(mark));
    const qreal dpr = m_tree->devicePixelRatioF();
    const QString key = QString("%1/%2/%3/%4")
                            .arg(base.cacheKey())
                            .arg(mark)
                            .arg(spinning ? m_angle : 0)
                            .arg(dpr);
    const auto hit = m_iconCache.constFind(key);
    if (hit != m_iconCache.constEnd())
        return *hit;
    QPixmap pm(QSize(kMark + kGap + 16, 16) * dpr);
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);
    {
        QPainter p(&pm);
        activity::paint(&p, QRectF(0, 0, kMark, kMark), activity::Mark(mark), m_angle);
        base.paint(&p, QRect(kMark + kGap, 0, 16, 16));
    }
    const QIcon icon(pm);
    m_iconCache.insert(key, icon);
    return icon;
}

void SourceTree::setBaseIcon(QTreeWidgetItem *item, const QIcon &base)
{
    item->setData(0, BaseIconRole, base);
    item->setIcon(0, composeIcon(base, item->data(0, MarkRole).toInt()));
}

int SourceTree::markOf(const QTreeWidgetItem *item) const
{
    const SetState &st = m_activity;
    const bool root = !item->parent();
    if (!root && (item->parent()->parent() || item->data(0, SourceRole).toString().isEmpty()))
        return activity::None;   // marks only on the category folder and its folders
    const QString folder = item->data(0, DriveRelRole).toString();
    const activity::Mark now = activity::ofState(st, m_paused);
    const bool queued = st.queued.contains(folder, Qt::CaseInsensitive);
    const bool folderPaused = !root && st.pausedFolders.contains(folder, Qt::CaseInsensitive);
    if (now == activity::Queued)
        return root || queued ? activity::Queued
               : folderPaused ? activity::Paused
                              : activity::None;
    if (now != activity::None) {
        if (root)
            return now;
        if (!st.folder.isEmpty() && folder.compare(st.folder, Qt::CaseInsensitive) == 0)
            return now;
        // A stage about the whole run (comparing, saving the list of files of the copy): at
        // every folder of the run, not only at the category row (maybe scrolled away).
        if ((now == activity::Finish || now == activity::Compare) && st.folder.isEmpty()
            && st.runFolders.contains(folder, Qt::CaseInsensitive))
            return now;
        if (folderPaused)
            return activity::Paused;
        if (st.waiting.contains(folder, Qt::CaseInsensitive))
            return activity::Waiting;
        return queued ? activity::Queued : activity::None;
    }
    if (folderPaused)
        return activity::Paused;
    if (queued)
        return activity::Queued;
    if (root) {
        if (!st.folderErrors.isEmpty())
            return activity::Error;
        return st.folderDone.isEmpty() ? activity::None : activity::Done;
    }
    if (st.folderErrors.value(folder.toLower()) > 0)
        return activity::Error;
    if (st.folderDone.contains(folder, Qt::CaseInsensitive))
        return activity::Done;
    return activity::None;
}

void SourceTree::applyActivity(bool force)
{
    if (m_set.id.isEmpty() || !m_tree->topLevelItemCount()) {
        m_spinning = false;
        updateSpin();
        return;
    }
    bool spinning = false;
    QTreeWidgetItem *root = m_tree->topLevelItem(0);
    QList<QTreeWidgetItem *> items{root};
    for (int i = 0; i < root->childCount(); ++i)
        items << root->child(i);
    for (QTreeWidgetItem *it : std::as_const(items)) {
        const int mark = markOf(it);
        const bool spins = activity::spins(activity::Mark(mark));
        spinning |= spins;
        if (!force && !spins && it->data(0, MarkRole).toInt() == mark)
            continue;
        if (!it->data(0, BaseTipRole).isValid())
            it->setData(0, BaseTipRole, it->toolTip(0));
        const QString baseTip = it->data(0, BaseTipRole).toString();
        // A folder of the category: "на паузі" next to its path.
        if (it->parent() && !sourceOf(it).isEmpty()) {
            if (!it->data(0, PathTextRole).isValid())
                it->setData(0, PathTextRole, it->text(1));
            const QString path = it->data(0, PathTextRole).toString();
            const bool paused =
                m_activity.pausedFolders.contains(it->data(0, DriveRelRole).toString(),
                                                  Qt::CaseInsensitive);
            const QString want = paused ? path + "  - на паузі" : path;
            if (it->text(1) != want)
                it->setText(1, want);
        }
        if (it->data(0, MarkRole).toInt() != mark || force) {
            QString tip = activity::text(activity::Mark(mark));
            // The last result is of a sync or of a verification of the copy.
            const bool verified = resultKindOf(it) == SetState::VerifyResult;
            const QString last = verified ? "Остання перевірка копії" : "Остання синхронізація";
            if (mark == activity::Error) {
                const int n = m_activity.folderErrors.value(
                    it->parent() ? it->data(0, DriveRelRole).toString().toLower() : QString());
                int total = 0;
                for (int v : std::as_const(m_activity.folderErrors))
                    total += v;
                tip = QString("%1: %2 - %3. Звіт - у контекстному меню.")
                          .arg(last, verified ? "проблем" : "помилок")
                          .arg(it->parent() ? n : total);
            } else if (mark == activity::Paused && m_activity.phase == SetState::Idle) {
                tip = it->parent() ? "На паузі: тека не синхронізується, доки її не продовжать "
                                     "(контекстне меню)"
                                   : "Категорію призупинено: «Продовжити» - кнопка внизу, на "
                                     "місці «Синхронізувати», або контекстне меню";
            } else if (mark == activity::Waiting && m_activity.idleWait
                       && (!it->parent() || m_activity.folder.compare(
                                                it->data(0, DriveRelRole).toString(),
                                                Qt::CaseInsensitive) == 0)) {
                tip = QString("Фонова перевірка змін «%1» чекає, поки комп'ютер звільниться")
                          .arg(m_set.name);
            } else if (!tip.isEmpty() && activity::spins(activity::Mark(mark))) {
                // What runs and where: the category, the folder or the folders of the run.
                tip = "Зараз: " + activity::stageText(m_activity, activity::Mark(mark)) + " - "
                      + activity::where(m_set.name,
                                        it->parent() ? it->data(0, DriveRelRole).toString()
                                                     : m_activity.folder,
                                        m_activity.runFolders);
            } else if (!tip.isEmpty()) {
                tip = "Зараз: " + tip;
                if (mark == activity::Done)
                    tip = last + (verified ? ": без проблем" : ": без помилок");
            }
            it->setToolTip(0, tip.isEmpty() ? baseTip
                                            : baseTip.isEmpty() ? tip : tip + "\n" + baseTip);
            // The same for screen readers: the tooltip is out of reach of the keyboard.
            it->setData(0, Qt::AccessibleDescriptionRole, it->toolTip(0));
        }
        it->setData(0, MarkRole, mark);
        it->setIcon(0, composeIcon(it->data(0, BaseIconRole).value<QIcon>(), mark));
    }
    m_spinning = spinning;
    updateSpin();
}

void SourceTree::updateSpin()
{
    // Hidden (the tray), minimised or not shown yet: nothing turns and nothing is drawn.
    const QWidget *w = window();
    const bool seen = isVisible() && w && !w->isMinimized();
    if (m_spinning && seen) {
        if (!m_spin->isActive())
            m_spin->start();
    } else {
        m_spin->stop();
    }
}

void SourceTree::fillChildren(QTreeWidgetItem *item)
{
    if (!item->parent() || item->data(0, FilledRole).toBool())
        return;
    item->setData(0, FilledRole, true);
    const QString path = pathOf(item);
    const QString srcRel = item->data(0, SrcRelRole).toString();
    const QString driveRel = item->data(0, DriveRelRole).toString();
    const ExcludeMatcher ex(m_set.excludes);
    QApplication::setOverrideCursor(Qt::WaitCursor);
    noteDisk("list(pc folder)");   // a folder on this computer, opened by the user
    const QFileInfoList dirs = QDir(path).entryInfoList(
        QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System, QDir::Name | QDir::IgnoreCase);
    QStyle *st = style();
    for (const QFileInfo &fi : dirs) {
        if (fi.isSymbolicLink() || fi.isJunction())
            continue;
        const QString name = fi.fileName();
        const QString rel = srcRel.isEmpty() ? name : srcRel + '/' + name;
        const bool skipped = ex.excluded(name, rel);
        auto *it = new QTreeWidgetItem(item);
        it->setText(0, name);
        setBaseIcon(it, st->standardIcon(QStyle::SP_DirIcon));
        it->setText(1, QDir::toNativeSeparators(fi.absoluteFilePath())
                           + (skipped ? "  - не копіюється (виняток)" : QString()));
        it->setToolTip(1, QDir::toNativeSeparators(fi.absoluteFilePath()));
        it->setData(0, PathRole, fi.absoluteFilePath());
        it->setData(0, DriveRelRole, driveRel + '/' + name);
        it->setData(0, SrcRelRole, rel);
        it->setData(0, SourceRole, item->data(0, SourceRole));
        it->setData(0, ExcludedRole, skipped);
        it->setData(0, PcDirRole, true);   // just listed; its copy on the drive: not known
        showSize(it);
        if (skipped) {
            it->setForeground(0, theme::muted);
            it->setForeground(1, theme::muted);
            it->setForeground(SizeCol, theme::muted);
            it->setChildIndicatorPolicy(QTreeWidgetItem::DontShowIndicator);
        } else {
            it->setChildIndicatorPolicy(QTreeWidgetItem::ShowIndicator);
        }
    }
    if (item->childCount() == 0)
        item->setChildIndicatorPolicy(QTreeWidgetItem::DontShowIndicator);
    QApplication::restoreOverrideCursor();
}

void SourceTree::showEvent(QShowEvent *e)
{
    QWidget::showEvent(e);
    // Minimising the window stops the rotor too: its window tells.
    if (window() != m_watchedWindow) {
        if (m_watchedWindow)
            m_watchedWindow->removeEventFilter(this);
        m_watchedWindow = window();
        if (m_watchedWindow)
            m_watchedWindow->installEventFilter(this);
    }
    updateTreeMinimum();
    startSizing();
    updateSpin();
}

void SourceTree::hideEvent(QHideEvent *e)
{
    QWidget::hideEvent(e);
    updateSpin();
}

void SourceTree::updateTreeMinimum()
{
    // The header, four rows (as the look draws them) and a horizontal scroll bar, at least.
    const int row = std::max({m_tree->sizeHintForRow(0), m_tree->fontMetrics().height() + 4,
                          m_tree->iconSize().height() + 4});
    const int bar = m_tree->style()->pixelMetric(QStyle::PM_ScrollBarExtent, nullptr, m_tree);
    const int h = m_tree->header()->sizeHint().height() + 4 * row + bar
                  + 2 * m_tree->frameWidth() + 8;
    m_tree->setMinimumHeight(qMax(150, h));
}

void SourceTree::startSizing()
{
    showSizes();
    // Count only while the window is open, not in the tray.
    if (!isVisible())
        return;
    const QDateTime now = QDateTime::currentDateTime();
    // Own folders are counted with the excludes, folders of others on the drive in full;
    // those only while the engine leaves the drive alone. Only folders known to be there.
    QVector<QPair<QString, bool>> roots;
    for (const QString &src : std::as_const(m_set.sources))
        if (sourceDir(src))
            roots.append({src, true});
    if (!m_driveBusy)
        for (QTreeWidgetItemIterator it(m_tree); *it; ++it)
            if (!(*it)->data(0, SizeRootRole).toString().isEmpty() && driveDir(*it))
                roots.append({(*it)->data(0, SizeRootRole).toString(), false});
    const QStringList labels = m_set.sourceLabels();
    for (const auto &r : std::as_const(roots)) {
        const QString src = r.first;
        const bool onPc = r.second;
        const QString exSig = onPc ? m_set.excludes.join('\n') : kDriveSig;
        const QStringList excludes = onPc ? m_set.excludes : QStringList();
        const QString key = dirKey(src);
        const QString job = key + '\n' + exSig;
        const auto cached = m_sizes.constFind(key);
        const bool fresh = cached != m_sizes.cend() && cached->excludesSig == exSig
                           && cached->at.secsTo(now) < kSizeMaxAgeSecs;
        if (fresh || m_sizing.contains(job))
            continue;
        const qsizetype si = onPc ? m_set.sources.indexOf(src) : -1;
        const QString label = si >= 0 ? labels.value(si) : QString();
        const bool first = m_sizing.isEmpty();
        const std::shared_ptr<std::atomic_bool> token = onPc ? m_pcToken : m_driveToken;
        m_sizing.insert(job, {m_set.name, label.isEmpty() ? QFileInfo(src).fileName() : label,
                              ++m_sizingSeq, !onPc, token});
        if (first)
            emit sizingChanged();
        QPointer<SourceTree> self(this);
        (onPc ? m_pcPool : m_drivePool)->start([self, token, src, key, job, exSig, excludes]() {
            if (!*token)
                return;   // its category is not shown any more
            SourceSizes res;
            res.excludesSig = exSig;
            const ExcludeMatcher ex(excludes);
            folderSize(QDir::cleanPath(src), &ex, *token, res.dirs);
            if (!*token)
                return;
            res.at = QDateTime::currentDateTime();
            QMetaObject::invokeMethod(qApp, [self, token, key, job, res]() {
                // Stopped meanwhile (on this thread): its result may be cut short.
                if (!self || !*token)
                    return;
                const auto j = self->m_sizing.constFind(job);
                if (j == self->m_sizing.cend() || j->token != token)
                    return;
                self->m_sizing.remove(job);
                self->m_sizes.insert(key, res);
                self->showSizes();
                emit self->sizingChanged();
            }, Qt::QueuedConnection);
        });
    }
    showSizes();
}

QString SourceTree::sizingCategory() const
{
    // Every walk listed is of the category shown (the others were stopped).
    return m_sizing.isEmpty() ? QString() : m_set.name;
}

QString SourceTree::sizingFolder() const
{
    const SizingJob *first = nullptr;
    for (const SizingJob &j : m_sizing)
        if (!first || j.seq < first->seq)
            first = &j;
    return first ? first->folder : QString();
}

bool SourceTree::revealFolder(const QString &folder)
{
    if (folder.isEmpty() || !m_tree->topLevelItemCount())
        return false;
    QTreeWidgetItem *root = m_tree->topLevelItem(0);
    for (int i = 0; i < root->childCount(); ++i) {
        QTreeWidgetItem *it = root->child(i);
        if (it->data(0, DriveRelRole).toString().compare(folder, Qt::CaseInsensitive) == 0) {
            root->setExpanded(true);
            m_tree->setCurrentItem(it);
            m_tree->scrollToItem(it);
            return true;
        }
    }
    return false;
}

void SourceTree::showSizes()
{
    for (QTreeWidgetItemIterator it(m_tree); *it; ++it)
        showSize(*it);
}

void SourceTree::showSize(QTreeWidgetItem *item)
{
    QString exSig = m_set.excludes.join('\n');
    auto sizeOf = [&](const QString &src, const QString &path, bool *pending) -> qint64 {
        const auto s = m_sizes.constFind(dirKey(src));
        if (s != m_sizes.cend() && s->excludesSig == exSig && s->dirs.contains(dirKey(path)))
            return s->dirs.value(dirKey(path));
        *pending = m_sizing.contains(dirKey(src) + '\n' + exSig);
        return -1;
    };
    qint64 bytes = 0;
    bool pending = false;
    if (!item->parent()) {
        // The category: everything it copies.
        for (const QString &src : std::as_const(m_set.sources)) {
            if (!sourceDir(src))
                continue;
            bool p = false;
            const qint64 b = sizeOf(src, src, &p);
            if (b < 0) {
                bytes = -1;
                pending |= p;
                break;
            }
            bytes += b;
        }
    } else if (!item->data(0, SizeRootRole).toString().isEmpty()) {
        exSig = kDriveSig;
        const QString r = item->data(0, SizeRootRole).toString();
        bytes = sizeOf(r, r, &pending);
    } else if (!sourceOf(item).isEmpty()) {
        bytes = sizeOf(sourceOf(item), pathOf(item), &pending);
    } else {
        return;   // files and notes on the drive keep the size they were given
    }
    item->setTextAlignment(SizeCol, Qt::AlignRight | Qt::AlignVCenter);
    if (bytes >= 0) {
        item->setText(SizeCol, megabytes(bytes));
        item->setToolTip(SizeCol, fmt::size(bytes)
                                      + (item->data(0, ExcludedRole).toBool()
                                             ? " - не копіюється"
                                             : QString()));
    } else {
        item->setText(SizeCol, pending ? "рахую..." : QString());
        item->setToolTip(SizeCol, QString());
    }
}

void SourceTree::updateButtons()
{
    // The buttons are commands of the menu for the selection: same state.
    QWidget owner;
    const QList<QTreeWidgetItem *> rows = selectedRows();
    const QList<QAction *> actions = actionsFor(rows, m_tree->currentItem(), &owner);
    auto find = [&actions](const QString &id) -> QAction * {
        for (QAction *a : actions)
            if (a->objectName() == id)
                return a;
        return nullptr;
    };
    auto enabled = [&find](const QStringList &ids) {
        for (const QString &id : ids)
            if (QAction *a = find(id))
                return a->isEnabled();
        return false;
    };
    m_add->setEnabled(enabled({"add"}));
    m_remove->setEnabled(enabled({"remove"}));
    m_open->setEnabled(enabled({"openPc", "openDrive"}));

    // What makes a folder that is not synced as it is go: adopt, separate or link.
    QTreeWidgetItem *it = rows.size() == 1 ? rows.first()
                          : rows.isEmpty() ? m_tree->currentItem()
                                           : nullptr;
    QString action;
    m_actionId.clear();
    if (it && it->parent() && !it->parent()->parent()) {
        FolderGuard::Check chk;
        chk.state = FolderGuard::State(it->data(0, StateRole).toInt());
        const int kind = it->data(0, DriveKindRole).toInt();
        if (!sourceOf(it).isEmpty() && chk.blocks()) {
            action = chk.canAdopt() ? "Синхронізувати в наявну підтеку..."
                                    : "Копіювати в окрему підтеку";
            m_actionId = chk.canAdopt() ? "adopt" : "separate";
        } else if (kind == ByHand || kind == OtherCategory) {
            action = "Прив'язати до теки на комп'ютері...";
            m_actionId = "link";
        }
    }
    if (!find(m_actionId))
        action.clear();
    m_action->setText(action);
    m_action->setVisible(!action.isEmpty());
}

void SourceTree::linkToComputer(const QString &folder)
{
    const QStringList picked = pickFolders(
        this, QString("Тека на комп'ютері, з якої синхронізувати «%1»").arg(folder));
    if (picked.size() > 1)
        QMessageBox::information(this, m_set.name, "Оберіть одну теку: до підтеки на диску "
                                                   "прив'язується лише одна тека комп'ютера.");
    else if (picked.size() == 1)
        emit linkRequested(folder, picked.first());
}

QString SourceTree::openPathOf(const QTreeWidgetItem *item, bool preferDrive) const
{
    if (!item)
        return {};
    // The category itself and folders that are only on the drive open on the drive.
    if (preferDrive || !item->parent() || pathOf(item).isEmpty())
        return drivePathOf(item);
    return pathOf(item);
}

bool SourceTree::pcDir(const QTreeWidgetItem *item) const
{
    return item && item->data(0, PcDirRole).toBool();
}

bool SourceTree::driveDir(const QTreeWidgetItem *item) const
{
    if (!item || !m_connected)
        return false;
    const QVariant v = item->data(0, DriveDirRole);
    if (v.isValid())
        return v.toBool();
    // A subfolder opened on this computer: its copy is not looked at; there may be one when
    // its folder of the category has one (openFolder looks before opening).
    for (const QTreeWidgetItem *up = item->parent(); up; up = up->parent())
        if (up->data(0, DriveDirRole).isValid())
            return up->data(0, DriveDirRole).toBool();
    return false;
}

bool SourceTree::sourceDir(const QString &source) const
{
    return m_sourceDirs.value(source, false);
}

void SourceTree::openFolder(const QString &path)
{
    if (path.isEmpty())
        return;
    // The folder is looked at in a worker: the drive may be slow or asleep.
    QPointer<SourceTree> self(this);
    QThreadPool::globalInstance()->start([self, path]() {
        noteDisk("isDir(open)");
        const bool dir = QFileInfo(path).isDir();
        QMetaObject::invokeMethod(qApp, [self, path, dir]() {
            if (dir)
                QDesktopServices::openUrl(QUrl::fromLocalFile(path));
            else if (self)
                QMessageBox::information(self, self->m_set.name,
                                         "Теки «" + QDir::toNativeSeparators(path)
                                             + "» немає (або диск недоступний).");
        }, Qt::QueuedConnection);
    });
}

QString SourceTree::pathOf(const QTreeWidgetItem *item) const
{
    return item ? item->data(0, PathRole).toString() : QString();
}

QString SourceTree::drivePathOf(const QTreeWidgetItem *item) const
{
    if (!item || !m_connected)
        return {};
    const QString rel = item->data(0, DriveRelRole).toString();
    return rel.isEmpty() ? m_destRoot : QDir(m_destRoot).filePath(rel);
}

QString SourceTree::sourceOf(const QTreeWidgetItem *item) const
{
    return item ? item->data(0, SourceRole).toString() : QString();
}

bool SourceTree::isPausedSource(const QString &source) const
{
    const int i = m_set.sources.indexOf(source);
    return i >= 0
           && m_activity.pausedFolders.contains(m_set.sourceLabels().value(i), Qt::CaseInsensitive);
}

int SourceTree::resultKindOf(const QTreeWidgetItem *item) const
{
    const int category = m_activity.markKind.value(QString(), SetState::SyncResult);
    if (!item || !item->parent())
        return category;
    return m_activity.markKind.value(item->data(0, DriveRelRole).toString().toLower(), category);
}

void SourceTree::dragEnterEvent(QDragEnterEvent *e)
{
    if (!m_set.id.isEmpty() && e->mimeData()->hasUrls())
        e->acceptProposedAction();
}

void SourceTree::dropEvent(QDropEvent *e)
{
    QStringList dirs;
    for (const QUrl &u : e->mimeData()->urls())
        if (u.isLocalFile() && QFileInfo(u.toLocalFile()).isDir())
            dirs << u.toLocalFile();
    if (!dirs.isEmpty()) {
        e->acceptProposedAction();
        emit addRequested(dirs);
    }
}
