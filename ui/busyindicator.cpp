/*
 * LocalStorage - project folders backup to an external drive
 * File:    busyindicator.cpp
 * Author:  Astor
 * Created: 13.12.2026   Version: 1.1   Modified: 13.12.2026
 */
#include "busyindicator.h"
#include "activity.h"
#include "format.h"
#include "theme.h"

#include <QDir>
#include <QEvent>
#include <QKeyEvent>
#include <QLocale>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QtMath>

#include <algorithm>
#include <cmath>

namespace {
const qint64 kHoldMs = 300;        // a state shorter than this shows no text (flicker rule)
const qint64 kTextMs = 250;        // text refreshed at most 4 times a second
const qint64 kTextFadeMs = 200;    // line 1 cross-fade
const qint64 kLookFadeMs = 350;    // look cross-fade, busy -> idle fade
const qint64 kColorFadeMs = 300;   // stage colour cross-fade
const qint64 kFracMs = 300;        // determinate ring easing to a new value
const qint64 kDoneHoldMs = 4000;   // Done shown this long, then idle
const qint64 kShakeMs = 450;
const qint64 kStepMs = 500;        // reduced motion: one step of the ring
const int kFrameMs = 16;           // about 60 frames a second: spinning, fades, the shake
const int kFillMs = 33;            // about 30: the determinate ring (only its light moves)
const int kSlowMs = 100;           // 10: breathing, and waiting for a time-out (no motion)
const int kPad = 4;                // around the ring
const int kGap = 8;                // between the text and the ring

QString uk(qint64 n)
{
    return QLocale(QLocale::Ukrainian, QLocale::Ukraine).toString(n);
}

double clamp01(double x)
{
    return std::clamp(x, 0.0, 1.0);
}

double ease(double t)   // in-out cubic
{
    t = clamp01(t);
    return t < 0.5 ? 4 * t * t * t : 1 - std::pow(-2 * t + 2, 3) / 2;
}

QColor mix(const QColor &a, const QColor &b, double t)
{
    t = clamp01(t);
    return QColor::fromRgbF(float(a.redF() + (b.redF() - a.redF()) * t),
                            float(a.greenF() + (b.greenF() - a.greenF()) * t),
                            float(a.blueF() + (b.blueF() - a.blueF()) * t),
                            float(a.alphaF() + (b.alphaF() - a.alphaF()) * t));
}

QColor alpha(QColor c, double a)
{
    c.setAlphaF(float(clamp01(a) * c.alphaF()));
    return c;
}

bool dark()
{
    return theme::scheme() == theme::Scheme::Dark;
}

// "Projects › @Qt", "Projects", "@Qt".
QString where(const BusyActivity &a)
{
    QString f = a.folder;
    if (f.isEmpty() && a.folders.size() == 1)
        f = a.folders.first();
    if (a.category.isEmpty())
        return f;
    if (f.isEmpty())
        return a.category;
    return a.category + QString::fromUtf8(" › ") + f;
}

// A move: "Projects › @Qt → University" (the folder in the object, so the action stays whole).
QString moveWhere(const BusyActivity &a)
{
    QString o = a.category;
    if (!a.folder.isEmpty())
        o = o.isEmpty() ? a.folder : o + QString::fromUtf8(" › ") + a.folder;
    if (!a.target.isEmpty())
        o = o.isEmpty() ? a.target : o + QString::fromUtf8(" → ") + a.target;
    return o;
}

// "@Qt, Media, Docs і ще 5" (as the bottom panel and the category list say it).
QString folderList(const QStringList &folders)
{
    return activity::foldersText(folders, 3);
}

// "12 з 340 файлів"; never more done than the total (a file added while it runs).
QString ofFiles(int done, int total)
{
    return uk(qMin(done, total)) + " з " + fmt::plural(total, "файлу", "файлів", "файлів");
}

// "1,2 ГБ з 3,4 ГБ", clamped as ofFiles.
QString ofBytes(qint64 done, qint64 total)
{
    return fmt::size(qMin(done, total)) + " з " + fmt::size(total);
}

QString capitalized(QString s)
{
    if (!s.isEmpty())
        s[0] = s[0].toUpper();
    return s;
}

// A message on one line (line 2 has room for one); the tooltip keeps it whole.
QString oneLine(const QString &s)
{
    return s.simplified();
}

QString speed(double bps)
{
    return bps > 0 ? fmt::size(qint64(bps)) + "/с" : QString();
}

QString percent(int p)
{
    return QString::number(p) + QChar(0x00A0) + '%';
}
}

// ---------------------------------------------------------------------------------------------
// BusyActivity

double BusyActivity::fraction() const
{
    if (bytesTotal > 0)
        return clamp01(double(bytesDone) / double(bytesTotal));
    if (filesTotal > 0)
        return clamp01(double(filesDone) / double(filesTotal));
    return -1;
}

void BusyActivity::setReasons(const platform::SystemLoad &load, platform::Blockers b)
{
    reasons &= ~(UserActive | CpuBusy | DiskBusy | OnBattery | FullScreen);
    if (b & platform::BlockUser)
        reasons |= UserActive;
    if (b & platform::BlockCpu)
        reasons |= CpuBusy;
    if (b & platform::BlockDisk)
        reasons |= DiskBusy;
    if (b & platform::BlockBattery)
        reasons |= OnBattery;
    if (b & platform::BlockFullScreen)
        reasons |= FullScreen;
    idleSecs = load.userIdleSecs;
    cpuPercent = load.cpuPercent < 0 ? -1
                 : load.ownCpuPercent < 0 ? load.cpuPercent
                                          : qMax(0, load.cpuPercent - load.ownCpuPercent);
    diskPercent = load.diskBusyPercent;
}

bool BusyActivity::operator==(const BusyActivity &o) const
{
    return kind == o.kind && job == o.job && background == o.background && why == o.why
           && category == o.category && target == o.target
           && folder == o.folder && folders == o.folders && detail == o.detail
           && filesDone == o.filesDone && filesTotal == o.filesTotal
           && bytesDone == o.bytesDone && bytesTotal == o.bytesTotal
           && bytesPerSec == o.bytesPerSec && queued == o.queued && reasons == o.reasons
           && idleSecs == o.idleSecs && cpuPercent == o.cpuPercent
           && diskPercent == o.diskPercent && drive == o.drive
           && driveOptimizing == o.driveOptimizing && pausedSets == o.pausedSets;
}

