/*
 * LocalStorage - project folders backup to an external drive
 * File:    historydialog.h
 * Author:  Astor
 * Created: 04.12.2026   Version: 1.2   Modified: 12.12.2026
 */
#pragma once

#include "types.h"

#include <QDialog>

class Controller;
class QLabel;
class QPushButton;
class QTableWidget;
class QTreeWidget;
class QTreeWidgetItem;

// Run history: the runs, then the report of the selected one. Errors are listed one per
// row; the context menu (or a double click) shows the file in Explorer, on this computer or
// its copy on the drive. Verifications of the copy are listed too: their problems, then their
// notes (extra files, files not checked by contents); the latest verification of a category
// with damaged or missing files can be repaired from here («Виправити»).
class HistoryDialog : public QDialog
{
    Q_OBJECT
public:
    explicit HistoryDialog(Controller *c, const QString &setId = {}, QWidget *parent = nullptr);

private:
    void showRun(int row);
    void showInExplorer(QTreeWidgetItem *item, bool onDrive);

    Controller *m_c;
    QVector<RunResult> m_runs;
    QTableWidget *m_table;
    QLabel *m_summary;
    QTreeWidget *m_errors;
    QLabel *m_hint;
    QPushButton *m_repair;
    int m_row = -1;
};
