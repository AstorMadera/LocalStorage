/*
 * LocalStorage - project folders backup to an external drive
 * File:    progresspanel.cpp
 * Author:  Astor
 * Created: 04.12.2026   Version: 1.2   Modified: 13.12.2026
 */
#include "progresspanel.h"
#include "activity.h"
#include "controller.h"
#include "format.h"
#include "theme.h"

#include <QDir>
#include <QEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QProgressBar>
#include <QPushButton>
#include <QTimer>
#include <QVBoxLayout>

// How long the last stage of a run lasts before the panel says it may take a while.
static const int kFinishHintMs = 3000;

// Never more done than the total (files added while it runs): "350 з 340" would look broken.
static int upTo(int done, int total)
{
    return total > 0 ? qMin(done, total) : done;
}

// Share done in 1/1000 for the bar, 0..1000 (QProgressBar ignores a value out of range).
static int permille(qint64 done, qint64 total)
{
    return total > 0 ? int(qBound(0.0, 1000.0 * double(done) / double(total), 1000.0)) : 0;
}

ProgressPanel::ProgressPanel(Controller *c, QWidget *parent) : QFrame(parent), m_c(c)
{
    setObjectName("progressPanel");
    auto *v = new QVBoxLayout(this);
    v->setContentsMargins(14, 10, 14, 10);
    auto *top = new QHBoxLayout;
    m_icon = new QLabel;
    m_icon->setFixedSize(18, 18);
    m_title = new QLabel;
    QFont f = m_title->font();
    f.setWeight(QFont::DemiBold);
    m_title->setFont(f);
    m_title->setMinimumWidth(100);
    m_speed = new QLabel;
    m_speed->setObjectName("hint");
    top->addWidget(m_icon);
    top->addWidget(m_title, 1);
    top->addWidget(m_speed);
    v->addLayout(top);

    auto *mid = new QHBoxLayout;
    m_bar = new QProgressBar;
    m_bar->setRange(0, 1000);
    m_bar->setTextVisible(false);
    // The modern look's bars are thin (theme.cpp: 6 px, radius 3): this one too.
    m_bar->setFixedHeight(theme::modern() ? 6 : 10);
    m_pause = new QPushButton("Пауза");
    m_pause->setToolTip("Призупинити цю категорію: її робота зупиниться на межі файлу, інші "
                        "категорії продовжать. «Продовжити» - кнопка в категорії.");
    m_cancel = new QPushButton("Скасувати");
    mid->addWidget(m_bar, 1);
    mid->addWidget(m_pause);
    mid->addWidget(m_cancel);
    v->addLayout(mid);

    m_file = new QLabel;
    m_file->setObjectName("hint");
    m_file->setMinimumWidth(100);
    v->addWidget(m_file);

    m_spin = new QTimer(this);
    m_spin->setInterval(70);   // runs only while shown and the window is not minimised
    connect(m_spin, &QTimer::timeout, this, [this]() {
        m_angle = (m_angle + 24) % 360;
        m_icon->setPixmap(activity::pixmap(activity::Mark(m_mark), m_angle, 18,
                                           devicePixelRatioF()));
    });

    // A pause of the category: its job stops (copied files stay, the copy is consistent) and
    // waits; jobs of other categories go on. It goes on with «Продовжити» in the category.
    connect(m_pause, &QPushButton::clicked, this, [this]() {
        if (m_setId.isEmpty())
            return;
        m_pause->setEnabled(false);
        m_c->pauseSet(m_setId);
        update(m_setId);
    });
    connect(m_cancel, &QPushButton::clicked, this, [this]() {
        m_cancel->setEnabled(false);
        m_c->cancel();
    });
    hide();
}

void ProgressPanel::setBarColor(const QColor &c)
{
    const int radius = theme::modern() ? 3 : 4;
    const QString css = QString("QProgressBar { border: none; border-radius: %2px; "
                                "background: palette(midlight); }"
                                "QProgressBar::chunk { border-radius: %2px; background: %1; }")
                            .arg(c.name())
                            .arg(radius);
    if (css != m_barCss) {
        m_barCss = css;
        m_bar->setStyleSheet(css);
    }
}

