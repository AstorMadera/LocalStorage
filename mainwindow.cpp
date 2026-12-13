/*
 * LocalStorage - project folders backup to an external drive
 * File:    mainwindow.cpp
 * Author:  Astor
 * Created: 04.12.2026   Version: 1.1   Modified: 04.12.2026
 */
#include "mainwindow.h"
#include "appversion.h"
#include "busyindicator.h"
#include "controller.h"
#include "drivesdialog.h"
#include "firstrun.h"
#include "engine.h"
#include "folderactions.h"
#include "format.h"
#include "history.h"
#include "historydialog.h"
#include "platform.h"
#include "progresspanel.h"
#include "restoredialog.h"
#include "scheduleedit.h"
#include "setlistmodel.h"
#include "settingsdialog.h"
#include "sourcetree.h"
#include "syncflow.h"
#include "theme.h"

#include <QApplication>
#include <QCloseEvent>
#include <QDialog>
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QListView>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QSplitter>
#include <QStackedWidget>
#include <QStatusBar>
#include <QThreadPool>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

MainWindow::MainWindow(Controller *c, QWidget *parent)
    : QMainWindow(parent), m_c(c), m_actions(new CategoryActions(c, this)),
      m_sync(new SyncFlow(c, this))
{
    setWindowTitle("LocalStorage " + appver::version() + " - резервне копіювання");
    setWindowIcon(theme::appIcon());
    setAcceptDrops(true);
    resize(980, 620);
    // The details follow the controller at most four times a second: a background check sends
    // stateChanged per folder. The disks are read for the tree one read at a time, not here.
    m_detailsTimer = new QTimer(this);
    m_detailsTimer->setSingleShot(true);
    m_detailsTimer->setInterval(250);
    connect(m_detailsTimer, &QTimer::timeout, this, &MainWindow::updateDetails);
    m_diskPool = new QThreadPool(this);
    m_diskPool->setMaxThreadCount(1);
    buildUi();
    buildTray();

    auto showMessage = [this](const QString &text, int msec) {
        statusBar()->showMessage(text, msec);
    };
    connect(m_actions, &CategoryActions::message, this, showMessage);
    connect(m_actions, &CategoryActions::selectRequested, this, &MainWindow::select);
    connect(m_sync, &SyncFlow::message, this, showMessage);
    connect(m_sync, &SyncFlow::notify, this, &MainWindow::notify);
    connect(m_sync, &SyncFlow::showRequested, this, &MainWindow::showFromTray);
    connect(m_sync, &SyncFlow::changed, this, &MainWindow::scheduleDetails);
    connect(m_sync, &SyncFlow::reportReady, this, [this](const QString &id) {
        m_reportSetId = id;
        m_reportAt = QDateTime::currentDateTime();
    });

    connect(m_c, &Controller::setsChanged, this, [this]() {
        const QString keep = currentId();
        m_model->reload();
        // An edit may have changed what is on the drive (adopt, separate, link, removed):
        // the tree is built and read again (once).
        m_treeKey.clear();
        select(keep.isEmpty() || !m_c->set(keep)
                   ? (m_c->sets().isEmpty() ? QString() : m_c->sets().first().id)
                   : keep);
        updateTray();
    });
    connect(m_c, &Controller::stateChanged, this, [this](const QString &id) {
        m_model->refreshRow(id);
        m_progress->update(id);
        if (id == currentId())
            scheduleDetails();
        updateTray();
    });
    connect(m_c, &Controller::progressChanged, this, [this](const QString &id) {
        m_progress->update(id);
        m_model->refreshRow(id);
        if (id == currentId()) {
            const StatusView sv = statusOf(m_c, *m_c->set(id));
            m_status->setText(sv.text);
            m_status->setStyleSheet("color: " + theme::colorCss(sv.color));
            const SetState st = m_c->state(id);
            m_tree->setActivity(st, st.paused);
        }
    });
    connect(m_c, &Controller::drivesChanged, this, [this]() {
        updateStatusBar();
        m_model->reload();
        refreshTree(true);
        scheduleDetails();
    });
    // Whether the engine works on the drive of the category shown: its folder sizes there wait.
    connect(m_c, &Controller::busyChanged, this, [this]() {
        if (const BackupSet *s = m_c->set(currentId()))
            m_tree->setDriveBusy(busyOnDrive(*s));
    });
    connect(m_c, &Controller::planReady, m_sync, &SyncFlow::onPlanReady);
    connect(m_c, &Controller::runFinished, this, &MainWindow::onRunFinished);
    connect(m_c, &Controller::notify, this, &MainWindow::notify);
    connect(m_c, &Controller::folderMoved, this, &MainWindow::onFolderMoved);
    connect(m_c, &Controller::repaired, m_sync, &SyncFlow::onRepaired);
    connect(m_c, &Controller::repaired, this,
            [this](const QString &id, const Verifier::RepairResult &r) {
                const BackupSet *s = m_c->set(id);
                noteResult(busymap::repairResult(s ? s->name : QString(), r.error), id, {});
                refreshTree(true);
            });

    // The activity indicator follows the controller (activityChanged is coalesced) and the
    // folder sizes the tree counts; while bytes are copied, a timer keeps the speed fresh.
    m_busyClock.start();
    m_busyTimer = new QTimer(this);
    m_busyTimer->setInterval(1000);
    connect(m_busyTimer, &QTimer::timeout, this, &MainWindow::updateBusy);
    m_resultTimer = new QTimer(this);
    m_resultTimer->setSingleShot(true);
    connect(m_resultTimer, &QTimer::timeout, this, &MainWindow::updateBusy);
    connect(m_c, &Controller::activityChanged, this, &MainWindow::updateBusy);
    connect(m_tree, &SourceTree::sizingChanged, this, &MainWindow::updateBusy);
    connect(m_busy, &BusyIndicator::clicked, this, &MainWindow::revealActivity);

    // Times in the details; the tree reads the disks again (in its worker).
    auto *minute = new QTimer(this);
    connect(minute, &QTimer::timeout, this, [this]() {
        refreshTree(true);
        scheduleDetails();
    });
    minute->start(60 * 1000);

    m_model->reload();
    if (!m_c->sets().isEmpty())
        select(m_c->sets().first().id);
    updateDetails();
    updateStatusBar();
    updateTray();
    updateBusy();
    // A native window also when started hidden (--minimized): Windows sends the end of the
    // session only to windows (nativeEvent, endSession).
    winId();
}

