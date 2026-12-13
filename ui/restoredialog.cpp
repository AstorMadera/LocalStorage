/*
 * LocalStorage - project folders backup to an external drive
 * File:    restoredialog.cpp
 * Author:  Astor
 * Created: 04.12.2026   Version: 1.2   Modified: 13.12.2026
 */
#include "restoredialog.h"
#include "engine.h"
#include "folderguard.h"
#include "format.h"

#include <QButtonGroup>
#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFileSystemModel>
#include <QGroupBox>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QProgressBar>
#include <QPushButton>
#include <QRadioButton>
#include <QSortFilterProxyModel>
#include <QStackedWidget>
#include <QThread>
#include <QTimer>
#include <QTreeView>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>

#include <memory>

static constexpr int kShowMax = 5000;

namespace {
class HideTemp : public QSortFilterProxyModel
{
public:
    using QSortFilterProxyModel::QSortFilterProxyModel;

protected:
    bool filterAcceptsRow(int row, const QModelIndex &parent) const override
    {
        const QModelIndex i = sourceModel()->index(row, 0, parent);
        return !i.data().toString().endsWith(".lstmp", Qt::CaseInsensitive);
    }
};

QString native(const QString &p)
{
    return QDir::toNativeSeparators(p);
}

QString stamp(qint64 ms, qint64 size)
{
    return QDateTime::fromMSecsSinceEpoch(ms).toString("dd.MM.yyyy HH:mm") + ", " + fmt::size(size);
}

QString stateText(const RestoreItem &it)
{
    if (it.dstIsDir)
        return "на цьому місці тека";
    switch (it.state) {
    case RestoreItem::PcNewer:
        return "на комп'ютері новіший";
    case RestoreItem::PcOlder:
        return "на комп'ютері старіший";
    case RestoreItem::Different:
        return "інший розмір, той самий час";
    default:
        return {};
    }
}

QTreeWidget *table(const QStringList &headers)
{
    auto *t = new QTreeWidget;
    t->setHeaderLabels(headers);
    t->setRootIsDecorated(false);
    t->setUniformRowHeights(true);
    t->setTextElideMode(Qt::ElideMiddle);
    t->header()->setStretchLastSection(false);
    t->header()->setSectionResizeMode(QHeaderView::ResizeToContents);
    t->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    return t;
}

QLabel *hintLabel(const QString &text = {})
{
    auto *l = new QLabel(text);
    l->setObjectName("hint");
    l->setWordWrap(true);
    return l;
}

// The deepest folder holding all paths; empty when they lie on different drives.
QString commonFolder(const QStringList &paths)
{
    QStringList common;
    bool first = true;
    for (const QString &p : paths) {
        const QStringList parts = QFileInfo(p).absolutePath().split('/');
        if (first) {
            common = parts;
            first = false;
            continue;
        }
        int n = 0;
        while (n < common.size() && n < parts.size()
               && common[n].compare(parts[n], Qt::CaseInsensitive) == 0)
            ++n;
        common = common.mid(0, n);
    }
    QString dir = common.join('/');
    if (dir.endsWith(':'))
        dir += '/';
    return dir;
}
}

RestoreDialog::RestoreDialog(const BackupSet &set, const DriveInfo &drive, QWidget *parent)
    : QDialog(parent), m_set(set), m_root(QDir::cleanPath(Engine::destRoot(set, drive)))
{
    setWindowTitle("Відновлення файлів - «" + set.name + "»");
    resize(820, 600);

    // Original places: only subfolders this category syncs from its own folders. Copies of
    // other computers, kept copies and folders copied by hand have no known place.
    QStringList unknown;
    const QStringList labels = set.sourceLabels();
    const QVector<FolderGuard::Check> checks = FolderGuard::check(set, drive.root);
    for (int i = 0; i < checks.size() && i < labels.size(); ++i) {
        const FolderGuard::State s = checks[i].state;
        if (s != FolderGuard::State::New && s != FolderGuard::State::Ours
            && s != FolderGuard::State::Adopted)
            unknown << labels[i];
    }
    m_original.places = Restorer::originalPlaces(set, unknown);
    // Nothing is written on the backup drive. When the category's own folders lie on that
    // volume too (a second internal disk), only the category folder is off limits.
    bool sourcesOnDrive = false;
    for (const QString &src : set.sources)
        if (QDir::cleanPath(QDir::fromNativeSeparators(src))
                .startsWith(QDir::cleanPath(drive.root), Qt::CaseInsensitive))
            sourcesOnDrive = true;
    m_original.protectedRoot = sourcesOnDrive ? m_root : QDir::cleanPath(drive.root);
    m_original.driveFs = drive.fsType;

    m_pages = new QStackedWidget;
    m_pages->addWidget(makeBrowsePage(drive));
    m_pages->addWidget(makeWorkingPage());
    m_pages->addWidget(makePreviewPage());
    m_pages->addWidget(makeResultPage());
    auto *lay = new QVBoxLayout(this);
    lay->addWidget(m_pages);

    m_poll = new QTimer(this);
    m_poll->setInterval(100);
    connect(m_poll, &QTimer::timeout, this, &RestoreDialog::poll);
    selectionChanged();
}