// ---------------------------------------------------------------------------------------------
// Texts

QString BusyIndicator::jobNoun(BusyActivity::Kind k, bool acc, bool background)
{
    switch (k) {
    case BusyActivity::Checking:
        if (background)
            return acc ? "фонову перевірку змін" : "фонова перевірка змін";
        return acc ? "перевірку змін" : "перевірка змін";
    case BusyActivity::Preparing:
        return acc ? "підготовку синхронізації" : "підготовка синхронізації";
    case BusyActivity::Copying:
    case BusyActivity::Removing:
    case BusyActivity::Finishing:
        return acc ? "синхронізацію" : "синхронізація";
    case BusyActivity::Verifying:
    case BusyActivity::VerifyFinishing:
        return acc ? "перевірку копії" : "перевірка копії";
    case BusyActivity::Moving:
        return "перенесення теки";
    case BusyActivity::Repairing:
        return "виправлення копії";
    case BusyActivity::Sizing:
        return "підрахунок розмірів тек";
    case BusyActivity::Optimizing:
        return acc ? "оптимізацію диска" : "оптимізація диска";
    default:
        break;
    }
    return acc ? "поточну дію" : QString();
}

QPair<QString, QString> BusyIndicator::captionParts(const BusyActivity &a)
{
    const QString w = where(a);
    switch (a.kind) {
    case BusyActivity::Idle:
        return {};
    case BusyActivity::Queued:
        return {"У черзі", w};
    case BusyActivity::Waiting: {
        // Said as the bottom panel and the category list say it: "<job> чекає".
        const QString job = jobNoun(a.job, false, a.background);
        return {(job.isEmpty() ? QString("Робота") : capitalized(job)) + " чекає", w};
    }
    case BusyActivity::Checking:
        return {a.background ? "Фонова перевірка змін" : "Перевірка змін", w};
    case BusyActivity::Preparing:
        return {"Підготовка синхронізації", w};
    case BusyActivity::Copying:
        return {"Копіювання", w};
    case BusyActivity::Removing:
        return {"Прибирання видалених", w};
    case BusyActivity::Finishing:
        return {"Завершення синхронізації", a.category};
    case BusyActivity::Verifying:
        return {"Перевірка копії", w};
    case BusyActivity::VerifyFinishing:
        return {"Завершення перевірки копії", a.category};
    case BusyActivity::Moving:
        return {"Перенесення теки", moveWhere(a)};
    case BusyActivity::Repairing:
        return {"Виправлення копії", w};
    case BusyActivity::Stopping:
        return {"Зупиняю " + jobNoun(a.job, true, a.background),
                w.isEmpty() ? w : w + QChar(0x2026)};
    case BusyActivity::Paused:
        return {"Призупинено", w};
    case BusyActivity::Sizing:
        return {"Рахую розміри тек", a.category.isEmpty() ? w : a.category};
    case BusyActivity::Optimizing:
        return {"Оптимізація диска", a.driveOptimizing.isEmpty()
                                         ? w
                                         : QString::fromUtf8("«%1»").arg(a.driveOptimizing)};
    case BusyActivity::Done:
        if (a.job == BusyActivity::Moving)
            return {"Готово", moveWhere(a)};
        return {"Готово", w};
    case BusyActivity::Failed:
        if (a.job == BusyActivity::Verifying)
            return {"Перевірка копії знайшла проблеми", w};
        if (a.job == BusyActivity::Moving)   // the action whole, the folder elided first
            return {"Теку не перенесено", moveWhere(a)};
        return {"Завершено з помилками", w};
    }
    return {};
}

QString BusyIndicator::caption(const BusyActivity &a)
{
    const auto [action, object] = captionParts(a);
    return object.isEmpty() ? action : action + ": " + object;
}

QStringList BusyIndicator::reasonTexts(const BusyActivity &a)
{
    QStringList out;
    const int r = a.reasons;
    if (r & BusyActivity::DriveMissing)
        out << (a.drive.isEmpty() ? QString("диск для копій не підключено")
                                  : QString("диск «%1» не підключено").arg(a.drive));
    if (r & BusyActivity::PlanShown)
        out << "відкрито план синхронізації: потрібне ваше рішення";
    if (r & BusyActivity::CategoryPaused)
        out << (a.pausedSets > 1 ? QString("призупинено категорій: %1").arg(a.pausedSets)
                                 : QString("категорію призупинено"));
    if (r & BusyActivity::FolderPaused)
        out << "частину тек призупинено";
    if (r & BusyActivity::EngineBusy)
        out << "програма завершує попередню дію";
    if (r & BusyActivity::Defragmenting)
        out << (a.driveOptimizing.isEmpty()
                    ? QString("диск для копій оптимізується")
                    : QString("диск «%1» оптимізується").arg(a.driveOptimizing));
    if (r & BusyActivity::FullScreen)
        out << "відкрита повноекранна програма";
    if (r & BusyActivity::OnBattery)
        out << "комп'ютер працює від батареї";
    if (r & BusyActivity::UserActive) {
        QString t = "ви працюєте за комп'ютером";
        if (a.idleSecs == 0)
            t += " (остання дія щойно)";
        else if (a.idleSecs > 0)
            t += " (остання дія " + fmt::duration(qint64(a.idleSecs) * 1000) + " тому)";
        out << t;
    }
    if (r & BusyActivity::CpuBusy)
        out << "процесор зайнятий іншими програмами"
                   + (a.cpuPercent >= 0 ? " (" + percent(a.cpuPercent) + ")" : QString());
    if (r & BusyActivity::DiskBusy)
        out << "диск зайнятий іншими програмами"
                   + (a.diskPercent >= 0 ? " (" + percent(a.diskPercent) + ")" : QString());
    if ((r & BusyActivity::ComputerBusy)
        && !(r & (BusyActivity::UserActive | BusyActivity::CpuBusy | BusyActivity::DiskBusy
                  | BusyActivity::OnBattery | BusyActivity::FullScreen)))
        out << "комп'ютер ще не звільнився";
    return out;
}

