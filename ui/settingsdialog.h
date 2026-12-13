/*
 * LocalStorage - project folders backup to an external drive
 * File:    settingsdialog.h
 * Author:  Astor
 * Created: 04.12.2026   Version: 1.2   Modified: 13.12.2026
 */
#pragma once

#include <QDialog>

class Controller;
struct ActivityInfo;
class QCheckBox;
class QComboBox;
class QLineEdit;
class QSpinBox;
class QPushButton;

// Autostart, tray, reminders, the computer's name, the look and the background check of
// changes.
class SettingsDialog : public QDialog
{
    Q_OBJECT
public:
    explicit SettingsDialog(Controller *c, QWidget *parent = nullptr);
    void accept() override;

    // «Перезапустити зараз»: what runs that a restart must not cut short («синхронізація»,
    // «перенесення теки», «перевірка змін» the user asked for, ...), empty when it may (nothing
    // runs, only a background check or a verification of the copy, which just stop).
    static QString restartBlockedBy(const ActivityInfo &a);

private:
    Controller *m_c;
    QCheckBox *m_autostart, *m_tray, *m_notify;
    QSpinBox *m_remind, *m_checkAge;
    QComboBox *m_checkMode, *m_look;
    QLineEdit *m_computer;
    QPushButton *m_restart;

    void restartNow();
};