MainWindow::~MainWindow()
{
    // A read not started yet is dropped; the one running ends (the pool waits for it).
    m_diskPool->clear();
}

// Why a check of changes the user asked for runs (shown while it runs).
static const char *const kAskedCheck = "ви попросили перевірити";
// The eject button, and the title of its messages.
static const char *const kEjectTitle = "Безпечно вийняти диск";

namespace {
// The scroll area of the category details: vertical scrolling only. As wide as the details
// need at least (the window keeps the minimum width it had), but low: the rest scrolls.
// QScrollArea sizes the details by their height for width, so wrapped labels get their room.
class DetailsScroll : public QScrollArea
{
public:
    QSize minimumSizeHint() const override
    {
        const QSize w = widget() ? widget()->minimumSizeHint() : QSize(0, 0);
        const int bar = style()->pixelMetric(QStyle::PM_ScrollBarExtent, nullptr, this);
        return {w.width() + bar + 2 * frameWidth(), qMin(w.height(), 200)};
    }

protected:
    bool eventFilter(QObject *o, QEvent *e) override
    {
        // The details changed what they need (another category, longer texts): the window's
        // layout asks again (QScrollArea alone keeps its first answer).
        if (o == widget() && e->type() == QEvent::LayoutRequest)
            updateGeometry();
        return QScrollArea::eventFilter(o, e);
    }
};
}

namespace {
// The schedule and when it runs next: side by side when there is room for the hint beside the
// editor (a line less for the folder tree), one under the other in a narrow window.
class WhenRow : public QWidget
{
public:
    WhenRow(QWidget *editor, QLabel *hint) : m_editor(editor), m_hint(hint)
    {
        m_box = new QBoxLayout(QBoxLayout::LeftToRight, this);
        m_box->setContentsMargins(0, 0, 0, 0);
        m_box->setSpacing(kGap);
        m_box->addWidget(editor);
        m_box->addWidget(hint, 1);
    }
    bool hasHeightForWidth() const override { return true; }
    int heightForWidth(int w) const override
    {
        const int e = m_editor->sizeHint().height();
        if (wide(w))
            return qMax(e, m_hint->heightForWidth(w - m_editor->sizeHint().width() - kGap));
        return e + 2 + m_hint->heightForWidth(w);
    }
    QSize minimumSizeHint() const override
    {
        const QSize e = m_editor->minimumSizeHint();
        return {qMax(e.width(), m_hint->minimumSizeHint().width()), e.height()};
    }

protected:
    void resizeEvent(QResizeEvent *e) override
    {
        QWidget::resizeEvent(e);
        const auto dir = wide(width()) ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom;
        if (m_box->direction() != dir) {
            m_box->setDirection(dir);
            m_box->setSpacing(dir == QBoxLayout::LeftToRight ? kGap : 2);
        }
    }

private:
    static constexpr int kGap = 10;
    bool wide(int w) const { return w >= m_editor->sizeHint().width() + kGap + 220; }

    QWidget *m_editor;
    QLabel *m_hint;
    QBoxLayout *m_box;
};
}

static QLabel *caption(const QString &t)
{
    auto *l = new QLabel(t);
    l->setObjectName("sectionCaption");
    l->setAlignment(Qt::AlignLeft | Qt::AlignTop);
    return l;
}

static QLabel *value()
{
    auto *l = new QLabel;
    l->setWordWrap(true);
    l->setTextInteractionFlags(Qt::TextSelectableByMouse);
    return l;
}