QStringList BusyIndicator::detailParts(const BusyActivity &a, qint64 stageMs)
{
    QStringList out;
    auto add = [&out](const QString &s) {
        if (!s.isEmpty())
            out << s;
    };
    const QString file = QDir::toNativeSeparators(a.detail);
    const QString counts = a.filesTotal > 0 ? ofFiles(a.filesDone, a.filesTotal) : QString();
    const QString queue = a.queued.isEmpty()
                              ? QString()
                              : QString("у черзі ще %1: %2").arg(a.queued.size())
                                    .arg(folderList(a.queued));
    switch (a.kind) {
    case BusyActivity::Idle:
        break;
    case BusyActivity::Queued:
        add(file);
        add(queue);
        break;
    case BusyActivity::Waiting:
        out = reasonTexts(a);
        if (out.isEmpty())
            out << "чекає своєї черги";
        break;
    case BusyActivity::Checking:
    case BusyActivity::Preparing:
        add(counts.isEmpty() && a.filesDone > 0 ? "переглянуто " + fmt::files(a.filesDone)
                                                 : counts);
        add(a.kind == BusyActivity::Checking ? a.why : QString());
        add(file);
        break;
    case BusyActivity::Copying:
    case BusyActivity::Verifying:
    case BusyActivity::Repairing:
        if (counts.isEmpty() && a.bytesTotal > 0)
            add(ofBytes(a.bytesDone, a.bytesTotal));
        add(counts);
        add(speed(a.bytesPerSec));
        add(file);
        break;
    case BusyActivity::Moving:
        if (a.bytesTotal > 0)
            add(ofBytes(a.bytesDone, a.bytesTotal));
        else
            add(counts);
        add(speed(a.bytesPerSec));
        add(file);
        break;
    case BusyActivity::Removing:
        add(counts.isEmpty() ? QString("вилучаю з копії файли, видалені на комп'ютері")
                             : "вилучено " + counts + ", видалених на комп'ютері");
        add(file);
        break;
    case BusyActivity::Finishing:
    case BusyActivity::VerifyFinishing: {
        QString t = a.kind == BusyActivity::Finishing ? "зберігаю список файлів копії"
                                                      : "зберігаю контрольні суми";
        const QStringList f = a.folders.isEmpty() && !a.folder.isEmpty() ? QStringList{a.folder}
                                                                          : a.folders;
        if (!f.isEmpty())
            t += " (" + folderList(f) + ")";
        add(t);
        if (stageMs > 3000)
            add("для великої категорії це може тривати до хвилини");
        break;
    }
    case BusyActivity::Stopping:
        add(stageMs >= 10000 ? QString("диск відповідає повільно, зупинка може тривати до хвилини")
                             : QString("дочікуюсь завершення поточної операції з диском"));
        if (stageMs >= 3000)
            add(fmt::duration(stageMs));
        break;
    case BusyActivity::Paused:
        add(counts);
        for (const QString &r : reasonTexts(a))   // the other categories or folders held
            if (r != QString("категорію призупинено"))
                add(r);
        add(queue);
        break;
    case BusyActivity::Sizing:
        add(a.category.isEmpty() ? QString() : a.folder);
        add(a.filesDone > 0 ? "знайдено " + fmt::files(a.filesDone) : QString());
        add(file);
        break;
    case BusyActivity::Optimizing:
        add(counts);
        add(file);
        break;
    case BusyActivity::Done:
        if (a.job == BusyActivity::Verifying) {
            if (a.filesDone > 0)
                add("перевірено " + fmt::files(a.filesDone));
            add("пошкоджень не знайдено");
            break;
        }
        if (a.job == BusyActivity::Moving) {
            add(a.folder.isEmpty() ? QString("теку перенесено")
                                   : "теку " + a.folder + " перенесено");
            break;
        }
        if (a.filesDone > 0)
            add("синхронізовано " + fmt::files(a.filesDone));
        if (a.bytesDone > 0)
            add(fmt::size(a.bytesDone));
        if (out.isEmpty())
            add(file.isEmpty() ? QString("без помилок") : file);
        break;
    case BusyActivity::Failed:
        // One line: a message of several lines would run over line 1 (the tooltip has it all).
        add(file.isEmpty() ? QString("докладніше - у звіті") : oneLine(a.detail));
        break;
    }
    if (a.busy() && a.kind != BusyActivity::Queued && a.kind != BusyActivity::Paused
        && a.kind != BusyActivity::Waiting && file.isEmpty())
        add(queue);
    return out;
}

QString BusyIndicator::detail(const BusyActivity &a, qint64 stageMs)
{
    return detailParts(a, stageMs).join(QString::fromUtf8(" · "));
}

QColor BusyIndicator::kindColor(BusyActivity::Kind k)
{
    using namespace activity;
    switch (k) {
    case BusyActivity::Checking:
        return color(Scan);
    case BusyActivity::Preparing:
        return color(Compare);
    case BusyActivity::Copying:
        return color(Copy);
    case BusyActivity::Removing:
        return color(Remove);
    case BusyActivity::Finishing:
    case BusyActivity::VerifyFinishing:
        return color(Finish);
    case BusyActivity::Verifying:
    case BusyActivity::Repairing:
        return color(Verify);
    case BusyActivity::Stopping:
    case BusyActivity::Paused:
        return color(Paused);
    case BusyActivity::Done:
        return color(Done);
    case BusyActivity::Failed:
        return color(Error);
    case BusyActivity::Moving:
    case BusyActivity::Sizing:
    case BusyActivity::Optimizing:
        return theme::accent;
    case BusyActivity::Idle:
    case BusyActivity::Queued:
    case BusyActivity::Waiting:
        break;
    }
    return theme::muted;
}

// ---------------------------------------------------------------------------------------------
// Widget

BusyIndicator::BusyIndicator(QWidget *parent) : QWidget(parent)
{
    m_clock.start();
    m_reduced = !platform::animationsEnabled();
    m_color = m_fromColor = kindColor(BusyActivity::Idle);
    setFocusPolicy(Qt::StrongFocus);
    setCursor(Qt::PointingHandCursor);
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    setAttribute(Qt::WA_Hover);
    m_timer.setTimerType(Qt::PreciseTimer);
    connect(&m_timer, &QTimer::timeout, this, &BusyIndicator::tick);
    refreshText();
}