RestoreDialog::~RestoreDialog()
{
    if (m_thread) {
        m_cancel = true;
        m_thread->wait();
        delete m_thread;
    }
}

void RestoreDialog::reject()
{
    if (m_thread) {
        m_cancel = true;
        m_stop->setEnabled(false);
        m_stop->setText("Скасування...");
        return;
    }
    QDialog::reject();
}

QWidget *RestoreDialog::makeBrowsePage(const DriveInfo &drive)
{
    auto *page = new QWidget;
    auto *lay = new QVBoxLayout(page);
    lay->setContentsMargins(0, 0, 0, 0);
    auto *where = new QLabel("Копія на диску «" + drive.label + "»: " + native(m_root));
    where->setTextFormat(Qt::PlainText);
    where->setWordWrap(true);
    lay->addWidget(where);

    m_toOrig = new QPushButton("Відновити на місце...");
    m_toOrig->setObjectName("primary");
    m_toOrig->setToolTip("Повернути файли в теки комп'ютера, з яких їх синхронізовано");
    m_toDir = new QPushButton("Відновити в теку...");
    m_toDir->setToolTip("Відтворити структуру тек копії в обраній теці");
    auto *open = new QPushButton("Відкрити в Провіднику");
    m_versions = new QPushButton("Попередні версії...");
    m_versions->setObjectName("versions");
    m_versions->setToolTip(QString("Показати збережені в «%1» старі копії цього файла")
                               .arg(Restorer::versionsFolder()));
    m_versions->hide();
    auto *bb = new QDialogButtonBox;
    bb->addButton(m_versions, QDialogButtonBox::ActionRole);
    bb->addButton(m_toOrig, QDialogButtonBox::ActionRole);
    bb->addButton(m_toDir, QDialogButtonBox::ActionRole);
    bb->addButton(open, QDialogButtonBox::ActionRole);
    bb->addButton("Закрити", QDialogButtonBox::RejectRole);
    connect(bb, &QDialogButtonBox::rejected, this, &RestoreDialog::reject);

    if (!QFileInfo(m_root).isDir()) {
        // Never created here: the dialog only reads the drive.
        auto *none = new QLabel("На диску ще немає копії цієї категорії - відновлювати нічого.");
        none->setWordWrap(true);
        lay->addWidget(none, 1, Qt::AlignTop);
        m_toOrig->setEnabled(false);
        m_toDir->setEnabled(false);
        open->setEnabled(false);
        lay->addWidget(bb);
        return page;
    }

    m_fs = new QFileSystemModel(this);
    m_fs->setFilter(QDir::AllDirs | QDir::Files | QDir::NoDotAndDotDot | QDir::Hidden);
    m_fs->setReadOnly(true);
    m_fs->setRootPath(m_root);
    m_proxy = new HideTemp(this);
    m_proxy->setSourceModel(m_fs);
    m_view = new QTreeView;
    m_view->setObjectName("copyTree");
    m_view->setModel(m_proxy);
    m_view->setRootIndex(m_proxy->mapFromSource(m_fs->index(m_root)));
    m_view->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_view->setSortingEnabled(true);
    m_view->sortByColumn(0, Qt::AscendingOrder);
    m_view->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_view->hideColumn(2);
    lay->addWidget(m_view, 1);

    m_place = new QLabel;
    m_place->setObjectName("place");
    m_place->setTextFormat(Qt::PlainText);
    m_place->setWordWrap(true);
    lay->addWidget(m_place);
    lay->addWidget(hintLabel(
        "Оберіть файли або теки (Ctrl, Shift - кілька). «Відновити на місце» повертає їх у теки "
        "комп'ютера, з яких їх синхронізовано; «Відновити в теку» відтворює структуру тек копії "
        "в обраній теці. У «_Видалені» лежать файли, видалені на комп'ютері, - за датою "
        "синхронізації; вони відновлюються туди, де були. У «_Версії» - попередні версії "
        "змінених файлів: тека з назвою файла, у ній версії за часом зміни. Перед записом буде "
        "показано, що саме зміниться; файли на комп'ютері ніколи не видаляються."));
    lay->addWidget(bb);

    connect(m_view->selectionModel(), &QItemSelectionModel::selectionChanged, this,
            &RestoreDialog::selectionChanged);
    connect(m_view->selectionModel(), &QItemSelectionModel::currentChanged, this,
            &RestoreDialog::selectionChanged);
    connect(m_versions, &QPushButton::clicked, this, &RestoreDialog::showVersions);
    connect(m_toOrig, &QPushButton::clicked, this, [this]() { startPlan(true); });
    connect(m_toDir, &QPushButton::clicked, this, [this]() { startPlan(false); });
    connect(open, &QPushButton::clicked, this, [this]() {
        const QStringList sel = selectedPaths();
        QString p = sel.isEmpty() ? m_root : sel.first();
        if (QFileInfo(p).isFile())
            p = QFileInfo(p).absolutePath();
        QDesktopServices::openUrl(QUrl::fromLocalFile(p));
    });
    return page;
}