void ProgressPanel::update(const QString &setId)
{
    const BackupSet *s = m_c->set(setId);
    if (!s)
        return;
    const SetState st = m_c->state(setId);
    const bool active = st.phase == SetState::Checking || st.phase == SetState::Preparing
                        || st.phase == SetState::Running || st.phase == SetState::Verifying;
    if (!active) {
        if (setId == m_setId)
            finish();
        return;
    }
    if (setId != m_setId) {
        m_setId = setId;
        m_stage = -1;
        m_seen.restart();
        m_cancel->setEnabled(true);
        m_pause->setEnabled(true);
    }
    if (!isVisible()) {
        // A check that ends in a moment would only flash: show it when it takes a while.
        const qint64 wait = 600 - m_seen.elapsed();
        if (st.phase != SetState::Running && st.phase != SetState::Verifying && wait > 0) {
            QTimer::singleShot(wait + 20, this, [this, setId]() {
                if (m_setId == setId)
                    update(setId);
            });
            return;
        }
        m_cancel->setEnabled(true);
        m_pause->setEnabled(!st.paused);
        show();
    }
    if (st.stage != m_stage) {
        m_stage = st.stage;
        m_clock.restart();
        m_lastDone = 0;
        m_hintArmed = false;
        m_lastMs = 0;
        m_rate = 0;
    }

    const activity::Mark mark = activity::ofState(st, st.paused);
    m_mark = mark;
    setBarColor(activity::color(mark));
    m_icon->setToolTip(activity::stageText(st, mark));
    m_icon->setPixmap(activity::pixmap(mark, m_angle, 18, devicePixelRatioF()));
    setSpinning(activity::spins(mark));

    // The category and its folder now, or the folders of the run (stages about all of them).
    const QString name = activity::where(s->name, st.folder, st.runFolders);
    const QString lead = st.phase == SetState::Running     ? "Синхронізація"
                         : st.phase == SetState::Preparing ? "Підготовка синхронізації"
                         : st.userCheck                    ? "Перевірка змін"
                                                           : "Фонова перевірка змін";
    // A check the user's action asked for says which («ви щойно додали цю теку»).
    const QString why = st.phase == SetState::Checking && !st.checkWhy.isEmpty()
                            ? " (" + st.checkWhy + ")"
                            : QString();
    QString title, right, detail = st.current;
    int value = -1;   // -1: no measure, the bar runs to and fro
    // A sync or a verification can be paused (the category); a check yields by itself.
    const bool canPause = (st.phase == SetState::Preparing || st.phase == SetState::Running
                           || st.phase == SetState::Verifying)
                          && st.stage != Progress::Finish;
    // Speed and time left of a stage measured in bytes.
    auto speed = [&]() {
        const qint64 ms = m_clock.elapsed();
        if (ms - m_lastMs >= 500) {
            const double inst = 1000.0 * (st.done - m_lastDone) / double(ms - m_lastMs);
            m_rate = m_rate <= 0 ? inst : 0.7 * m_rate + 0.3 * inst;
            m_lastMs = ms;
            m_lastDone = st.done;
        }
        if (m_rate <= 1)
            return QString();
        return QString("%1/с, залишилось ~%2")
            .arg(fmt::size(qint64(m_rate)),
                 fmt::duration(qMax<qint64>(qint64(1000.0 * (st.total - st.done) / m_rate),
                                            1000)));
    };
    switch (st.stage) {
    case Progress::Compare:
        title = QString("%1 %2: порівняння з копією на диску%3").arg(lead, name, why);
        right = fmt::files(st.files) + " на комп'ютері";
        break;
    case Progress::Copy: {
        title = QString("Копіювання %1: %2 з %3")
                    .arg(name)
                    .arg(upTo(st.files, st.filesTotal))
                    .arg(fmt::files(st.filesTotal));
        value = st.total > 0 ? permille(st.done, st.total) : 0;
        right = speed();
        if (s->verify)
            right = right.isEmpty() ? "з перевіркою копій" : right + ", з перевіркою копій";
        break;
    }
    case Progress::Remove:
        title = QString("%1 %2: %3 з %4")
                    .arg(s->keepDeleted ? "Перенесення видалених у «_Видалені»"
                                        : "Прибирання видалених файлів з копії",
                         name)
                    .arg(upTo(st.files, st.filesTotal))
                    .arg(fmt::files(st.filesTotal));
        value = st.filesTotal > 0 ? permille(st.files, st.filesTotal) : 0;
        break;
    case Progress::Finish:
        // The whole run: its folders, not a service file (its path says nothing to the user).
        title = st.phase == SetState::Verifying
                    ? QString("Завершення перевірки копії %1: зберігаю контрольні суми").arg(name)
                    : QString("Завершення синхронізації %1: зберігаю список файлів копії")
                          .arg(name);
        detail.clear();
        if (m_clock.elapsed() >= kFinishHintMs) {
            detail = "Для великої категорії це може тривати до хвилини";
        } else if (!m_hintArmed) {
            m_hintArmed = true;
            const QString id = setId;
            QTimer::singleShot(kFinishHintMs - m_clock.elapsed() + 50, this, [this, id]() {
                if (m_setId == id && m_stage == Progress::Finish)
                    update(id);
            });
        }
        break;
    case Progress::Verify:
        // Full: measured in bytes read; quick: in files looked at.
        title = QString("Перевірка копії %1: %2 з %3")
                    .arg(name)
                    .arg(upTo(st.files, st.filesTotal))
                    .arg(fmt::files(st.filesTotal));
        if (st.filesTotal > 0 && st.files >= st.filesTotal) {
            right = "пошук зайвих файлів";
        } else if (st.total > 0) {
            value = permille(st.done, st.total);
            right = speed();
        } else {
            value = st.filesTotal > 0 ? permille(st.files, st.filesTotal) : 0;
            right = "розмір і час файлів";
        }
        break;
    default:   // Scan
        title = QString("%1 %2: перегляд файлів на комп'ютері%3").arg(lead, name, why);
        if (st.files > 0)
            right = "знайдено " + fmt::files(st.files);
        break;
    }
    if (st.phase == SetState::Checking && st.idleWait) {
        // Not working: no bar running to and fro. Worded as the indicator and the list:
        // "<job> чекає".
        title = QString("%1 чекає, поки комп'ютер звільниться: %2").arg(lead, name);
        right = "налаштування: «Перевірка змін у фоні»";
        value = 0;
        detail.clear();
    } else if (st.phase == SetState::Checking && !st.userCheck
               && m_c->options().checkMode != 0) {
        right = right.isEmpty() ? "у фоні" : right + ", у фоні";
    }
    if (st.paused && canPause)
        right = "призупиняється...";
    m_title->setText(title);
    m_title->setToolTip(title);
    m_speed->setText(right);
    if (value < 0) {
        m_bar->setRange(0, 0);
    } else {
        m_bar->setRange(0, 1000);
        m_bar->setValue(value);
    }
    m_pause->setVisible(canPause);
    m_file->setText(fontMetrics().elidedText(QDir::toNativeSeparators(detail), Qt::ElideMiddle,
                                             m_file->width()));
}