qint64 BusyIndicator::now() const
{
    return m_frozen >= 0 ? m_frozen : m_clock.elapsed();
}

void BusyIndicator::setFrozenTime(qint64 ms)
{
    m_frozen = ms;
    tick();
    update();
}

void BusyIndicator::setRingSize(int px)
{
    m_ring = qBound(12, px, 64);
    updateGeometry();
    update();
}

void BusyIndicator::setReducedMotion(bool on)
{
    m_reduced = on;
    m_reducedForced = true;
    updateTimer();
    update();
}

BusyIndicator::Look BusyIndicator::lookOf(const BusyActivity &a)
{
    switch (a.kind) {
    case BusyActivity::Idle:
        return Look::Idle;
    case BusyActivity::Queued:
        return Look::Queued;
    case BusyActivity::Waiting:
        return Look::Waiting;
    case BusyActivity::Paused:
        return Look::Paused;
    case BusyActivity::Stopping:
        return Look::Stopping;
    case BusyActivity::Done:
        return Look::Done;
    case BusyActivity::Failed:
        return Look::Failed;
    case BusyActivity::Copying:
    case BusyActivity::Verifying:
    case BusyActivity::Moving:
    case BusyActivity::Repairing:
    case BusyActivity::Removing:
        return a.fraction() >= 0 ? Look::Determinate : Look::Spin;
    default:
        break;
    }
    return Look::Spin;
}

void BusyIndicator::setActivity(const BusyActivity &in)
{
    BusyActivity a = in;
    if (a.kind == BusyActivity::Done && a == m_fadedDone) {
        // The Done that has already gone back to idle, sent again (the window's hold of the
        // result lasts a moment longer): stays idle, no second check mark.
        a = BusyActivity();
    } else if (a.busy() || a.kind == BusyActivity::Failed) {
        m_fadedDone = BusyActivity();   // something else came: the same Done again is news
    }
    const qint64 t = now();
    if (a.kind != m_latest.kind || a.job != m_latest.job)
        m_latestSince = t;
    m_latest = a;
    const bool result = a.kind == BusyActivity::Done || a.kind == BusyActivity::Failed;
    const bool immediate = a.kind == BusyActivity::Stopping || a.kind == BusyActivity::Copying
                           || result;
    if (a.kind == m_shown.kind && a.job == m_shown.job) {
        if (result && a != m_shown) {
            commit(a, true);   // another result of the same kind: its own 4 s, its own mark
        } else {
            m_shown = a;       // same state, new figures: text at the next refresh
            m_textDirty = true;
        }
    } else if (immediate) {
        commit(a);
    }
    tick();   // the ring starts within this frame
}

void BusyIndicator::commit(const BusyActivity &a, bool fresh)
{
    const qint64 t = now();
    if (fresh || a.kind != m_shown.kind || a.job != m_shown.job)
        m_shownSince = t;
    if (fresh) {
        // The look starts again (the ring closes into the mark once more).
        m_prevLook = m_look;
        m_lookAt = t;
        m_latestSince = t;
    }
    m_shown = a;
    m_textDirty = true;
    m_textAt = -100000;   // now, not at the next 250 ms slot
}

void BusyIndicator::tick()
{
    const qint64 t = now();
    // Flicker rule: a new state takes over once it has lasted kHoldMs.
    if ((m_latest.kind != m_shown.kind || m_latest.job != m_shown.job)
        && t - m_latestSince >= kHoldMs)
        commit(m_latest);
    // Done goes back to idle by itself.
    if (m_shown.kind == BusyActivity::Done && m_latest.kind == BusyActivity::Done
        && t - m_shownSince >= kDoneHoldMs) {
        m_fadedDone = m_shown;
        m_latest = BusyActivity();
        m_latestSince = t;
        commit(m_latest);
    }

    // The look: of the state shown; a busy state not shown yet starts the ring at once.
    const BusyActivity &lookSrc = !m_shown.busy() && m_latest.busy() ? m_latest : m_shown;
    const Look want = lookOf(lookSrc);
    bool ringDirty = false;
    if (want != m_look) {
        m_prevLook = m_look;
        m_look = want;
        m_lookAt = t;
        if (want == Look::Spin || want == Look::Stopping)
            m_spinStart = t;
        ringDirty = true;
    }
    const QColor wantColor = kindColor(lookSrc.kind == BusyActivity::Waiting
                                               || lookSrc.kind == BusyActivity::Stopping
                                           ? (lookSrc.kind == BusyActivity::Stopping
                                                  ? BusyActivity::Stopping
                                                  : lookSrc.job)
                                           : lookSrc.kind);
    if (wantColor != m_color) {
        // A result takes its colour at once (the ring closes in it); stages cross-fade.
        m_fromColor = want == Look::Done || want == Look::Failed ? wantColor : ringColor(t);
        m_color = wantColor;
        m_colorAt = t;
        ringDirty = true;
    }
    const double f = lookSrc.fraction();
    if (want == Look::Determinate && !qFuzzyCompare(f + 1, m_fracTo + 1)) {
        m_fracFrom = m_frac < 0 ? 0 : m_frac;
        m_fracTo = f;
        m_fracAt = t;
    }
    if (m_fracTo >= 0)
        m_frac = m_fracFrom + (m_fracTo - m_fracFrom) * ease(double(t - m_fracAt) / kFracMs);
    if (want != Look::Determinate) {
        m_frac = m_fracFrom = m_fracTo = -1;
    }

    // Text: at most every kTextMs; some details change with time alone.
    const bool timed = m_shown.kind == BusyActivity::Stopping
                       || m_shown.kind == BusyActivity::Finishing
                       || m_shown.kind == BusyActivity::VerifyFinishing;
    if ((m_textDirty || timed) && t - m_textAt >= kTextMs)
        refreshText();

    if (ringDirty || animating())
        update(ringRect().toAlignedRect().adjusted(-4, -4, 4, 4));
    if (t - m_textChangedAt < kTextFadeMs + kFrameMs)
        update(textRect());
    updateTimer();
}

