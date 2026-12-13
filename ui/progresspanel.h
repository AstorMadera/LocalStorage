/*
 * LocalStorage - project folders backup to an external drive
 * File:    progresspanel.h
 * Author:  Astor
 * Created: 04.12.2026   Version: 1.2   Modified: 12.12.2026
 */
#pragma once

#include <QElapsedTimer>
#include <QFrame>

class Controller;
class QLabel;
class QProgressBar;
class QPushButton;
class QTimer;

// What the program is doing now: the stage of a check, sync or verification of the copy
// (with a rotor of the stage's colour), the folder and file, progress with speed and time
// left, pause and cancel.
// Checks that end quickly are not shown, so the panel does not flash. The rotor turns only
// while the panel is shown and the window is not minimised.
class ProgressPanel : public QFrame
{
    Q_OBJECT
public:
    explicit ProgressPanel(Controller *c, QWidget *parent = nullptr);
    void update(const QString &setId);
    void finish();
    // The stage's mark turns (update() sets it); its timer runs only while the panel is shown
    // and the window is not minimised - spinning() says whether it runs now.
    void setSpinning(bool on);
    bool spinning() const;

protected:
    void showEvent(QShowEvent *e) override;
    void hideEvent(QHideEvent *e) override;
    bool eventFilter(QObject *o, QEvent *e) override;

private:
    void setBarColor(const QColor &c);
    void updateSpin();

    Controller *m_c;
    QLabel *m_icon, *m_title, *m_speed, *m_file;
    QProgressBar *m_bar;
    QPushButton *m_pause, *m_cancel;
    QTimer *m_spin;
    bool m_wantSpin = false;
    QWidget *m_watched = nullptr;   // the top-level window, for minimise
    int m_angle = 0;
    int m_mark = 0;
    QString m_setId;
    int m_stage = -1;
    bool m_hintArmed = false;   // the "may take a while" of the last stage is due
    QElapsedTimer m_seen;    // since this job was first reported
    QElapsedTimer m_clock;   // copy speed
    qint64 m_lastDone = 0;
    qint64 m_lastMs = 0;
    double m_rate = 0;
    QString m_barCss;
};