QWidget *RestoreDialog::makeWorkingPage()
{
    auto *page = new QWidget;
    auto *lay = new QVBoxLayout(page);
    lay->setContentsMargins(0, 0, 0, 0);
    m_workTitle = new QLabel;
    m_workTitle->setObjectName("setTitle");
    m_workFile = new QLabel;
    m_workFile->setTextFormat(Qt::PlainText);
    m_workCount = hintLabel();
    m_bar = new QProgressBar;
    m_bar->setTextVisible(false);
    m_stop = new QPushButton("Скасувати");
    connect(m_stop, &QPushButton::clicked, this, &RestoreDialog::reject);
    auto *row = new QHBoxLayout;
    row->addStretch();
    row->addWidget(m_stop);
    lay->addStretch();
    lay->addWidget(m_workTitle);
    lay->addWidget(m_bar);
    lay->addWidget(m_workFile);
    lay->addWidget(m_workCount);
    lay->addStretch();
    lay->addLayout(row);
    return page;
}

QWidget *RestoreDialog::makePreviewPage()
{
    auto *page = new QWidget;
    auto *lay = new QVBoxLayout(page);
    lay->setContentsMargins(0, 0, 0, 0);
    auto *title = new QLabel("Перевірте, що буде відновлено");
    title->setObjectName("setTitle");
    lay->addWidget(title);
    m_summary = new QLabel;
    m_summary->setTextFormat(Qt::RichText);
    m_summary->setWordWrap(true);
    lay->addWidget(m_summary);

    m_warnBox = new QFrame;
    m_warnBox->setObjectName("warningBox");
    auto *wl = new QVBoxLayout(m_warnBox);
    m_warnings = new QLabel;
    m_warnings->setTextFormat(Qt::RichText);
    m_warnings->setWordWrap(true);
    wl->addWidget(m_warnings);
    lay->addWidget(m_warnBox);

    m_policyBox = new QGroupBox;
    auto *pl = new QVBoxLayout(m_policyBox);
    m_policy = new QButtonGroup(this);
    for (int id = 0; id < 4; ++id) {
        auto *rb = new QRadioButton;
        m_policy->addButton(rb, id);
        pl->addWidget(rb);
    }
    m_policy->button(int(RestorePolicy::KeepBoth))->setChecked(true);
    connect(m_policy, &QButtonGroup::idClicked, this, &RestoreDialog::policyChanged);
    lay->addWidget(m_policyBox);

    m_conflicts = table({"Файл на комп'ютері", "Стан", "Копія", "На комп'ютері", "Що буде"});
    lay->addWidget(m_conflicts, 1);
    m_willWrite = new QLabel;
    m_willWrite->setTextFormat(Qt::RichText);
    m_willWrite->setWordWrap(true);
    lay->addWidget(m_willWrite);

    m_go = new QPushButton("Відновити");
    m_go->setObjectName("primary");
    auto *back = new QPushButton("Назад");
    auto *bb = new QDialogButtonBox;
    bb->addButton(back, QDialogButtonBox::ActionRole);
    bb->addButton(m_go, QDialogButtonBox::ActionRole);
    bb->addButton("Закрити", QDialogButtonBox::RejectRole);
    connect(bb, &QDialogButtonBox::rejected, this, &RestoreDialog::reject);
    connect(back, &QPushButton::clicked, this, [this]() { m_pages->setCurrentIndex(Browse); });
    connect(m_go, &QPushButton::clicked, this, &RestoreDialog::startRun);
    lay->addWidget(bb);
    return page;
}