void BusyIndicator::refreshText()
{
    const qint64 t = now();
    m_textAt = t;
    m_textDirty = false;
    const auto [action, object] = captionParts(m_shown);
    const QString det = detail(m_shown, t - m_shownSince);
    if (action != m_action || object != m_object) {
        if (!m_reduced) {
            m_oldAction = m_action;
            m_oldObject = m_object;
            m_oldDetail = m_detail;
            m_textChangedAt = t;
        }
        m_action = action;
        m_object = object;
        update();
    } else if (det != m_detail) {
        update(textRect());
    }
    m_detail = det;

    const QString cap = caption(m_shown);
    QString tip = cap.isEmpty() ? QString("Програма зараз нічого не виконує") : cap;
    // The whole message of a failure (line 2 has it on one line).
    const QString full = m_shown.kind == BusyActivity::Failed && !m_shown.detail.isEmpty()
                             ? m_shown.detail.trimmed()
                             : detailParts(m_shown, t - m_shownSince).join('\n');
    if (!full.isEmpty())
        tip += '\n' + full;
    if (!m_shown.queued.isEmpty() && m_shown.kind != BusyActivity::Queued)
        tip += "\nУ черзі: " + m_shown.queued.join(", ");
    if (m_tooltip != tip) {
        m_tooltip = tip;
        setToolTip(tip);
        setAccessibleName(cap.isEmpty() ? QString("Активність програми: нічого не виконується")
                                        : cap);
        setAccessibleDescription(m_detail);
    }
}

bool BusyIndicator::animating() const
{
    const qint64 t = now();
    if (m_latest.kind != m_shown.kind || m_latest.job != m_shown.job)
        return true;   // a state waits for its turn
    if (m_textDirty)
        return true;
    if (m_shown.kind == BusyActivity::Done)
        return true;   // goes back to idle by itself
    if (m_shown.kind == BusyActivity::Stopping || m_shown.kind == BusyActivity::Finishing
        || m_shown.kind == BusyActivity::VerifyFinishing)
        return true;   // the detail grows with time
    switch (m_look) {
    case Look::Spin:
    case Look::Determinate:
    case Look::Stopping:
        return true;
    case Look::Waiting:
        return !m_reduced;
    default:
        break;
    }
    if (m_reduced)
        return false;
    return transitioning() || (m_fracTo >= 0 && t - m_fracAt < kFracMs);
}

bool BusyIndicator::transitioning() const
{
    if (m_reduced)
        return false;
    const qint64 t = now();
    // The look cross-fades (and the check mark is drawn), the colour cross-fades, line 1
    // slides, the error sign shakes.
    return t - m_lookAt < kLookFadeMs + 450 || t - m_colorAt < kColorFadeMs
           || t - m_textChangedAt < kTextFadeMs
           || (m_look == Look::Failed && t - m_lookAt < kShakeMs);
}

int BusyIndicator::frameInterval() const
{
    if (m_reduced)
        return kSlowMs;   // steps of 500 ms, text, time-outs
    if (transitioning())
        return kFrameMs;
    switch (m_look) {
    case Look::Spin:
    case Look::Stopping:
        return kFrameMs;   // the arc turns
    case Look::Determinate:
        return kFillMs;    // the fill eases and a light runs along it: 30 frames are plenty
    default:
        break;
    }
    // Breathing (a 2.6 s cycle), or nothing moves and the timer only waits: the flicker rule,
    // the 4/s text, the Done that goes back to idle, a detail that grows with time.
    return kSlowMs;
}

void BusyIndicator::updateTimer()
{
    const bool need = isVisible() && !m_minimized && animating();
    if (!need) {
        m_timer.stop();
        return;
    }
    const int interval = frameInterval();
    if (!m_timer.isActive() || m_timer.interval() != interval)
        m_timer.start(interval);
}

void BusyIndicator::showEvent(QShowEvent *)
{
    if (window() != m_watched) {
        if (m_watched)
            m_watched->removeEventFilter(this);
        m_watched = window();
        if (m_watched != this)
            m_watched->installEventFilter(this);
    }
    m_minimized = window()->isMinimized();
    if (!m_reducedForced)
        m_reduced = !platform::animationsEnabled();
    tick();
}

void BusyIndicator::hideEvent(QHideEvent *)
{
    m_timer.stop();
}

bool BusyIndicator::eventFilter(QObject *o, QEvent *e)
{
    if (o == m_watched && e->type() == QEvent::WindowStateChange) {
        m_minimized = m_watched->isMinimized();
        if (m_minimized)
            m_timer.stop();
        else
            tick();
    }
    return QWidget::eventFilter(o, e);
}

void BusyIndicator::changeEvent(QEvent *e)
{
    if (e->type() == QEvent::FontChange || e->type() == QEvent::StyleChange)
        updateGeometry();
    QWidget::changeEvent(e);
}

void BusyIndicator::mousePressEvent(QMouseEvent *e)
{
    if (e->button() == Qt::LeftButton) {
        m_pressed = true;
        update();
    }
}

void BusyIndicator::mouseReleaseEvent(QMouseEvent *e)
{
    const bool was = m_pressed;
    m_pressed = false;
    update();
    if (was && e->button() == Qt::LeftButton && rect().contains(e->position().toPoint()))
        emit clicked();
}

void BusyIndicator::keyPressEvent(QKeyEvent *e)
{
    if (e->key() == Qt::Key_Space || e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter) {
        emit clicked();
        return;
    }
    QWidget::keyPressEvent(e);
}

void BusyIndicator::enterEvent(QEnterEvent *)
{
    m_hover = true;
    update();
}

void BusyIndicator::leaveEvent(QEvent *)
{
    m_hover = false;
    m_pressed = false;
    update();
}

void BusyIndicator::focusInEvent(QFocusEvent *e)
{
    // The ring of keyboard focus only when the keyboard brought it (not a click, not the window
    // becoming active with this widget first in the focus chain).
    m_focusRing = e->reason() == Qt::TabFocusReason || e->reason() == Qt::BacktabFocusReason
                  || e->reason() == Qt::ShortcutFocusReason;
    update();
}

void BusyIndicator::focusOutEvent(QFocusEvent *)
{
    m_focusRing = false;
    update();
}