void MainWindow::buildUi()
{
    auto *tb = addToolBar("Дії");
    tb->setMovable(false);
    tb->setToolButtonStyle(Qt::ToolButtonTextOnly);
    tb->addAction("Нова категорія...", this, [this]() { m_actions->newSet(); });
    tb->addSeparator();
    tb->addAction("Диски...", this, [this]() { DrivesDialog(m_c, this).exec(); });
    tb->addAction("Журнал запусків...", this, [this]() { HistoryDialog(m_c, {}, this).exec(); });
    tb->addAction("Налаштування...", this, [this]() { SettingsDialog(m_c, this).exec(); });
    // The activity of the whole program at the right end: what runs and where, or why it
    // waits. A box that takes the free width; the indicator in it keeps to its right edge.
    auto *busyBox = new QWidget;
    busyBox->setObjectName("busyBox");
    busyBox->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    auto *bl = new QHBoxLayout(busyBox);
    bl->setContentsMargins(12, 0, 0, 0);
    bl->setSpacing(0);
    bl->addStretch(1);
    m_busy = new BusyIndicator;
    m_busy->setObjectName("busyIndicator");
    m_busy->setRingSize(24);
    m_busy->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    m_busy->setMaximumWidth(520);
    // Reached by Tab; a click does not take the focus from the list or the tree.
    m_busy->setFocusPolicy(Qt::TabFocus);
    bl->addWidget(m_busy, 100);
    tb->addWidget(busyBox);

    m_model = new SetListModel(m_c, this);
    m_list = new QListView;
    m_list->setModel(m_model);
    m_list->setItemDelegate(new SetDelegate(m_list));
    m_list->setMinimumWidth(260);
    m_list->setContextMenuPolicy(Qt::CustomContextMenu);
    m_list->setFrameShape(QFrame::NoFrame);

    auto *empty = new QWidget;
    auto *ev = new QVBoxLayout(empty);
    ev->addStretch();
    auto *et = new QLabel("Ще немає жодної категорії");
    et->setObjectName("setTitle");
    et->setAlignment(Qt::AlignCenter);
    auto *eh = new QLabel("Перетягніть сюди теку, яку треба берегти,\nабо створіть категорію кнопкою.");
    eh->setObjectName("hint");
    eh->setAlignment(Qt::AlignCenter);
    auto *eb = new QPushButton("Створити категорію...");
    eb->setObjectName("primary");
    connect(eb, &QPushButton::clicked, this, [this]() { m_actions->newSet(); });
    ev->addWidget(et);
    ev->addWidget(eh);
    auto *ebRow = new QHBoxLayout;
    ebRow->addStretch();
    ebRow->addWidget(eb);
    ebRow->addStretch();
    ev->addLayout(ebRow);
    ev->addStretch();

    auto *details = new QWidget;
    auto *dv = new QVBoxLayout(details);
    dv->setContentsMargins(22, 12, 22, 4);
    m_title = new QLabel;
    m_title->setObjectName("setTitle");
    m_status = new QLabel;
    QFont sf = m_status->font();
    sf.setWeight(QFont::DemiBold);
    m_status->setFont(sf);
    dv->addWidget(m_title);
    dv->addWidget(m_status);
    dv->addSpacing(6);

    auto *grid = new QGridLayout;
    grid->setHorizontalSpacing(16);
    grid->setVerticalSpacing(5);
    grid->setColumnStretch(1, 1);
    m_dest = value();
    m_schedule = new ScheduleEdit;
    m_nextRun = new QLabel;
    m_nextRun->setObjectName("hint");
    m_nextRun->setWordWrap(true);
    auto *when = new WhenRow(m_schedule, m_nextRun);
    m_excludes = value();
    m_last = value();
    m_changes = value();
    m_verified = value();
    const QList<QPair<QString, QWidget *>> rows = {
        {"Куди", m_dest},
        {"Коли синхронізувати", when},  {"Не копіюється", m_excludes},
        {"Остання синхронізація", m_last}, {"Зміни", m_changes},
        {"Перевірка копії", m_verified}};
    for (int i = 0; i < rows.size(); ++i) {
        grid->addWidget(caption(rows[i].first), i, 0);
        grid->addWidget(rows[i].second, i, 1);
    }
    dv->addLayout(grid);
    dv->addSpacing(6);
    auto *treeCaption = new QLabel("Теки категорії");
    QFont tf = treeCaption->font();
    tf.setWeight(QFont::DemiBold);
    treeCaption->setFont(tf);
    dv->addWidget(treeCaption);
    m_tree = new SourceTree;
    dv->addWidget(m_tree, 1);
    connect(m_tree, &SourceTree::addRequested, this,
            [this](const QStringList &f) { m_actions->addFolders(currentId(), f); });
    connect(m_tree, &SourceTree::removeRequested, this,
            [this](const QString &src) { m_actions->removeFolder(currentId(), src); });
    connect(m_tree, &SourceTree::dropKeptRequested, this,
            [this](const QString &f) { m_actions->dropKeptCopy(currentId(), f); });
    connect(m_tree, &SourceTree::adoptRequested, this,
            [this](const QString &src) { m_actions->adoptFolder(currentId(), src); });
    connect(m_tree, &SourceTree::separateRequested, this,
            [this](const QString &src) { m_actions->separateFolder(currentId(), src); });
    connect(m_tree, &SourceTree::syncRequested, this,
            [this](const QStringList &sources) { m_sync->copyNow(currentId(), sources); });
    connect(m_tree, &SourceTree::verifyRequested, this,
            [this](const QStringList &sources) { m_sync->verifyCopy(currentId(), sources); });
    connect(m_tree, &SourceTree::linkRequested, this, [this](const QString &f, const QString &pc) {
        m_actions->linkFolder(currentId(), f, pc);
    });
    connect(m_tree, &SourceTree::reportRequested, this,
            [this]() { HistoryDialog(m_c, currentId(), this).exec(); });
    m_tree->setPendingCheck(
        [this](const QString &src) { return m_sync->syncPending(currentId(), src); });
    connect(m_tree, &SourceTree::checkRequested, this,
            [this](const QStringList &sources) {
                m_c->requestCheck(currentId(), sources, true, kAskedCheck);
            });
    connect(m_tree, &SourceTree::pauseRequested, this,
            [this](const QStringList &sources, bool pause) {
                m_actions->pause(currentId(), sources, pause);
                updateDetails();
            });
    connect(m_tree, &SourceTree::moveRequested, this, [this](const QString &folder, const QString &to) {
        m_actions->moveFolder(currentId(), folder, to);
    });
    // Several selected rows at once: one question, one change (the tree offers these only
    // once they are connected).
    connect(m_tree, &SourceTree::removeManyRequested, this,
            [this](const QStringList &sources) { m_actions->removeFolders(currentId(), sources); });
    connect(m_tree, &SourceTree::dropKeptManyRequested, this,
            [this](const QStringList &folders) { m_actions->dropKeptCopies(currentId(), folders); });
    connect(m_tree, &SourceTree::moveManyRequested, this,
            [this](const QStringList &folders, const QString &to) {
                m_actions->moveFolders(currentId(), folders, to);
            });

    connect(m_schedule, &ScheduleEdit::changed, this, [this]() {
        const BackupSet *cur = m_c->set(currentId());
        if (!cur)
            return;
        const BackupSet before = *cur;
        BackupSet s = before;
        m_schedule->applyTo(s);
        m_c->updateSet(s, before);
    });

    m_copy = new QPushButton("Синхронізувати");
    m_copy->setObjectName("primary");
    m_check = new QPushButton("Перевірити зміни");
    m_eject = new QPushButton(kEjectTitle);
    auto *moreMenu = new QMenu(this);
    moreMenu->setToolTipsVisible(true);   // «Призупинити категорію» says when it is available
    moreMenu->addAction("Змінити категорію...", this,
                        [this]() { m_actions->editSet(currentId()); });
    moreMenu->addAction("Відновити файли...", this, [this]() {
        const BackupSet *s = m_c->set(currentId());
        if (!s)
            return;
        const DriveInfo d = m_c->driveFor(*s);
        if (!d.isValid()) {
            QMessageBox::information(this, s->name, "Підключіть диск «" + s->driveLabel + "».");
            return;
        }
        RestoreDialog(*s, d, this).exec();
    });
    moreMenu->addAction("Перевірити копію...", this,
                        [this]() { m_sync->verifyCopy(currentId()); });
    // Pause of the category (also the «Пауза» of the progress panel).
    QAction *pauseAction = moreMenu->addAction("Призупинити категорію", this, [this]() {
        m_actions->togglePause(currentId());
        updateDetails();
    });
    connect(moreMenu, &QMenu::aboutToShow, this, [this, pauseAction]() {
        const folderactions::MenuItem item = folderactions::pauseItem(m_c->state(currentId()));
        pauseAction->setText(item.text);
        pauseAction->setEnabled(item.enabled);
        pauseAction->setToolTip(item.tip);
    });
    moreMenu->addAction("Відкрити копію в Провіднику", this, [this]() {
        const BackupSet *s = m_c->set(currentId());
        if (!s)
            return;
        const DriveInfo d = m_c->driveFor(*s);
        if (d.isValid())
            QDesktopServices::openUrl(QUrl::fromLocalFile(Engine::destRoot(*s, d)));
    });
    moreMenu->addAction("Журнал категорії...", this,
                        [this]() { HistoryDialog(m_c, currentId(), this).exec(); });
    moreMenu->addSeparator();
    moreMenu->addAction("Оптимізація диска...", this, [this]() {
        const BackupSet *s = m_c->set(currentId());
        if (!s)
            return;
        const DriveInfo d = m_c->driveFor(*s);
        if (!d.isValid()) {
            QMessageBox::information(this, s->name, "Підключіть диск «" + s->driveLabel + "».");
            return;
        }
        DrivesDialog::optimize(m_c, d, this);
    });
    moreMenu->addSeparator();
    moreMenu->addAction("Видалити категорію...", this,
                        [this]() { m_actions->deleteSet(currentId()); });
    // A menu button. The modern look draws the arrow of a tool button in room of its own; the
    // platform styles draw it over the text of a tool button, beside the text of a push button.
    if (theme::modern()) {
        auto *more = new QToolButton;
        more->setPopupMode(QToolButton::InstantPopup);
        more->setMenu(moreMenu);
        m_more = more;
    } else {
        auto *more = new QPushButton;
        more->setMenu(moreMenu);
        m_more = more;
    }
    m_more->setObjectName("moreButton");
    m_more->setText("Ще");

    auto *buttons = new QHBoxLayout;
    buttons->addWidget(m_copy);
    buttons->addWidget(m_check);
    buttons->addWidget(m_more);
    buttons->addStretch();
    buttons->addWidget(m_eject);

    // The details scroll when they do not fit (a low window, large fonts, many wrapped lines):
    // a layout squeezed below what its wrapped labels need would draw widgets over each other.
    details->setObjectName("detailsPane");
    auto *detailsScroll = new DetailsScroll;
    detailsScroll->setObjectName("detailsScroll");
    detailsScroll->setFrameShape(QFrame::NoFrame);
    detailsScroll->setWidgetResizable(true);
    detailsScroll->setWidget(details);
    // The actions of the category stay in view under the scrolling details, a thin line
    // between (the details end where the line is, they do not run under the buttons).
    auto *detailsPage = new QWidget;
    detailsPage->setObjectName("detailsPage");
    auto *pv = new QVBoxLayout(detailsPage);
    pv->setContentsMargins(0, 0, 0, 0);
    pv->setSpacing(0);
    pv->addWidget(detailsScroll, 1);
    auto *rule = new QFrame;
    rule->setObjectName("buttonsRule");
    rule->setFrameShape(QFrame::HLine);
    rule->setFrameShadow(QFrame::Plain);
    rule->setFixedHeight(1);
    rule->setStyleSheet("QFrame#buttonsRule { border: none; background: "
                        + theme::colorCss(palette().color(QPalette::Mid)) + "; }");
    pv->addWidget(rule);
    buttons->setContentsMargins(22, 8, 22, 10);
    pv->addLayout(buttons);
    m_stack = new QStackedWidget;
    m_stack->addWidget(empty);
    m_stack->addWidget(detailsPage);

    auto *split = new QSplitter;
    split->addWidget(m_list);
    split->addWidget(m_stack);
    split->setStretchFactor(1, 1);
    split->setSizes({300, 680});
    split->setChildrenCollapsible(false);

    m_progress = new ProgressPanel(m_c);
    auto *central = new QWidget;
    auto *cv = new QVBoxLayout(central);
    cv->setContentsMargins(0, 0, 0, 0);
    cv->setSpacing(0);
    cv->addWidget(split, 1);
    cv->addWidget(m_progress);
    setCentralWidget(central);

    m_drivesLabel = new QLabel;
    statusBar()->addWidget(m_drivesLabel, 1);

    // The keyboard starts in the category list (not in the toolbar's indicator).
    m_list->setFocus();
    // Another category: at once (nothing here reads a disk).
    connect(m_list->selectionModel(), &QItemSelectionModel::currentChanged, this,
            &MainWindow::updateDetails);
    // The category looked at: its automatic checks go first.
    connect(m_list->selectionModel(), &QItemSelectionModel::currentChanged, this,
            [this]() { m_c->noteViewed(currentId()); });
    connect(m_list, &QListView::doubleClicked, this, [this](const QModelIndex &i) {
        m_actions->editSet(i.data(SetListModel::IdRole).toString());
    });
    connect(m_list, &QListView::customContextMenuRequested, this, [this, moreMenu](const QPoint &p) {
        if (m_list->indexAt(p).isValid())
            moreMenu->exec(m_list->viewport()->mapToGlobal(p));
    });
    connect(m_copy, &QPushButton::clicked, this, [this]() {
        if (m_c->isPaused(currentId()))
            m_c->resume(currentId());   // «Продовжити»
        else
            m_sync->copyNow(currentId());
        updateDetails();
    });
    // Asked by the user: every folder again, at full speed.
    connect(m_check, &QPushButton::clicked, this,
            [this]() { m_c->requestCheck(currentId(), {}, true, kAskedCheck); });
    connect(m_eject, &QPushButton::clicked, this, [this]() {
        const BackupSet *s = m_c->set(currentId());
        if (!s)
            return;
        const QString label = s->driveLabel;   // s may be gone after a message box
        QString err;
        if (!m_c->eject(s->driveUuid, &err)) {
            QMessageBox::warning(this, kEjectTitle, err);
            return;
        }
        // Always seen: the status bar, and the notice, or a message when notices are off.
        const QString done = QString("Диск «%1» можна від'єднати.").arg(label);
        statusBar()->showMessage(done, 30000);
        if (m_tray && m_c->options().notifications)
            notify("Диск «" + label + "»", done + (err.isEmpty() ? QString() : "\n" + err),
                   false);
        else
            QMessageBox::information(this, kEjectTitle,
                                     done + (err.isEmpty() ? QString() : "\n" + err));
    });
}

