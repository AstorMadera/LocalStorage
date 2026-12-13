/*
 * LocalStorage - project folders backup to an external drive
 * File:    busyindicator.h
 * Author:  Astor
 * Created: 13.12.2026   Version: 1.1   Modified: 13.12.2026
 */
#pragma once

#include "platform.h"

#include <QColor>
#include <QElapsedTimer>
#include <QPair>
#include <QStringList>
#include <QTimer>
#include <QWidget>

// What the program is doing now, for BusyIndicator. A plain value: filled by whoever knows
// (the controller's state, the folder tree), no dependency on the controller's types.
struct BusyActivity {
    enum Kind {
        Idle,            // nothing runs
        Queued,          // the category waits for its turn
        Waiting,         // a job could run but waits: see reasons (and job)
        Checking,        // the check of changes (scan and compare)
        Preparing,       // planning a sync
        Copying,
        Removing,        // removing from the copy files deleted on the computer
        Finishing,       // a sync saves the list of files of the copy
        Verifying,       // verifying the copy on the drive
        VerifyFinishing, // a verification saves the checksums
        Moving,          // a folder moves to another category
        Repairing,       // damaged files of the copy are copied again
        Stopping,        // a job was asked to stop and has not returned yet (see job)
        Paused,          // the category is paused by the user
        Sizing,          // the folder tree counts folder sizes in the background
        Optimizing,
        Done,            // finished without errors (shown a few seconds, then idle)
        Failed           // finished with errors (shown until the next activity)
    };
    // Why a job waits (Waiting); flags.
    enum WaitReason {
        UserActive = 0x001,      // idleSecs: seconds since the last keyboard/mouse input
        CpuBusy = 0x002,         // cpuPercent: CPU used by other programs
        DiskBusy = 0x004,        // diskPercent
        OnBattery = 0x008,
        FullScreen = 0x010,
        Defragmenting = 0x020,   // the backup drive is being defragmented / optimised
        EngineBusy = 0x040,      // the previous job has not returned yet
        CategoryPaused = 0x080,  // pausedSets: how many categories hold work
        DriveMissing = 0x100,    // drive: its name (driveOptimizing for Defragmenting)
        FolderPaused = 0x200,    // syncs of folders paused by the user are held
        PlanShown = 0x400,       // a plan of a sync is open and waits for the user's decision
        ComputerBusy = 0x800     // waits for the computer to become idle, which blocker unknown
    };

    Kind kind = Idle;
    Kind job = Idle;          // Waiting / Stopping: the job that waits or stops; Done /
                              // Failed: the job that ended (Copying: a sync, Verifying...)
    bool background = false;  // Checking (or job Checking): an automatic check of changes
    QString why;              // a check the user's action asked for: what the user did
    QString category;         // the category (Moving: the one the folder leaves)
    QString target;           // Moving: the category the folder goes to
    QString folder;           // the folder worked on now (its label), if any
    QStringList folders;      // folders of this run (Finishing: the list in the detail)
    QString detail;           // file or folder being processed; Failed: the message
    int filesDone = 0;
    int filesTotal = 0;       // 0 = unknown
    qint64 bytesDone = 0;
    qint64 bytesTotal = 0;    // 0 = unknown
    double bytesPerSec = 0;   // 0 = unknown
    QStringList queued;       // names of what waits after it
    int reasons = 0;          // WaitReason flags
    int idleSecs = -1;        // facts for the reasons; -1 unknown
    int cpuPercent = -1;
    int diskPercent = -1;
    QString drive;            // DriveMissing: the name of the drive not connected
    QString driveOptimizing;  // Defragmenting, Optimizing: the drive being optimized
    int pausedSets = 0;       // CategoryPaused: how many categories (0: not known, one)

    bool busy() const { return kind != Idle && kind != Done && kind != Failed; }
    // 0..1 when the share done is known (bytes, else files); -1 otherwise.
    double fraction() const;
    // Reasons from a load sample and the blockers platform::blockers() found in it.
    void setReasons(const platform::SystemLoad &load, platform::Blockers b);
    bool operator==(const BusyActivity &o) const;
    bool operator!=(const BusyActivity &o) const { return !(*this == o); }
};

// The program's activity in one place (meant for the right end of the main toolbar): a round
// animated ring and, to its left, what is happening and where (line 1: the action semi-bold,
// then the category and folder) and a detail in a muted colour (line 2: counts, speed, the
// file; why it waits). Right-aligned, the object and the detail are elided first; the full
// text is in the tooltip and the accessible name/description.
//
// Looks: working = a fluent ring (an arc whose length and speed ease, gradient along it, in the
// stage colour, cross-faded when the stage changes); known progress = the ring fills clockwise
// (with a light sweeping along it); waiting = a breathing ring with a pause sign (nothing
// spins); stopping = a slow arc around a stop square; paused = a still pause sign; done = the
// ring closes into a check mark, which fades to the idle look; failed = the error colour, one
// short shake and "!"; idle = a thin quiet ring and no text.
//
// Behaviour: the ring starts within one frame of a busy activity; a new state's text appears
// only after it has lasted 300 ms (Stopping, Copying, Done and Failed at once), so short stages
// do not flicker; text is refreshed at most 4 times a second. One timer drives everything and
// runs only while something moves and the widget is visible (not hidden, not minimised): 60
// frames a second while the arc turns or something fades, 30 for the determinate ring, 10 for
// breathing and for time-outs alone. A Done that has gone back to idle and is sent again stays
// idle; another Done (or Failed) of the same kind is shown for its own time.
// Reduced motion (Windows animations off, or setReducedMotion): the ring steps instead of
// spinning (2 steps a second), no fades, no shake.
class BusyIndicator : public QWidget
{
    Q_OBJECT
public:
    explicit BusyIndicator(QWidget *parent = nullptr);