QFont BusyIndicator::captionFont(bool bold) const
{
    QFont f = font();
    f.setWeight(bold ? QFont::DemiBold : QFont::Normal);
    f.setFeature(QFont::Tag("tnum"), 1);   // digits of one width: counters do not jitter
    return f;
}

QFont BusyIndicator::detailFont() const
{
    QFont f = font();
    if (f.pointSizeF() > 0)
        f.setPointSizeF(f.pointSizeF() * 0.9);
    else
        f.setPixelSize(qMax(9, qRound(f.pixelSize() * 0.9)));
    f.setFeature(QFont::Tag("tnum"), 1);
    return f;
}

QSize BusyIndicator::sizeHint() const
{
    const QFontMetrics a(captionFont(true)), d(detailFont());
    const int h = qMax(m_ring + 2 * kPad, a.height() + d.height() + 4);
    return {m_ring + 2 * kPad + kGap + 34 * a.averageCharWidth(), h};
}

QSize BusyIndicator::minimumSizeHint() const
{
    const QSize s = sizeHint();
    const QFontMetrics a(captionFont(true));
    return {m_ring + 2 * kPad + kGap + 14 * a.averageCharWidth(), s.height()};
}

QRectF BusyIndicator::ringRect() const
{
    return QRectF(width() - kPad - m_ring, (height() - m_ring) / 2.0, m_ring, m_ring);
}

QRect BusyIndicator::textRect() const
{
    return QRect(2, 0, qMax(0, width() - m_ring - 2 * kPad - kGap - 2), height());
}

namespace {
QString elideCaption(const QString &action, const QString &object, int width,
                     const QFontMetrics &fb, const QFontMetrics &fr)
{
    if (object.isEmpty())
        return fb.elidedText(action, Qt::ElideRight, width);
    const QString head = action + ':';
    const int wh = fb.horizontalAdvance(head) + fr.horizontalAdvance(' ');
    if (wh + fr.horizontalAdvance(object) <= width)
        return head + ' ' + object;
    // The object (category, folder) gives way first; the action stays readable.
    const QString obj = fr.elidedText(object, Qt::ElideMiddle, width - wh);
    if (obj.size() >= 4)
        return head + ' ' + obj;
    return fb.elidedText(head + ' ' + object, Qt::ElideRight, width);
}

QString elideDetail(const QString &detail, int width, const QFontMetrics &fm)
{
    if (fm.horizontalAdvance(detail) <= width)
        return detail;
    const QString sep = QString::fromUtf8(" · ");
    QStringList parts = detail.split(sep);
    // The last parts (the file, the queue, a hint) give way first: a path is elided in the
    // middle, anything else (a reason, a hint) is dropped whole, never cut mid-word.
    auto isPath = [](const QString &t) { return t.contains('\\') || t.contains('/'); };
    while (parts.size() > 1) {
        const QString fixed = parts.mid(0, parts.size() - 1).join(sep) + sep;
        const int left = width - fm.horizontalAdvance(fixed);
        if (isPath(parts.last()) && left >= fm.horizontalAdvance(QStringLiteral("…wwwwww"))) {
            const QString last = fm.elidedText(parts.last(), Qt::ElideMiddle, left);
            if (last.size() >= 4)
                return fixed + last;
        }
        parts.removeLast();
        if (fm.horizontalAdvance(parts.join(sep)) <= width)
            return parts.join(sep);
    }
    return fm.elidedText(parts.value(0), Qt::ElideMiddle, width);
}
}

QString BusyIndicator::elidedCaption(int width) const
{
    return elideCaption(m_action, m_object, width, QFontMetrics(captionFont(true)),
                        QFontMetrics(captionFont(false)));
}

QString BusyIndicator::elidedDetail(int width) const
{
    return elideDetail(m_detail, width, QFontMetrics(detailFont()));
}

// ---------------------------------------------------------------------------------------------
// Painting

QColor BusyIndicator::focusColor()
{
    // theme::accent is the accent as text and lines in every look (the modern look's
    // accentText, its focus ring): >= 3:1 on the window (tests/tst_busy.cpp: focusContrast).
    return theme::accent;
}

QColor BusyIndicator::hoverFill(bool pressed)
{
    return alpha(focusColor(), pressed ? 0.22 : 0.12);
}

QColor BusyIndicator::ringColor(qint64 t) const
{
    if (m_reduced)
        return m_color;
    return mix(m_fromColor, m_color, ease(double(t - m_colorAt) / kColorFadeMs));
}

void BusyIndicator::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setRenderHint(QPainter::TextAntialiasing);
    // Not QPalette::Highlight: in the modern look that is the pale selection tint, which
    // hardly shows on the window. The accent, as the style draws the focus of other widgets.
    const QColor ac = focusColor();
    const bool ring = hasFocus() && m_focusRing;
    if (m_hover || m_pressed) {
        p.setPen(Qt::NoPen);
        p.setBrush(hoverFill(m_pressed));
        p.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 6, 6);
    }
    if (ring) {
        p.setPen(QPen(ac, 2.0));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(QRectF(rect()).adjusted(1, 1, -1, -1), 6, 6);
    }
    paintText(p);
    const qint64 t = now();
    QRectF r = ringRect();
    if (m_look == Look::Failed && !m_reduced && t - m_lookAt < kShakeMs) {
        const double k = double(t - m_lookAt) / kShakeMs;
        r.translate(2.0 * std::sin(k * 2 * M_PI * 3.5) * (1 - k), 0);
    }
    paintRing(p, r, t);
}

