/*
 * LocalStorage - project folders backup to an external drive
 * File:    scheduleedit.cpp
 * Author:  Astor
 * Created: 04.12.2026   Version: 1.1   Modified: 04.12.2026
 */
#include "scheduleedit.h"

#include <QComboBox>
#include <QEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QSpinBox>
#include <QTimeEdit>

namespace {
enum Kind { Manual, OnConnect, Hourly, Daily, Weekly };
}

ScheduleEdit::ScheduleEdit(QWidget *parent) : QWidget(parent)
{
    m_kind = new QComboBox;
    m_kind->addItems({"Лише за командою", "Щойно підключено диск", "Кожні", "Щодня", "Щотижня"});
    m_hours = new QSpinBox;
    m_hours->setRange(1, 24);
    m_hours->setSuffix(" год");
    m_weekday = new QComboBox;
    const QLocale uk(QLocale::Ukrainian);
    for (int d = 1; d <= 7; ++d)
        m_weekday->addItem(uk.dayName(d, QLocale::LongFormat));
    m_atLabel = new QLabel("о");
    m_at = new QTimeEdit;
    m_at->setDisplayFormat("HH:mm");

    auto *h = new QHBoxLayout(this);
    h->setContentsMargins(0, 0, 0, 0);
    h->addWidget(m_kind);
    h->addWidget(m_hours);
    h->addWidget(m_weekday);
    h->addWidget(m_atLabel);
    h->addWidget(m_at);
    h->addStretch();

    // Every change is saved at once: the wheel turns an editor only once it has the focus (a
    // click or Tab). Otherwise the wheel scrolls the details the editor is in.
    for (QWidget *w : {static_cast<QWidget *>(m_kind), static_cast<QWidget *>(m_hours),
                       static_cast<QWidget *>(m_weekday), static_cast<QWidget *>(m_at)}) {
        w->setFocusPolicy(Qt::StrongFocus);
        w->installEventFilter(this);
    }

    auto emitChanged = [this]() {
        updateVisibility();
        if (!m_loading)
            emit changed();
    };
    connect(m_kind, &QComboBox::currentIndexChanged, this, emitChanged);
    connect(m_hours, &QSpinBox::valueChanged, this, emitChanged);
    connect(m_weekday, &QComboBox::currentIndexChanged, this, emitChanged);
    connect(m_at, &QTimeEdit::timeChanged, this, emitChanged);
    updateVisibility();
}

bool ScheduleEdit::eventFilter(QObject *o, QEvent *e)
{
    if (e->type() == QEvent::Wheel) {
        auto *w = qobject_cast<QWidget *>(o);
        if (w && !w->hasFocus()) {
            e->ignore();   // not taken: Qt passes it on to the scroll area around
            return true;
        }
    }
    return QWidget::eventFilter(o, e);
}

void ScheduleEdit::setFrom(const BackupSet &s)
{
    m_loading = true;
    int k = Manual;
    if (s.mode == BackupSet::OnConnect)
        k = OnConnect;
    else if (s.mode == BackupSet::Scheduled)
        k = s.period == BackupSet::Hourly ? Hourly : s.period == BackupSet::Weekly ? Weekly : Daily;
    m_kind->setCurrentIndex(k);
    m_hours->setValue(s.everyHours);
    m_weekday->setCurrentIndex(s.weekday - 1);
    m_at->setTime(s.at);
    updateVisibility();
    m_loading = false;
}

void ScheduleEdit::applyTo(BackupSet &s) const
{
    switch (m_kind->currentIndex()) {
    case Manual:
        s.mode = BackupSet::Manual;
        break;
    case OnConnect:
        s.mode = BackupSet::OnConnect;
        break;
    case Hourly:
        s.mode = BackupSet::Scheduled;
        s.period = BackupSet::Hourly;
        break;
    case Daily:
        s.mode = BackupSet::Scheduled;
        s.period = BackupSet::Daily;
        break;
    case Weekly:
        s.mode = BackupSet::Scheduled;
        s.period = BackupSet::Weekly;
        break;
    }
    s.everyHours = m_hours->value();
    s.weekday = m_weekday->currentIndex() + 1;
    s.at = m_at->time();
}

void ScheduleEdit::updateVisibility()
{
    const int k = m_kind->currentIndex();
    m_hours->setVisible(k == Hourly);
    m_weekday->setVisible(k == Weekly);
    m_atLabel->setVisible(k == Daily || k == Weekly);
    m_at->setVisible(k == Daily || k == Weekly);
}
