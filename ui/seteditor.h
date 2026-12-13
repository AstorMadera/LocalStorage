/*
 * LocalStorage - project folders backup to an external drive
 * File:    seteditor.h
 * Author:  Astor
 * Created: 04.12.2026   Version: 1.1   Modified: 04.12.2026
 */
#pragma once

#include "backupset.h"

#include <QDialog>

class Controller;
class QButtonGroup;
class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPlainTextEdit;
class ScheduleEdit;

// Creates and edits a set.
class SetEditor : public QDialog
{
    Q_OBJECT
public:
    SetEditor(Controller *c, const BackupSet &s, bool isNew, QWidget *parent = nullptr);
    BackupSet result() const { return m_set; }

    static QString safeFolderName(QString name);
    static QStringList detectPresets(const QString &dir);

protected:
    void dragEnterEvent(QDragEnterEvent *e) override;
    void dropEvent(QDropEvent *e) override;

private:
    void fillDrives();
    void addSource(const QString &path);
    void updateEnabled();
    void accept() override;

    Controller *m_c;
    BackupSet m_set;
    bool m_targetEdited = false;
    QLineEdit *m_name, *m_target;
    QListWidget *m_sources;
    QComboBox *m_drive, *m_deleted;
    QComboBox *m_versions = nullptr;   // keepVersions: 0 (not kept), 1, 3, 5, 10
    ScheduleEdit *m_schedule;
    QPlainTextEdit *m_excludes;
    QCheckBox *m_verify, *m_enabled;
    QLabel *m_driveHint, *m_autoHint;
};