QWidget *RestoreDialog::makeResultPage()
{
    auto *page = new QWidget;
    auto *lay = new QVBoxLayout(page);
    lay->setContentsMargins(0, 0, 0, 0);
    m_resultTitle = new QLabel;
    m_resultTitle->setObjectName("setTitle");
    m_resultText = new QLabel;
    m_resultText->setTextFormat(Qt::RichText);
    m_resultText->setWordWrap(true);
    m_errors = table({"Файл", "Причина"});
    m_errors->header()->setSectionResizeMode(1, QHeaderView::Stretch);
    m_errors->header()->setSectionResizeMode(0, QHeaderView::Interactive);
    lay->addWidget(m_resultTitle);
    lay->addWidget(m_resultText);
    lay->addWidget(m_errors, 1);
    lay->addStretch();

    m_openDest = new QPushButton("Відкрити теку відновлення");
    auto *again = new QPushButton("До вибору файлів");
    auto *close = new QPushButton("Закрити");
    close->setObjectName("primary");
    auto *bb = new QDialogButtonBox;
    bb->addButton(m_openDest, QDialogButtonBox::ActionRole);
    bb->addButton(again, QDialogButtonBox::ActionRole);
    bb->addButton(close, QDialogButtonBox::RejectRole);
    connect(bb, &QDialogButtonBox::rejected, this, &RestoreDialog::reject);
    connect(m_openDest, &QPushButton::clicked, this, &RestoreDialog::openDestination);
    connect(again, &QPushButton::clicked, this, [this]() { m_pages->setCurrentIndex(Browse); });
    lay->addWidget(bb);
    return page;
}

QStringList RestoreDialog::selectedPaths() const
{
    QStringList out;
    if (!m_view)
        return out;
    for (const QModelIndex &i : m_view->selectionModel()->selectedRows(0))
        out << QDir::cleanPath(m_fs->filePath(m_proxy->mapToSource(i)));
    return out;
}

// Whether "Відновити на місце" can take path; «_Видалені» and its date folders, and
// «_Версії» itself, are decided file by file when the plan is made.
bool RestoreDialog::knownPlace(const QString &path) const
{
    const QString rel = QDir(m_root).relativeFilePath(path);
    const QString m = Restorer::mirrorRel(rel);
    if (m.isEmpty())
        return !Restorer::deletedAt(rel).isNull()
               || rel.compare(Restorer::deletedFolder(), Qt::CaseInsensitive) == 0
               || rel.compare(Restorer::versionsFolder(), Qt::CaseInsensitive) == 0;
    if (!m.contains('/') && !QFileInfo(path).isDir())
        return false;   // a file at the top of the category folder
    return m_original.places.contains(m.section('/', 0, 0).toLower());
}

void RestoreDialog::selectionChanged()
{
    if (!m_view)
        return;
    const QStringList sel = selectedPaths();
    bool known = !sel.isEmpty();
    for (const QString &p : sel)
        known = known && knownPlace(p);
    m_toOrig->setEnabled(known);
    m_toDir->setEnabled(!sel.isEmpty());

    QString text;
    m_versionsDir.clear();
    const QModelIndex cur = m_view->currentIndex();
    const QString path = cur.isValid() && !sel.isEmpty()
                             ? QDir::cleanPath(m_fs->filePath(m_proxy->mapToSource(cur)))
                             : QString();
    if (!path.isEmpty()) {
        const QString rel = QDir(m_root).relativeFilePath(path);
        const QDateTime del = Restorer::deletedAt(rel);
        const QDateTime ver = Restorer::versionAt(rel);
        const bool inVersions = topFolder(rel).compare(Restorer::versionsFolder(),
                                                       Qt::CaseInsensitive) == 0;
        const QString m = Restorer::mirrorRel(rel);
        if (rel.compare(Restorer::deletedFolder(), Qt::CaseInsensitive) == 0) {
            text = "Видалені на комп'ютері файли, по теці на кожну синхронізацію. Відкрийте теку "
                   "з датою й оберіть файли.";
        } else if (rel.compare(Restorer::versionsFolder(), Qt::CaseInsensitive) == 0) {
            text = "Попередні версії змінених файлів: для кожного файла - тека з його назвою, у ній "
                   "його старі копії, названі за часом зміни. Оберіть версію й відновіть її на "
                   "місце або в іншу теку.";
        } else if (m.isEmpty() && del.isValid()) {
            text = "Видалено на комп'ютері до синхронізації " + del.toString("dd.MM.yyyy HH:mm")
                   + ". Усе з цієї теки повернеться туди, де було.";
        } else {
            if (del.isValid())
                text = "Видалено на комп'ютері до синхронізації "
                       + del.toString("dd.MM.yyyy HH:mm") + ". ";
            if (ver.isValid())
                text = "Версія файла «" + QFileInfo(m).fileName() + "» станом на "
                       + ver.toString("dd.MM.yyyy HH:mm:ss") + ". ";
            else if (inVersions)
                text = "Попередні версії: з теки відновлюється найновіша версія кожного файла. ";
            if (!inVersions && !del.isValid() && QFileInfo(path).isFile()) {
                const int n = Restorer::versionsOf(m_root, rel).size();
                if (n > 0) {
                    m_versionsDir = QDir(m_root).filePath(Restorer::versionsFolder() + '/' + rel);
                    text = QString("Попередніх версій у «%1»: %2. ")
                               .arg(Restorer::versionsFolder())
                               .arg(n);
                }
            }
            const QString label = m.section('/', 0, 0);
            const QString place = m_original.places.value(label.toLower());
            if (!place.isEmpty()) {
                const QString rest = m.section('/', 1);
                text += "Місце на комп'ютері: "
                        + native(rest.isEmpty() ? place : QDir(place).filePath(rest));
            } else {
                text += "Місце на комп'ютері невідоме (тека не з цієї категорії, з іншого "
                        "комп'ютера або збережена копія) - лише «Відновити в теку».";
            }
        }
    }
    if (sel.size() > 1)
        text = QString("Вибрано: %1. ").arg(sel.size()) + text;
    m_place->setText(text);
    m_versions->setVisible(!m_versionsDir.isEmpty());
}

