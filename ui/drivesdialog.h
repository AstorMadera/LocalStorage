/*
 * LocalStorage - project folders backup to an external drive
 * File:    drivesdialog.h
 * Author:  Astor
 * Created: 04.12.2026   Version: 1.1   Modified: 04.12.2026
 */
#pragma once

#include "types.h"

#include <QDialog>

class Controller;
class QPushButton;
class QTableWidget;

// Lists volumes; marks a backup drive, ejects it, imports sets from it.
class DrivesDialog : public QDialog
{
    Q_OBJECT
public:
    explicit DrivesDialog(Controller *c, QWidget *parent = nullptr);
    // Explains drive optimization (defragmentation), asks, and starts it.
    static void optimize(Controller *c, const DriveInfo &d, QWidget *parent);

private:
    void fill();
    void updateButtons();
    int currentRow() const;
    Controller *m_c;
    QTableWidget *m_table;
    QPushButton *m_mark, *m_eject, *m_import, *m_optimize;
};