void MainWindow::buildTray()
{
    if (!QSystemTrayIcon::isSystemTrayAvailable())
        return;
    m_tray = new QSystemTrayIcon(theme::appIcon(), this);
    auto *menu = new QMenu(this);
    menu->addAction("Відкрити LocalStorage", this, &MainWindow::showFromTray);
    m_trayRunMenu = menu->addMenu("Синхронізувати");
    menu->addAction("Журнал запусків...", this, [this]() {
        showFromTray();
        HistoryDialog(m_c, {}, this).exec();
    });
    menu->addSeparator();
    menu->addAction("Вийти", this, &MainWindow::quitApp);
    m_tray->setContextMenu(menu);
    connect(m_tray, &QSystemTrayIcon::activated, this, [this](QSystemTrayIcon::ActivationReason r) {
        if (r == QSystemTrayIcon::Trigger || r == QSystemTrayIcon::DoubleClick)
            showFromTray();
    });
    connect(m_tray, &QSystemTrayIcon::messageClicked, this, [this]() {
        showFromTray();
        // A notice about errors opens the report where the files can be shown in Explorer.
        if (!m_reportSetId.isEmpty() && m_reportAt.secsTo(QDateTime::currentDateTime()) < 120) {
            const QString id = m_reportSetId;
            m_reportSetId.clear();
            HistoryDialog(m_c, id, this).exec();
        }
    });
    m_tray->show();
}

