/*
 * LocalStorage - project folders backup to an external drive
 * File:    scheduleedit.h
 * Author:  Astor
 * Created: 04.12.2026   Version: 1.1   Modified: 04.12.2026
 */
#pragma once

#include "backupset.h"

#include <QWidget>

class QComboBox;
class QLabel;
class QSpinBox;
class QTimeEdit;

// One-line schedule picker shared by the editor and the main window. Its editors take the
// mouse wheel only while they have the focus: in a scrolling pane the wheel scrolls the pane.
class ScheduleEdit : public QWidget
{
    Q_OBJECT
public:
    explicit ScheduleEdit(QWidget *parent = nullptr);

    void setFrom(const BackupSet &s);
    void applyTo(BackupSet &s) const;

signals:
    void changed();

protected:
    bool eventFilter(QObject *o, QEvent *e) override;

private:
    void updateVisibility();

    QComboBox *m_kind;
    QSpinBox *m_hours;
    QComboBox *m_weekday;
    QLabel *m_atLabel;
    QTimeEdit *m_at;
    bool m_loading = false;
};