    void setActivity(const BusyActivity &a);
    // The activity received last / the one shown now (it lags by the flicker rule).
    BusyActivity activity() const { return m_latest; }
    BusyActivity shown() const { return m_shown; }

    // Line 1 and line 2 (empty when there is none), as shown when there is room enough.
    // stageMs: how long the state has lasted (some details grow with it).
    static QString caption(const BusyActivity &a);
    static QString detail(const BusyActivity &a, qint64 stageMs = 0);
    // Line 1 in two parts: the action ("Копіювання") and its object ("Projects › @Qt").
    static QPair<QString, QString> captionParts(const BusyActivity &a);
    // Line 2 in parts, most important first (the last ones are elided first).
    static QStringList detailParts(const BusyActivity &a, qint64 stageMs = 0);
    // Why it waits, one text per reason, in the order of importance.
    static QStringList reasonTexts(const BusyActivity &a);
    // The noun of a job: "перевірка змін" (nominative) or "перевірку змін" (accusative);
    // background: "фонова перевірка змін" (Checking only).
    static QString jobNoun(BusyActivity::Kind k, bool accusative = false, bool background = false);
    // The ring colour of a kind (from activity::color and the theme).
    static QColor kindColor(BusyActivity::Kind k);
    // The keyboard focus ring (the theme's accent, as the style's focus of other widgets) and
    // the fill under the mouse / while pressed (that accent, translucent).
    static QColor focusColor();
    static QColor hoverFill(bool pressed);

    // Line 1 and line 2 elided to width as paint() draws them (the action stays readable).
    QString elidedCaption(int width) const;
    QString elidedDetail(int width) const;

    void setRingSize(int px);   // logical px, default 26
    int ringSize() const { return m_ring; }
    // Off: animations as Windows says (SPI_GETCLIENTAREAANIMATION); on: stepwise, no fades.
    void setReducedMotion(bool on);
    bool reducedMotion() const { return m_reduced; }

    // Whether the keyboard focus ring is drawn (focus by Tab, Backtab or a shortcut only).
    bool focusRingShown() const { return hasFocus() && m_focusRing; }
    // For tests: the animation timer runs; the ring moves (or breathes) now.
    bool timerActive() const { return m_timer.isActive(); }
    int timerInterval() const { return m_timer.isActive() ? m_timer.interval() : 0; }
    bool animating() const;
    // For tests and shots: a fixed animation time (ms) instead of the clock; -1 = the clock.
    void setFrozenTime(qint64 ms);

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

signals:
    void clicked();

protected:
    void paintEvent(QPaintEvent *) override;
    void showEvent(QShowEvent *) override;
    void hideEvent(QHideEvent *) override;
    void mousePressEvent(QMouseEvent *e) override;
    void mouseReleaseEvent(QMouseEvent *e) override;
    void keyPressEvent(QKeyEvent *e) override;
    void enterEvent(QEnterEvent *) override;
    void leaveEvent(QEvent *) override;
    void focusInEvent(QFocusEvent *) override;
    void focusOutEvent(QFocusEvent *) override;
    bool eventFilter(QObject *o, QEvent *e) override;
    void changeEvent(QEvent *e) override;

private:
    enum class Look { Idle, Spin, Determinate, Waiting, Stopping, Paused, Queued, Done, Failed };
    static Look lookOf(const BusyActivity &a);

    void tick();
    // fresh: a new result of the same kind (its own time, the look starts again).
    void commit(const BusyActivity &a, bool fresh = false);
    void refreshText();
    void updateTimer();
    bool transitioning() const;   // a fade, the check mark, the shake runs now
    int frameInterval() const;
    qint64 now() const;
    QRectF ringRect() const;
    QRect textRect() const;
    void paintRing(QPainter &p, const QRectF &r, qint64 t);
    void paintText(QPainter &p);
    QColor ringColor(qint64 t) const;
    QFont captionFont(bool bold) const;
    QFont detailFont() const;

    BusyActivity m_latest;       // received last
    BusyActivity m_shown;        // what the text and look show
    qint64 m_latestSince = 0;    // when m_latest's kind began (ms of m_clock)
    qint64 m_shownSince = 0;     // when m_shown's kind began
    qint64 m_textAt = -100000;   // last text refresh
    bool m_textDirty = false;
    BusyActivity m_fadedDone;    // the Done that went back to idle by itself

    // Visual state.
    Look m_look = Look::Idle;
    Look m_prevLook = Look::Idle;
    qint64 m_lookAt = -100000;   // when m_look began
    QColor m_color, m_fromColor;
    qint64 m_colorAt = -100000;
    double m_frac = -1, m_fracFrom = -1, m_fracTo = -1;
    qint64 m_fracAt = 0;
    qint64 m_spinStart = 0;      // phase origin of the indeterminate arc
    qint64 m_settleAt = -1;      // busy -> idle: the arc ends its turn, then fades

    // Text (after the flicker rule and the 4/s limit).
    QString m_action, m_object, m_detail, m_tooltip;
    QString m_oldAction, m_oldObject, m_oldDetail;
    qint64 m_textChangedAt = -100000;

    QTimer m_timer;
    QElapsedTimer m_clock;
    qint64 m_frozen = -1;
    int m_ring = 26;
    bool m_reduced = false;
    bool m_reducedForced = false;
    bool m_hover = false;
    bool m_pressed = false;
    bool m_focusRing = false;    // focus came from the keyboard: its ring is drawn
    bool m_minimized = false;
    QWidget *m_watched = nullptr;   // the top-level window, for minimise
};