void BusyIndicator::paintText(QPainter &p)
{
    const QRect tr = textRect();
    if (tr.width() < 8)
        return;
    const QFont fb = captionFont(true), fr = captionFont(false), fd = detailFont();
    const QFontMetricsF mb(fb), md(fd);
    const QColor textColor = palette().color(QPalette::WindowText);
    const QColor mutedColor = theme::muted;
    const qint64 t = now();
    const double k = m_reduced ? 1.0 : ease(double(t - m_textChangedAt) / kTextFadeMs);

    auto drawBlock = [&](const QString &action, const QString &object, const QString &det,
                         double opacity, double dy) {
        if (action.isEmpty() && object.isEmpty())
            return;
        const bool two = !det.isEmpty();
        const double h1 = mb.height(), h2 = two ? md.height() : 0;
        const double top = (height() - h1 - h2) / 2.0 + dy;
        // Line 1, right-aligned: "Action:" semi-bold, " object" regular.
        const QString line = elideCaption(action, object, tr.width(), QFontMetrics(fb),
                                          QFontMetrics(fr));
        const QString line2 = two ? elideDetail(det, tr.width(), QFontMetrics(fd)) : QString();
        p.save();
        p.setOpacity(opacity);
        const QString head = object.isEmpty() ? line : action + ':';
        QString rest;
        if (!object.isEmpty()) {
            if (line.startsWith(head))
                rest = line.mid(head.size());
            else {   // the action itself had to be elided
                p.setFont(fb);
                p.setPen(textColor);
                p.drawText(QRectF(tr.left(), top, tr.width(), h1),
                           Qt::AlignRight | Qt::AlignVCenter, line);
            }
        }
        if (object.isEmpty() || line.startsWith(head)) {
            const QFontMetricsF mr(fr);
            const double wRest = mr.horizontalAdvance(rest);
            p.setFont(fr);
            p.setPen(textColor);
            p.drawText(QRectF(tr.right() + 1 - wRest, top, wRest, h1),
                       Qt::AlignLeft | Qt::AlignVCenter, rest);
            p.setFont(fb);
            const double wHead = mb.horizontalAdvance(head);
            p.drawText(QRectF(tr.right() + 1 - wRest - wHead, top, wHead + 1, h1),
                       Qt::AlignLeft | Qt::AlignVCenter, head);
        }
        if (two) {
            p.setFont(fd);
            p.setPen(mutedColor);
            p.drawText(QRectF(tr.left(), top + h1, tr.width() + 1, h2),
                       Qt::AlignRight | Qt::AlignVCenter, line2);
        }
        p.restore();
    };
    if (k < 1.0) {
        // The old line 1 slides up and fades out, the new one comes from below.
        drawBlock(m_oldAction, m_oldObject, m_oldDetail, 1.0 - k, -3.0 * k);
        drawBlock(m_action, m_object, m_detail, k, 3.0 * (1.0 - k));
    } else {
        drawBlock(m_action, m_object, m_detail, 1.0, 0);
    }
}

namespace {
// Clockwise degrees from 12 o'clock -> QPainter's arc angle (1/16 degree, counter-clockwise
// from 3 o'clock).
int qtAngle(double cw)
{
    return qRound((90.0 - cw) * 16.0);
}

QPointF onCircle(const QRectF &r, double cw)
{
    const double a = qDegreesToRadians(cw - 90.0);
    return {r.center().x() + r.width() / 2 * std::cos(a),
            r.center().y() + r.height() / 2 * std::sin(a)};
}

// An arc from `start` over `sweep` degrees clockwise, its colour from `tail` to `head`,
// with round ends and a soft glow under it.
void gradientArc(QPainter &p, const QRectF &ring, double start, double sweep, const QColor &c,
                 double width, double tailAlpha, bool glow)
{
    sweep = std::clamp(sweep, 0.5, 359.5);
    const double headAngle = start + sweep;
    if (glow) {
        p.setPen(QPen(alpha(c, dark() ? 0.22 : 0.14), width * 2.4, Qt::SolidLine, Qt::RoundCap));
        p.drawArc(ring, qtAngle(start), -qRound(sweep * 16));
    }
    QConicalGradient g(ring.center(), 90.0 - headAngle);
    const double s = sweep / 360.0;
    g.setColorAt(0.0, c);
    g.setColorAt(s, alpha(c, tailAlpha));
    g.setColorAt(qMin(1.0, s + 0.001), alpha(c, tailAlpha));
    g.setColorAt(1.0, alpha(c, tailAlpha));
    p.setPen(QPen(QBrush(g), width, Qt::SolidLine, Qt::FlatCap));
    p.drawArc(ring, qtAngle(start), -qRound(sweep * 16));
    // Round ends: the tail in its faint colour, the head full.
    p.setPen(Qt::NoPen);
    p.setBrush(alpha(c, tailAlpha));
    p.drawEllipse(onCircle(ring, start), width / 2, width / 2);
    p.setBrush(c);
    p.drawEllipse(onCircle(ring, headAngle), width / 2, width / 2);
    p.setBrush(Qt::NoBrush);
}

void track(QPainter &p, const QRectF &ring, const QColor &c, double width, double a)
{
    p.setPen(QPen(alpha(c, a), width));
    p.setBrush(Qt::NoBrush);
    p.drawEllipse(ring);
}
}