void RestoreDialog::showVersions()
{
    if (!m_versionsDir.isEmpty() && QFileInfo(m_versionsDir).isDir())
        jumpTo(m_versionsDir, 50);
}

void RestoreDialog::jumpTo(const QString &path, int tries)
{
    const QModelIndex i = m_proxy->mapFromSource(m_fs->index(path));
    if (!i.isValid()) {
        if (tries > 0)
            QTimer::singleShot(100, this, [this, path, tries]() { jumpTo(path, tries - 1); });
        return;
    }
    m_view->expand(i);
    m_view->scrollTo(i);
    m_view->selectionModel()->setCurrentIndex(i, QItemSelectionModel::ClearAndSelect
                                                     | QItemSelectionModel::Rows);
}

void RestoreDialog::work(std::function<void()> job, std::function<void()> done)
{
    m_cancel = false;
    m_done = 0;
    m_total = 0;
    m_index = 0;
    m_count = 0;
    m_looked = 0;
    {
        QMutexLocker lock(&m_mutex);
        m_current.clear();
    }
    m_stop->setEnabled(true);
    m_stop->setText("Скасувати");
    m_workFile->clear();
    m_workCount->clear();
    m_pages->setCurrentIndex(Working);
    m_thread = QThread::create(std::move(job));
    connect(m_thread, &QThread::finished, this, [this, done]() {
        m_thread->deleteLater();
        m_thread = nullptr;
        m_poll->stop();
        done();
    });
    m_thread->start();
    m_poll->start();
    poll();
}

void RestoreDialog::poll()
{
    if (!m_running) {
        m_workCount->setText(QString("Переглянуто файлів: %1").arg(int(m_looked)));
        return;
    }
    const qint64 total = m_total, done = m_done;
    m_bar->setValue(total > 0 ? int(done * 1000 / total) : 0);
    QString cur;
    {
        QMutexLocker lock(&m_mutex);
        cur = m_current;
    }
    m_workFile->setText(m_workFile->fontMetrics().elidedText(native(cur), Qt::ElideMiddle,
                                                             qMax(200, m_workFile->width())));
    m_workCount->setText(QString("Файл %1 з %2 · %3 з %4")
                             .arg(qMin(int(m_index) + 1, int(m_count)))
                             .arg(int(m_count))
                             .arg(fmt::size(done), fmt::size(total)));
}

void RestoreDialog::startPlan(bool toOriginal)
{
    const QStringList sel = selectedPaths();
    if (sel.isEmpty()) {
        QMessageBox::information(this, windowTitle(), "Оберіть файли або теки для відновлення.");
        return;
    }
    RestoreTarget target = m_original;
    if (!toOriginal) {
        const QString dir = QFileDialog::getExistingDirectory(this, "Куди відновити файли",
                                                              m_lastFolder);
        if (dir.isEmpty())
            return;
        m_lastFolder = dir;
        target.folder = dir;
        target.places.clear();
    }
    m_running = false;
    m_workTitle->setText("Перевірка вибраних файлів...");
    m_bar->setRange(0, 0);
    auto plan = std::make_shared<RestorePlan>();
    const QString root = m_root;
    work(
        [this, plan, root, sel, target]() {
            *plan = Restorer::plan(root, sel, target, &m_cancel,
                                   [this](int n) { m_looked = n; });
        },
        [this, plan]() { planReady(*plan); });
}