QString MainWindow::currentId() const
{
    return m_list->currentIndex().data(SetListModel::IdRole).toString();
}

void MainWindow::select(const QString &id)
{
    const int r = m_model->rowOf(id);
    if (r >= 0)
        m_list->setCurrentIndex(m_model->index(r));
    updateDetails();
}

void MainWindow::scheduleDetails()
{
    if (!m_detailsTimer->isActive())
        m_detailsTimer->start();
}

namespace {
// What the folder tree of a category is built from (not its schedule, times or results).
QString treeKey(const BackupSet &s)
{
    return QStringList{s.id, s.name, s.targetDir, s.driveUuid, s.sources.join('\n'),
                       s.sourceLabels().join('\n'), s.keptFolders.join('\n'),
                       s.adoptFolders.join('\n'), s.excludes.join('\n')}
        .join(QChar(0x1f));
}
}

void MainWindow::refreshTree(bool reread)
{
    const BackupSet *s = m_c->set(currentId());
    if (!s)
        return;
    const DriveInfo d = m_c->driveFor(*s);
    const QString destRoot = d.isValid()
                                 ? Engine::destRoot(*s, d)
                                 : QString("«%1»\\%2").arg(s->driveLabel, s->folderOnDrive());
    const QString key =
        treeKey(*s) + QChar(0x1f) + destRoot + QChar(0x1f) + (d.isValid() ? "1" : "0");
    if (key != m_treeKey) {
        // Shown at once with what was read last for this category; the read follows.
        m_treeKey = key;
        m_tree->showCategory(*s, destRoot, d.isValid(), m_views.value(s->id));
        reread = true;
    }
    if (reread)
        startRead({++m_treeGen, key, *s, destRoot, d.isValid() ? d.root : QString()});
}

void MainWindow::startRead(const TreeRead &r)
{
    if (m_reading) {
        m_nextRead = r;   // the latest only: it supersedes what was asked meanwhile
        return;
    }
    m_reading = true;
    QPointer<MainWindow> self(this);
    m_diskPool->start([self, r]() {
        const SourceTree::DiskView v = SourceTree::readDisk(r.set, r.destRoot, r.driveRoot);
        QMetaObject::invokeMethod(qApp, [self, r, v]() {
            if (self)
                self->onTreeRead(r, v);
        }, Qt::QueuedConnection);
    });
}

void MainWindow::onTreeRead(const TreeRead &r, const SourceTree::DiskView &v)
{
    m_reading = false;
    m_views.insert(r.set.id, v);
    // Still what the tree shows (the same category, built from the same), and newer than
    // what it shows: shown. Otherwise only kept for when the category is shown again.
    const BackupSet *s = m_c->set(currentId());
    if (s && s->id == r.set.id && r.key == m_treeKey && r.gen > m_shownGen) {
        m_shownGen = r.gen;
        m_tree->showCategory(*s, r.destRoot, !r.driveRoot.isEmpty(), v);
    }
    if (m_nextRead) {
        const TreeRead next = *m_nextRead;
        m_nextRead.reset();
        startRead(next);
    }
}

bool MainWindow::busyOnDrive(const BackupSet &s) const
{
    const BackupSet *active = m_c->set(m_c->activeSetId());
    return m_c->busy() && active && active->driveUuid == s.driveUuid;
}