void ProgressPanel::finish()
{
    m_setId.clear();
    m_stage = -1;
    setSpinning(false);
    hide();
}

bool ProgressPanel::spinning() const
{
    return m_spin->isActive();
}

void ProgressPanel::setSpinning(bool on)
{
    m_wantSpin = on;
    updateSpin();
}

void ProgressPanel::updateSpin()
{
    // The rotor only while someone can see it: not hidden (the window in the tray), not
    // minimised.
    const QWidget *w = window();
    const bool run = m_wantSpin && isVisible() && !(w && w->isMinimized());
    if (run && !m_spin->isActive())
        m_spin->start();
    else if (!run)
        m_spin->stop();
}

void ProgressPanel::showEvent(QShowEvent *e)
{
    QWidget *w = window();
    if (w != m_watched) {
        if (m_watched)
            m_watched->removeEventFilter(this);
        m_watched = w;
        if (m_watched && m_watched != this)
            m_watched->installEventFilter(this);
    }
    QFrame::showEvent(e);
    updateSpin();
}

void ProgressPanel::hideEvent(QHideEvent *e)
{
    QFrame::hideEvent(e);
    m_spin->stop();
}

bool ProgressPanel::eventFilter(QObject *o, QEvent *e)
{
    if (o == m_watched && e->type() == QEvent::WindowStateChange)
        updateSpin();
    return QFrame::eventFilter(o, e);
}