QString RestoreDialog::targetText() const
{
    if (!m_plan.target.original())
        return "у теку <b>" + native(m_plan.target.folder).toHtmlEscaped()
               + "</b> - зі структурою тек копії";
    QStringList places;
    for (const RestoreItem &it : m_plan.items) {
        const QString label = Restorer::mirrorRel(it.rel).section('/', 0, 0).toLower();
        const QString p = native(m_plan.target.places.value(label));
        if (!p.isEmpty() && !places.contains(p))
            places << p;
    }
    QString shown = places.mid(0, 3).join(", ").toHtmlEscaped();
    if (places.size() > 3)
        shown += QString(" і ще %1").arg(places.size() - 3);
    return "<b>на свої місця</b> (" + shown + ")";
}

void RestoreDialog::planReady(const RestorePlan &plan)
{
    m_plan = plan;
    m_pages->setCurrentIndex(Browse);
    if (plan.cancelled)
        return;
    if (!plan.error.isEmpty()) {
        QMessageBox::warning(this, windowTitle(), plan.error);
        return;
    }
    if (plan.items.isEmpty() && plan.newDirs() == 0) {
        QString msg = "У вибраних теках немає файлів.";
        if (plan.unknownFiles > 0)
            msg = "Для вибраних файлів місце на комп'ютері невідоме (" + plan.unknownPlace.join(", ")
                  + "). Скористайтеся «Відновити в теку...».";
        else if (plan.missingFiles > 0)
            msg = "Диск " + plan.missingRoots.join(", ") + ", на якому лежать теки цієї "
                  "категорії, не підключено. Підключіть його або скористайтеся «Відновити в "
                  "теку...».";
        QMessageBox::information(this, windowTitle(), msg);
        return;
    }

    const int nNew = plan.count(RestoreItem::New);
    const int same = plan.count(RestoreItem::Identical);
    const int newer = plan.count(RestoreItem::PcNewer);
    const int older = plan.count(RestoreItem::PcOlder);
    const int diff = plan.count(RestoreItem::Different);
    const int conflicts = plan.conflicts();
    QString s = "Куди: " + targetText() + "<br>";
    s += QString("Вибрано: <b>%1</b>, %2.<br>").arg(fmt::files(plan.items.size()),
                                                   fmt::size(plan.bytes()));
    s += QString("&nbsp;&nbsp;• нових (на комп'ютері їх немає): <b>%1</b><br>").arg(nNew);
    s += QString("&nbsp;&nbsp;• таких самих, як на комп'ютері (буде пропущено): <b>%1</b><br>")
             .arg(same);
    s += QString("&nbsp;&nbsp;• уже є на комп'ютері й відрізняються: <b>%1</b>").arg(conflicts);
    if (conflicts > 0) {
        QStringList kinds;
        if (newer)
            kinds << QString("новіші на комп'ютері: %1").arg(newer);
        if (older)
            kinds << QString("старіші на комп'ютері: %1").arg(older);
        if (diff)
            kinds << QString("інший розмір при тому ж часі: %1").arg(diff);
        s += " (" + kinds.join("; ") + ")";
    }
    if (const int dirs = plan.newDirs())
        s += QString("<br>&nbsp;&nbsp;• порожніх тек, яких на комп'ютері немає (буде створено): "
                     "<b>%1</b>").arg(dirs);
    m_summary->setText(s);

    QStringList w;
    if (plan.unknownFiles > 0)
        w << QString("%1 з підтек %2 не буде відновлено: їхнє місце на комп'ютері невідоме. "
                     "Відновіть їх окремо через «Відновити в теку...».")
                 .arg(fmt::files(plan.unknownFiles), plan.unknownPlace.join(", ").toHtmlEscaped());
    if (plan.missingFiles > 0)
        w << QString("%1 не буде відновлено: диск %2 не підключено.")
                 .arg(fmt::files(plan.missingFiles), plan.missingRoots.join(", "));
    if (plan.duplicates > 0)
        w << QString("%1 вибрано кілька разів для одного місця (наприклад, з «_Видалені» за "
                     "різні дати або кілька версій з «_Версії»): відновлюється найновіша "
                     "версія.")
                 .arg(fmt::files(plan.duplicates));
    if (!plan.readErrors.isEmpty())
        w << "Не вдалося прочитати теки на диску: "
                 + plan.readErrors.mid(0, 3).join(", ").toHtmlEscaped()
                 + (plan.readErrors.size() > 3 ? " ..." : "");
    if (plan.longPaths() > 0)
        w << QString("Шлях завдовжки 260 символів і більше: %1. Деякі програми не відкривають "
                     "файли з такими шляхами.")
                 .arg(fmt::files(plan.longPaths()));
    if (plan.hourShifted > 0)
        w << QString("Той самий розмір, а час рівно на годину інший: %1 (диск %2 після "
                     "переходу на літній або зимовий час). Такі файли вважаються однаковими й "
                     "не відновлюються.")
                 .arg(fmt::files(plan.hourShifted), plan.target.driveFs.toHtmlEscaped());
    m_warnings->setText(w.join("<br>"));
    m_warnBox->setVisible(!w.isEmpty());

    m_policyBox->setTitle(QString("Якщо файл уже є на комп'ютері й відрізняється (%1)")
                              .arg(fmt::files(conflicts)));
    const QString tag = "«(з копії дата час)»";
    m_policy->button(int(RestorePolicy::KeepBoth))
        ->setText("Зберегти обидва - відновлений файл отримає позначку " + tag + " перед "
                  "розширенням");
    m_policy->button(int(RestorePolicy::Skip))->setText("Пропустити - залишити файли на "
                                                        "комп'ютері як є");
    m_policy->button(int(RestorePolicy::ReplaceIfNewer))
        ->setText(QString("Замінити, лише якщо копія новіша (%1)").arg(older));
    m_policy->button(int(RestorePolicy::ReplaceAll))
        ->setText(QString("Замінити всі (%1, з них новіших на комп'ютері: %2)")
                      .arg(conflicts).arg(newer));
    m_policy->button(int(RestorePolicy::KeepBoth))->setChecked(true);
    m_policyBox->setVisible(conflicts > 0);

    m_conflicts->clear();
    QList<QTreeWidgetItem *> rows;
    for (const RestoreItem &it : plan.items) {
        if (!it.conflict())
            continue;
        if (rows.size() >= kShowMax) {
            rows << new QTreeWidgetItem({QString("... і ще %1")
                                             .arg(fmt::files(conflicts - kShowMax))});
            break;
        }
        auto *row = new QTreeWidgetItem({native(it.dst), stateText(it), stamp(it.mtime, it.size),
                                         it.dstIsDir ? "тека" : stamp(it.dstMtime, it.dstSize),
                                         QString()});
        row->setToolTip(0, native(it.dst) + "\nКопія: " + native(it.src));
        rows << row;
    }
    m_conflicts->addTopLevelItems(rows);
    m_conflicts->setVisible(conflicts > 0);
    policyChanged();
    m_pages->setCurrentIndex(Preview);
}

