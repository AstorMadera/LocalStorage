/*
 * LocalStorage - project folders backup to an external drive
 * File:    previewdialog.h
 * Author:  Astor
 * Created: 04.12.2026   Version: 1.1   Modified: 04.12.2026
 */
#pragma once

#include "types.h"

#include <QDialog>

// Shows a plan and safety warnings before a manual sync.
class PreviewDialog : public QDialog
{
    Q_OBJECT
public:
    PreviewDialog(const QString &setName, const Plan &plan, const Verdict &v,
                  const DriveInfo &drive, bool keepDeleted, QWidget *parent = nullptr);
};