void MainWindow::updateDetails()
{
    m_detailsTimer->stop();   // done now
    const BackupSet *s = m_c->set(currentId());
    if (!s) {
        m_stack->setCurrentIndex(0);
        m_tree->clear();
        m_treeKey.clear();
        return;
    }
    m_stack->setCurrentIndex(1);
    const SetState st = m_c->state(s->id);
    const DriveInfo d = m_c->driveFor(*s);
    const StatusView sv = statusOf(m_c, *s);

    m_title->setText(s->name);
    m_status->setText(sv.text);
    m_status->setStyleSheet("color: " + theme::colorCss(sv.color));

    // The rows are rebuilt only when the category, its drive or what was read changes; the
    // progress of a job changes only the marks.
    refreshTree(false);
    m_tree->setDriveBusy(busyOnDrive(*s));
    m_tree->setActivity(st, st.paused);
    QVector<SourceTree::MoveTarget> targets;
    for (const BackupSet &o : m_c->sets())
        if (o.id != s->id)
            targets.append({o.id, o.name,
                            o.driveUuid == s->driveUuid
                                ? QString()
                                : QString("на іншому диску («%1»)").arg(o.driveLabel)});
    m_tree->setMoveTargets(targets);
    const QString kept = s->keepDeleted ? "видалене в теці зберігається в «_Видалені»"
                                        : "дзеркало: на диску лише остання версія";
    if (d.isValid())
        m_dest->setText(QString("%1\nдиск «%2», вільно %3; %4")
                            .arg(QDir::toNativeSeparators(Engine::destRoot(*s, d)), d.label,
                                 fmt::size(d.bytesFree), kept));
    else
        m_dest->setText(QString("диск «%1», тека «%2» - диск не підключено; %3")
                            .arg(s->driveLabel, s->folderOnDrive(), kept));
    m_schedule->setFrom(*s);
    QString next;
    const QDateTime now = QDateTime::currentDateTime();
    if (!s->enabled)
        next = "категорію вимкнено - автоматичних запусків немає";
    else if (s->mode == BackupSet::Manual)
        next = "автоматично не запускається; синхронізуйте кнопкою, коли потрібно";
    else if (s->mode == BackupSet::OnConnect)
        next = "щоразу, коли підключено диск «" + s->driveLabel + "»";
    else if (s->nextRun(now) <= now)
        next = d.isValid() ? "наступна: зараз" : "наступна: щойно буде підключено диск";
    else
        next = "наступна: " + fmt::when(s->nextRun(now));
    m_nextRun->setText(next);
    m_excludes->setText(s->excludes.isEmpty() ? "-" : s->excludes.join(", "));

    QString last;
    if (!s->lastRun.isValid()) {
        last = "ще не синхронізувалася";
    } else {
        last = fmt::when(s->lastRun);
        if (s->lastStatus != "ok" && s->lastStatus != "nothing")
            last += " - " + History::statusText(
                       s->lastStatus == "partial" ? RunResult::Partial
                       : s->lastStatus == "failed" ? RunResult::Failed
                       : s->lastStatus == "stopped" ? RunResult::Stopped
                                                     : RunResult::Cancelled).toLower();
        if (s->lastSuccess.isValid() && s->lastSuccess != s->lastRun)
            last += "; остання вдала - " + fmt::when(s->lastSuccess);
    }
    m_last->setText(last);

    // The check of changes: totals over the folders with a fresh result (CheckCache).
    const bool checking = st.phase == SetState::Checking;
    const QString checkNow = !checking     ? QString()
                             : st.idleWait ? "перевірка чекає, поки комп'ютер звільниться"
                                           : "перевірка...";
    if (!d.isValid()) {
        m_changes->setText("невідомо, доки диск не підключено");
    } else if (!st.checkError.isEmpty()) {
        m_changes->setText(st.checkError);
    } else if (st.checkedFolders == 0) {
        m_changes->setText(checking ? checkNow : "ще не перевірено");
    } else {
        QStringList parts;
        if (st.pendingFiles)
            parts << QString("%1 до копіювання (%2)").arg(fmt::files(st.pendingFiles),
                                                          fmt::size(st.pendingBytes));
        if (st.pendingRemoved)
            parts << QString("%1 видалено в джерелі").arg(fmt::files(st.pendingRemoved));
        if (st.pendingDirs)
            parts << QString("порожні теки створити або прибрати: %1").arg(st.pendingDirs);
        QString text = parts.join(", ");
        if (parts.isEmpty())
            text = st.unchecked == 0 ? "немає - копія актуальна" : "у перевірених теках немає";
        text += " (перевірено " + fmt::when(st.checkedAt) + ")";
        if (st.unchecked > 0)
            text += QString("; є неперевірені теки: %1").arg(st.unchecked)
                    + (checking ? " - " + checkNow : QString());
        if (!st.failedFolders.isEmpty())
            text += "; не вдалося перевірити: " + st.failedFolders.join("; ");
        m_changes->setText(text);
    }
    if (st.phase == SetState::Verifying)
        m_verified->setText("іде перевірка...");
    else if (m_c->verifying(s->id))
        m_verified->setText("чекає в черзі");
    else if (st.heldVerify)
        m_verified->setText("призупинено - почнеться спочатку після «Продовжити»");
    else if (!s->lastVerified.isValid()) {
        const QString part = partialVerifyText(*s, st);
        m_verified->setText(part.isEmpty()
                                ? QString("ще не перевірялася («Ще» → «Перевірити копію...»)")
                                : part);
    }
    else
        m_verified->setText(
            fmt::when(s->lastVerified)
            + (s->lastVerifyDeep ? " (повна, за вмістом)" : " (швидка, за розміром і часом)")
            + (s->lastVerifyOk  ? " - пошкоджень не знайдено"
               : st.verifyFixed ? " - знайдені проблеми виправлено, потрібна повторна перевірка"
                                : " - знайдено пошкоджені або відсутні файли (звіт - у журналі "
                                  "категорії)"));

    const bool running = st.phase == SetState::Running || st.phase == SetState::Preparing;
    // Only a verification waiting: a sync can still be asked (it goes first).
    const bool queued = st.phase == SetState::Queued
                        && (m_c->syncWaits(s->id) || !m_c->verifying(s->id));
    if (st.paused) {
        // «Продовжити» where «Синхронізувати» is.
        m_copy->setEnabled(true);
        m_copy->setText("Продовжити");
        m_copy->setToolTip(
            st.heldVerify
                ? "Продовжити категорію: синхронізацію буде сплановано заново (уже скопійоване "
                  "не копіюється вдруге), перевірка копії почнеться спочатку"
                : "Продовжити категорію: синхронізацію буде сплановано заново (уже скопійоване "
                  "не копіюється вдруге)");
    } else {
        m_copy->setEnabled(d.isValid() && !running && !queued);
        m_copy->setText(running ? "Синхронізація..." : queued ? "У черзі" : "Синхронізувати");
        m_copy->setToolTip(st.pausedFolders.isEmpty()
                               ? QString()
                               : QString("Теки на паузі (%1) буде пропущено")
                                     .arg(st.pausedFolders.join(", ")));
    }
    // During an automatic check the button speeds it up and checks every folder.
    m_check->setEnabled(d.isValid()
                        && (st.phase == SetState::Idle || (checking && !st.userCheck)));
    m_eject->setVisible(d.isValid());
    m_eject->setEnabled(!busyOnDrive(*s));
}

void MainWindow::updateStatusBar()
{
    const auto drives = m_c->markedDrives();
    if (drives.isEmpty()) {
        m_drivesLabel->setText("Диск для копій не підключено");
        return;
    }
    QStringList parts;
    for (const DriveInfo &d : drives)
        parts << QString("«%1» (%2, вільно %3)")
                     .arg(d.label, QDir::toNativeSeparators(d.root.left(2)), fmt::size(d.bytesFree));
    m_drivesLabel->setText((drives.size() == 1 ? "Диск для копій: " : "Диски для копій: ")
                           + parts.join(", "));
}

void MainWindow::updateTray()
{
    if (!m_tray)
        return;
    const SetState::Phase phase = m_c->state(m_c->activeSetId()).phase;
    const bool busy = m_c->busy()
                      && (phase == SetState::Running || phase == SetState::Verifying);
    m_tray->setIcon(theme::appIcon(busy));
    QString tip = "LocalStorage";
    if (busy) {
        if (const BackupSet *s = m_c->set(m_c->activeSetId()))
            tip += (phase == SetState::Verifying ? "\nПеревірка копії «" : "\nСинхронізація «")
                   + s->name + "»";
    } else {
        int pending = 0;
        for (const BackupSet &s : m_c->sets())
            if (statusOf(m_c, s).color == theme::warn || statusOf(m_c, s).color == theme::error)
                ++pending;
        tip += pending ? QString("\nПотребують уваги: %1").arg(pending) : "\nУсе гаразд";
    }
    m_tray->setToolTip(tip);
    m_trayRunMenu->clear();
    for (const BackupSet &s : m_c->sets()) {
        auto *a = m_trayRunMenu->addAction(s.name, this,
                                           [this, id = s.id]() { m_sync->copyNow(id); });
        a->setEnabled(m_c->driveFor(s).isValid());
    }
    m_trayRunMenu->setEnabled(!m_c->sets().isEmpty());
}