RestorePolicy RestoreDialog::policy() const
{
    const int id = m_policy->checkedId();
    return id < 0 ? RestorePolicy::KeepBoth : RestorePolicy(id);
}

void RestoreDialog::policyChanged()
{
    const RestorePolicy p = policy();
    // What happens to each listed conflict.
    int k = 0;
    for (const RestoreItem &it : m_plan.items) {
        if (!it.conflict())
            continue;
        QTreeWidgetItem *row = m_conflicts->topLevelItem(k++);
        if (!row || k > kShowMax)
            break;
        QString what;
        if (!Restorer::writes(it, p))
            what = "залишиться як є";
        else if (p == RestorePolicy::KeepBoth)
            what = "поруч: " + QFileInfo(Restorer::keepBothName(
                                             it.dst, QDateTime::fromMSecsSinceEpoch(it.mtime)))
                                   .fileName();
        else if (it.dstIsDir || it.dstReadOnly)
            what = "не буде замінено (" + QString(it.dstIsDir ? "тека" : "лише для читання") + ")";
        else
            what = "буде замінено копією";
        row->setText(4, what);
    }
    const int n = m_plan.toWrite(p);
    const int dirs = m_plan.newDirs();
    QString t;
    if (n == 0 && dirs > 0) {
        t = QString("Файлів записувати не треба; буде створено порожніх тек: <b>%1</b>.")
                .arg(dirs);
    } else if (n == 0) {
        t = "Нічого записувати: усі вибрані файли вже є на комп'ютері.";
    } else {
        t = QString("Буде записано: <b>%1</b>, %2.").arg(fmt::files(n),
                                                        fmt::size(m_plan.bytesToWrite(p)));
        if (const int skip = m_plan.items.size() - n - m_plan.blocked(p))
            t += QString(" Пропущено: %1.").arg(skip);
    }
    if (const int b = m_plan.blocked(p))
        t += QString(" <b>%1 не буде замінено</b>: файли лише для читання або на їхньому місці "
                     "тека - зніміть атрибут «Лише для читання» або оберіть «Зберегти обидва».")
                 .arg(fmt::files(b));
    if (p == RestorePolicy::ReplaceAll && m_plan.count(RestoreItem::PcNewer) > 0)
        t += QString(" <b>Увага:</b> %1 на комп'ютері новіші за копію - їх буде замінено "
                     "старішими версіями.").arg(fmt::files(m_plan.count(RestoreItem::PcNewer)));
    m_willWrite->setText(t);
    m_go->setEnabled(n > 0 || dirs > 0);
}