void BusyIndicator::paintRing(QPainter &p, const QRectF &box, qint64 t)
{
    const QColor c = ringColor(t);
    const double s = box.width();
    const double w = qMax(1.5, s * 0.11);
    const QRectF ring = box.adjusted(w * 1.25, w * 1.25, -w * 1.25, -w * 1.25);
    const double trackA = dark() ? 0.24 : 0.16;

    auto drawLook = [&](Look look, double opacity, qint64 lookT) {
        if (opacity <= 0.001)
            return;
        p.save();
        p.setOpacity(opacity);
        switch (look) {
        case Look::Idle:
            track(p, ring, theme::muted, w * 0.6, 0.55);
            break;
        case Look::Queued: {
            p.setPen(Qt::NoPen);
            p.setBrush(alpha(theme::muted, 0.85));
            for (int i = 0; i < 8; ++i)
                p.drawEllipse(onCircle(ring, i * 45.0), w * 0.38, w * 0.38);
            break;
        }
        case Look::Spin: {
            track(p, ring, c, w, trackA);
            const double el = double(t - m_spinStart);
            double start, sweep;
            if (m_reduced) {
                start = std::floor(el / kStepMs) * 45.0;
                sweep = 100;
            } else {
                // Fluent-like: the head runs ahead (the arc grows), then the tail catches up
                // (it shrinks); the whole turns slowly meanwhile.
                const double cycle = 1400.0, minS = 16.0, maxS = 270.0, span = maxS - minS;
                const double cyc = el / cycle;
                const double n = std::floor(cyc), f = cyc - n;
                const double grow = f < 0.5 ? ease(f * 2) : 1.0;
                const double shrink = f < 0.5 ? 0.0 : ease((f - 0.5) * 2);
                const double rot = el * 360.0 / 2400.0;
                start = rot + n * span + shrink * span;
                sweep = minS + (grow - shrink) * span;
            }
            gradientArc(p, ring, start, sweep, c, w, 0.28, true);
            break;
        }
        case Look::Determinate: {
            track(p, ring, c, w, trackA);
            const double f = clamp01(m_frac < 0 ? 0 : m_frac);
            if (f > 0.0005) {
                gradientArc(p, ring, 0, f * 360.0, c, w, 0.55, true);
                if (!m_reduced && f > 0.04) {
                    // A light runs along the filled part: it lives even when the share stalls.
                    const double pos = std::fmod(double(t) / 1800.0, 1.0);
                    const double at = pos * f * 360.0;
                    const double len = qMin(36.0, f * 360.0 * 0.5);
                    QColor light = mix(c, dark() ? QColor(255, 255, 255) : QColor(255, 255, 255),
                                       0.55);
                    const double fade = std::sin(M_PI * pos);
                    p.setPen(QPen(alpha(light, 0.75 * fade), w * 0.55, Qt::SolidLine,
                                  Qt::RoundCap));
                    p.drawArc(ring, qtAngle(qMax(0.0, at - len)),
                              -qRound(qMin(len, at) * 16));
                }
            }
            if (s >= 32) {
                QFont f2 = font();
                f2.setPixelSize(qRound(s * 0.30));
                f2.setWeight(QFont::DemiBold);
                p.setFont(f2);
                p.setPen(palette().color(QPalette::WindowText));
                p.drawText(box, Qt::AlignCenter, QString::number(qRound(f * 100)));
            }
            break;
        }
        case Look::Waiting: {
            // Nothing turns: a dashed ring breathes, three dots wait in the middle.
            const double br = m_reduced ? 1.0 : 0.5 - 0.5 * std::cos(2 * M_PI * t / 2600.0);
            const QColor wc = mix(c, theme::muted, 0.35);
            p.setPen(QPen(alpha(wc, 0.40 + 0.45 * br), w * 0.8, Qt::SolidLine, Qt::RoundCap));
            for (int i = 0; i < 12; ++i)
                p.drawArc(ring, qtAngle(i * 30.0 + 4), -14 * 16);
            p.setPen(Qt::NoPen);
            const double dr = qMax(1.0, s * 0.055), gap = s * 0.17;
            for (int i = -1; i <= 1; ++i) {
                const double ph = m_reduced ? 1.0
                                            : 0.5 - 0.5 * std::cos(2 * M_PI * (t / 2600.0
                                                                               - (i + 1) * 0.12));
                p.setBrush(alpha(wc, 0.35 + 0.65 * ph));
                p.drawEllipse(QPointF(box.center().x() + i * gap, box.center().y()), dr, dr);
            }
            break;
        }
        case Look::Stopping: {
            track(p, ring, c, w, trackA);
            const double el = double(t - m_spinStart);
            const double start = m_reduced ? std::floor(el / kStepMs) * 45.0 : el * 360.0 / 1600.0;
            gradientArc(p, ring, start, 90, c, w, 0.25, false);
            const double q = s * 0.24;
            p.setPen(Qt::NoPen);
            p.setBrush(c);
            p.drawRoundedRect(QRectF(box.center().x() - q / 2, box.center().y() - q / 2, q, q),
                              q * 0.22, q * 0.22);
            break;
        }
        case Look::Paused: {
            track(p, ring, c, w * 0.7, 0.55);
            const double bw = qMax(1.6, s * 0.09), bh = s * 0.30, gap = s * 0.075;
            p.setPen(Qt::NoPen);
            p.setBrush(c);
            const QPointF m = box.center();
            p.drawRoundedRect(QRectF(m.x() - gap - bw, m.y() - bh / 2, bw, bh), bw / 2, bw / 2);
            p.drawRoundedRect(QRectF(m.x() + gap, m.y() - bh / 2, bw, bh), bw / 2, bw / 2);
            break;
        }
        case Look::Done: {
            const double k1 = m_reduced ? 1.0 : ease(double(lookT) / 260.0);
            const double k2 = m_reduced ? 1.0 : ease(double(lookT - 160) / 320.0);
            track(p, ring, c, w, trackA);
            if (k1 > 0) {
                p.setPen(QPen(c, w, Qt::SolidLine, Qt::RoundCap));
                p.drawArc(ring, qtAngle(0), -qRound(k1 * 360 * 16));
            }
            if (k2 > 0) {
                const QPointF a(box.left() + s * 0.31, box.top() + s * 0.52);
                const QPointF b(box.left() + s * 0.45, box.top() + s * 0.65);
                const QPointF e(box.left() + s * 0.70, box.top() + s * 0.38);
                QPainterPath path(a);
                path.lineTo(b);
                path.lineTo(e);
                const double len = path.length() * k2;
                QPainterPath part(a);
                const double l1 = QLineF(a, b).length();
                if (len <= l1) {
                    part.lineTo(a + (b - a) * (len / l1));
                } else {
                    part.lineTo(b);
                    part.lineTo(b + (e - b) * ((len - l1) / QLineF(b, e).length()));
                }
                p.setPen(QPen(c, w * 0.95, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
                p.drawPath(part);
            }
            break;
        }
        case Look::Failed: {
            track(p, ring, c, w, 0.9);
            p.setPen(QPen(c, w * 0.95, Qt::SolidLine, Qt::RoundCap));
            const double x = box.center().x();
            p.drawLine(QPointF(x, box.top() + s * 0.32), QPointF(x, box.top() + s * 0.56));
            p.setPen(Qt::NoPen);
            p.setBrush(c);
            p.drawEllipse(QPointF(x, box.top() + s * 0.69), w * 0.55, w * 0.55);
            break;
        }
        }
        p.restore();
    };

    // Ease-out: a new look shows within the first frame.
    const double lk = clamp01(double(t - m_lookAt) / kLookFadeMs);
    const double k = m_reduced ? 1.0 : 1.0 - std::pow(1.0 - lk, 3);
    if (k < 1.0)
        drawLook(m_prevLook, 1.0 - k, t - m_lookAt + 100000);
    drawLook(m_look, k, t - m_lookAt);
}