void MainWindow::onFolderMoved(const QString &fromId, const QString &folder, const QString &toId,
                               const QString &name, const QString &error)
{
    refreshTree(true);
    if (name.isEmpty()) {
        const BackupSet *from = m_c->set(fromId);
        const BackupSet *to = m_c->set(toId);
        noteResult(busymap::moveResult(from ? from->name : QString(), folder,
                                       to ? to->name : QString(), error),
                   fromId, folder);
        statusBar()->clearMessage();
        notify("Перенести в категорію", error, true);
        return;
    }
    const BackupSet *to = m_c->set(toId);
    const BackupSet *from = m_c->set(fromId);
    noteResult(busymap::moveResult(from ? from->name : QString(), folder,
                                   to ? to->name : QString(), {}),
               toId, name);
    const QString text = folderactions::movedText(folder, to ? to->name : QString(), name);
    statusBar()->showMessage(text, 15000);
    if (!isVisible())
        notify("Перенести в категорію", text + ".", false);
}

void MainWindow::onRunFinished(const RunResult &r)
{
    m_progress->finish();
    refreshTree(true);   // the copy changed: the drive folder and the folder checks
    updateDetails();
    noteResult(busymap::resultOf(r), r.setId,
               r.folders.size() == 1 ? r.folders.first() : QString());
    m_sync->onRunFinished(r);
}

void MainWindow::noteResult(const BusyActivity &result, const QString &setId,
                            const QString &folder)
{
    if (result.kind == BusyActivity::Idle)
        return;   // nothing to show (cancelled, stopped): what runs now stays
    m_result.set(result, m_busyNow, m_busyClock.elapsed());
    m_resultSetId = setId;
    m_resultFolder = folder;
    updateBusy();
}

void MainWindow::updateBusy()
{
    const qint64 ms = m_busyClock.elapsed();
    const ActivityInfo info = m_c->activity();
    busymap::Extras x;
    x.lastJob = m_lastJob;
    x.sizing = m_tree->sizing();
    x.sizingCategory = m_tree->sizingCategory();
    x.sizingFolder = m_tree->sizingFolder();
    BusyActivity b = busymap::toBusy(info, x);
    const bool bytes = busymap::measuredInBytes(b.kind) && info.bytesTotal > 0;
    if (bytes)
        b.bytesPerSec = m_speed.feed(info.setId + '/' + QString::number(int(b.kind)),
                                     info.bytesDone, ms);
    else
        m_speed.reset();
    switch (b.kind) {
    case BusyActivity::Idle:
    case BusyActivity::Queued:
    case BusyActivity::Waiting:
    case BusyActivity::Stopping:
    case BusyActivity::Paused:
    case BusyActivity::Sizing:
    case BusyActivity::Done:
    case BusyActivity::Failed:
        break;
    default:
        m_lastJob = b.kind;   // what a Stopping stops when the controller does not say
        break;
    }
    m_busyNow = b;
    m_busy->setActivity(m_result.apply(b, ms));
    if (bytes != m_busyTimer->isActive()) {
        if (bytes)
            m_busyTimer->start();
        else
            m_busyTimer->stop();
    }
    // The result shown changes by time alone (a Done expires, a failure held behind it comes
    // back): the indicator is brought up to date then, not only on the next activity.
    const qint64 at = m_result.changesAt();
    if (at >= 0)
        m_resultTimer->start(int(std::clamp<qint64>(at - ms + 1, 0, 24 * 3600 * 1000)));
    else
        m_resultTimer->stop();
}

void MainWindow::revealActivity()
{
    const ActivityInfo info = m_c->activity();
    QString id = info.setId;
    QString folder = !info.folder.isEmpty()     ? info.folder
                     : info.folders.size() == 1 ? info.folders.first()
                                                : QString();
    // The indicator shows a result (also while something waits or a background check runs):
    // its category. The click acknowledges it (a failure is shown until then).
    const BusyActivity::Kind shown = m_busy->shown().kind;
    const bool result = (shown == BusyActivity::Done || shown == BusyActivity::Failed)
                        && m_result.active(m_busyClock.elapsed());
    if (result) {
        const BusyActivity r = m_result.result();
        const BackupSet *noted = m_c->set(m_resultSetId);
        if (noted && noted->name == r.category) {
            id = m_resultSetId;
            folder = m_resultFolder;
        } else {
            // A failure held behind a newer result of another category: found by its name.
            id.clear();
            for (const BackupSet &s : m_c->sets())
                if (s.name == r.category) {
                    id = s.id;
                    break;
                }
            folder = r.folder.isEmpty() && r.folders.size() == 1 ? r.folders.first() : r.folder;
        }
    }
    if (!id.isEmpty() && m_c->set(id)) {
        select(id);
        if (!folder.isEmpty())
            m_tree->revealFolder(folder);
    }
    if (result) {
        m_result.clear();
        updateBusy();
    }
}

void MainWindow::notify(const QString &title, const QString &text, bool warning)
{
    if (m_tray && m_c->options().notifications)
        m_tray->showMessage(title, text,
                            warning ? QSystemTrayIcon::Warning : QSystemTrayIcon::Information,
                            8000);
    else if (warning && isVisible())
        QMessageBox::warning(this, title, text);
}

void MainWindow::showFromTray()
{
    show();
    setWindowState((windowState() & ~Qt::WindowMinimized) | Qt::WindowActive);
    raise();
    activateWindow();
}

QString MainWindow::quitQuestion(const ActivityInfo &a, bool planWindow)
{
    if (planWindow)
        return "Відкрито план синхронізації, він чекає на ваше рішення. Вийти без "
               "синхронізації?";
    // The same rule as the restart from the settings: what may simply stop.
    const QString job = SettingsDialog::restartBlockedBy(a);
    if (job.isEmpty())
        return {};
    const QString of = a.setName.isEmpty() ? QString() : " «" + a.setName + "»";
    switch (a.kind) {
    case ActivityInfo::Copying:
    case ActivityInfo::Removing:
    case ActivityInfo::Finishing:
        return "Іде синхронізація" + of + ". Скасувати її й вийти?\n"
               "Уже скопійовані файли збережуться.";
    case ActivityInfo::Moving:
        return QString("Тека «%1» переноситься в категорію «%2». Перенесення не переривається: "
                       "програма вийде, щойно воно завершиться. Вийти?")
            .arg(a.folder, a.target);
    case ActivityInfo::Repairing:
        return "Виправляється список файлів копії" + of + ". Це не переривається: програма "
               "вийде, щойно воно завершиться. Вийти?";
    default:
        return QString("Зараз іде %1%2. Зупинити й вийти?").arg(job, of);
    }
}