void RestoreDialog::startRun()
{
    const RestorePolicy p = policy();
    const int newer = m_plan.count(RestoreItem::PcNewer);
    if (p == RestorePolicy::ReplaceAll && newer > 0
        && QMessageBox::warning(this, windowTitle(),
                                QString("%1 на комп'ютері новіші за копію. «Замінити всі» "
                                        "замінить їх старішими версіями з копії.\n\n"
                                        "Продовжити?").arg(fmt::files(newer)),
                                QMessageBox::Yes | QMessageBox::No, QMessageBox::No)
               != QMessageBox::Yes)
        return;
    const QString space = Restorer::checkSpace(m_plan, p);
    if (!space.isEmpty()) {
        QMessageBox::warning(this, windowTitle(), space);
        return;
    }
    m_running = true;
    m_workTitle->setText("Відновлення...");
    m_bar->setRange(0, 1000);
    m_bar->setValue(0);
    auto result = std::make_shared<RestoreResult>();
    const RestorePlan plan = m_plan;
    work(
        [this, result, plan, p]() {
            *result = Restorer::run(plan, p, &m_cancel,
                                    [this](qint64 done, qint64 total, int index, int count,
                                           const QString &dst) {
                                        m_done = done;
                                        m_total = total;
                                        m_index = index;
                                        m_count = count;
                                        QMutexLocker lock(&m_mutex);
                                        m_current = dst;
                                    });
        },
        [this, result]() {
            m_running = false;
            runReady(*result);
        });
}

void RestoreDialog::runReady(const RestoreResult &r)
{
    m_result = r;
    if (r.sourceLost)
        m_resultTitle->setText("Відновлення перервано: диск для копій від'єднано");
    else if (r.destLost)
        m_resultTitle->setText("Відновлення перервано: диск з місцем відновлення від'єднано");
    else if (r.cancelled)
        m_resultTitle->setText("Відновлення скасовано");
    else if (!r.errors.isEmpty())
        m_resultTitle->setText("Відновлення завершено з помилками");
    else
        m_resultTitle->setText("Відновлення завершено");

    QString s = QString("Відновлено: <b>%1</b>, %2").arg(fmt::files(r.total()), fmt::size(r.bytes));
    QStringList parts;
    if (r.replaced)
        parts << QString("замінено: %1").arg(r.replaced);
    if (r.keptBoth)
        parts << QString("збережено поруч з наявними (з позначкою «з копії»): %1").arg(r.keptBoth);
    s += parts.isEmpty() ? "." : " (з них " + parts.join("; ") + ").";
    if (r.skipped)
        s += QString(" Пропущено: %1.").arg(r.skipped);
    if (r.dirsMade)
        s += QString(" Створено порожніх тек: %1.").arg(r.dirsMade);
    if (!r.errors.isEmpty())
        s += QString(" Помилок: %1 - див. список нижче.").arg(r.errors.size());
    if (r.cancelled || r.sourceLost || r.destLost)
        s += "<br>Уже відновлені файли залишено; недописаних і тимчасових файлів немає.";
    m_resultText->setText(s);

    m_errors->clear();
    QList<QTreeWidgetItem *> rows;
    for (int i = 0; i < r.errors.size() && i < kShowMax; ++i) {
        auto *row = new QTreeWidgetItem({r.errors[i].first, r.errors[i].second});
        row->setToolTip(0, r.errors[i].first);
        row->setToolTip(1, r.errors[i].second);
        rows << row;
    }
    m_errors->addTopLevelItems(rows);
    m_errors->setVisible(!r.errors.isEmpty());
    if (!r.errors.isEmpty())
        m_errors->setColumnWidth(0, m_errors->width() / 2);
    m_openDest->setEnabled(!r.written.isEmpty() || !m_plan.target.original());
    m_pages->setCurrentIndex(Result);
}

void RestoreDialog::openDestination()
{
    QString dir;
    if (!m_plan.target.original()) {
        dir = m_plan.target.folder;
    } else {
        dir = commonFolder(m_result.written);
        // Places on different drives: the folder of the first restored file.
        if (dir.isEmpty() || dir.endsWith('/'))
            dir = QFileInfo(m_result.written.value(0)).absolutePath();
    }
    while (!dir.isEmpty() && !QFileInfo(dir).isDir() && QFileInfo(dir).absolutePath() != dir)
        dir = QFileInfo(dir).absolutePath();
    if (!dir.isEmpty())
        QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
}