QString MainWindow::trayHint(const QVector<BackupSet> &sets)
{
    int onConnect = 0;
    int scheduled = 0;
    for (const BackupSet &s : sets) {
        if (!s.enabled)
            continue;
        if (s.mode == BackupSet::OnConnect)
            ++onConnect;
        else if (s.mode == BackupSet::Scheduled)
            ++scheduled;
    }
    const int automatic = onConnect + scheduled;
    if (automatic == 0)
        return "Програма працює в треї і чекає на ваші команди: жодна категорія не "
               "синхронізується сама.";
    const QString when = onConnect && scheduled ? "щойно підключено диск або за розкладом"
                         : onConnect            ? "щойно підключено диск"
                                                : "за розкладом, коли диск підключено";
    if (automatic == sets.size())
        return QString("Програма працює в треї і синхронізує категорії сама: %1.").arg(when);
    return QString("Програма працює в треї. Сама синхронізуються категорії: %1 з %2 (%3); "
                   "решта - лише за вашою командою.")
        .arg(automatic)
        .arg(sets.size())
        .arg(when);
}

QString MainWindow::partialVerifyText(const BackupSet &s, const SetState &st)
{
    const QStringList labels = s.sourceLabels();
    int verified = 0;
    for (const QString &l : labels) {
        const QString key = l.toLower();
        if (st.markKind.value(key, SetState::NoResult) == SetState::VerifyResult
            && (st.folderDone.contains(l, Qt::CaseInsensitive) || st.folderErrors.contains(key)))
            ++verified;
    }
    if (verified == 0)
        return {};
    return QString("перевірено частково: %1 з %2 тек; уся категорія ще не перевірялася")
        .arg(verified)
        .arg(labels.size());
}

bool MainWindow::planWindowOpen() const
{
    const QList<QDialog *> dialogs = findChildren<QDialog *>();
    for (const QDialog *d : dialogs)
        if (d->isVisible() && d->inherits("PreviewDialog"))
            return true;
    return false;
}

void MainWindow::quitApp()
{
    // Only work that can simply start again later goes without a question.
    const QString ask = quitQuestion(m_c->activity(), planWindowOpen());
    if (!ask.isEmpty()) {
        showFromTray();
        if (QMessageBox::question(this, "Вихід", ask) != QMessageBox::Yes)
            return;
        // A move or a repair is not cancelled: the controller waits for it when it goes.
        const ActivityInfo::Kind now = m_c->activity().kind;
        if (m_c->busy() && now != ActivityInfo::Moving && now != ActivityInfo::Repairing)
            m_c->cancel();
    }
    m_quitting = true;
    qApp->quit();
}

void MainWindow::endSession()
{
    if (m_endingSession)
        return;
    m_endingSession = true;
    m_quitting = true;
    const bool busy = m_c->busy();
    qInfo().noquote() << "Windows ends the session or closes the program: quitting"
                      + QString(busy ? ", the running job is cancelled" : "");
    if (busy) {
        // Stops at a chunk boundary; the engine then saves the manifest. ~Controller waits for
        // it after this window is gone, so the reason is kept on a window of its own.
        m_c->cancel();
        if (platform::blockShutdown("LocalStorage завершує запис на диск для копій"))
            connect(m_c, &QObject::destroyed, qApp, []() { platform::unblockShutdown(); });
    }
    // exit, not quit: quit() (Qt 6) first closes the windows, and any of them may refuse.
    QCoreApplication::exit(0);
}

void MainWindow::firstRun()
{
    // No category here (installed anew, settings lost): this computer's categories recorded
    // on a backup drive connected come back first, and the wizard is not needed.
    if (FirstRunWizard::shouldOffer(m_c)) {
        const QStringList restored = m_c->restoreFromDrives();
        if (!restored.isEmpty()) {
            select(m_c->sets().first().id);
            return;
        }
    }
    if (!FirstRunWizard::shouldOffer(m_c))
        return;
    FirstRunWizard wiz(m_c, this);
    if (wiz.exec() != QDialog::Accepted)
        return;
    select(wiz.createdSetId());
    if (wiz.syncNow())
        m_sync->copyNow(wiz.createdSetId());
}

void MainWindow::closeEvent(QCloseEvent *e)
{
    // Windows ends the session, or the user has already confirmed quitting (quit() closes
    // the windows again): no tray, no second question.
    if (m_endingSession || m_quitting) {
        e->accept();
        return;
    }
    if (!m_quitting && m_tray && m_c->options().closeToTray) {
        hide();
        e->ignore();
        if (!m_trayHintShown) {
            m_trayHintShown = true;
            notify("LocalStorage працює далі", trayHint(m_c->sets()), false);
        }
        return;
    }
    quitApp();
    if (!m_quitting)
        e->ignore();
}

void MainWindow::dragEnterEvent(QDragEnterEvent *e)
{
    if (e->mimeData()->hasUrls())
        e->acceptProposedAction();
}

void MainWindow::dropEvent(QDropEvent *e)
{
    QStringList dirs;
    for (const QUrl &u : e->mimeData()->urls())
        if (u.isLocalFile() && QFileInfo(u.toLocalFile()).isDir())
            dirs << u.toLocalFile();
    if (!dirs.isEmpty())
        m_actions->newSet(dirs);
}

bool MainWindow::nativeEvent(const QByteArray &type, void *message, qintptr *result)
{
#ifdef Q_OS_WIN
    const MSG *msg = static_cast<MSG *>(message);
    if (type == "windows_generic_MSG" && msg->message == WM_DEVICECHANGE)
        QTimer::singleShot(700, m_c, &Controller::refreshDrives);
    // Not answered here: Qt then answers WM_QUERYENDSESSION with TRUE at once.
    if (type == "windows_generic_MSG" && endsSession(msg->message, msg->wParam))
        endSession();
#else
    Q_UNUSED(type)
    Q_UNUSED(message)
#endif
    return QMainWindow::nativeEvent(type, message, result);
}

bool MainWindow::endsSession(unsigned message, quintptr wParam)
{
#ifdef Q_OS_WIN
    return message == WM_QUERYENDSESSION || (message == WM_ENDSESSION && wParam);
#else
    Q_UNUSED(message)
    Q_UNUSED(wParam)
    return false;
#endif
}
