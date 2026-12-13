/*
 * LocalStorage - project folders backup to an external drive
 * File:    folderpicker.h
 * Author:  Astor
 * Created: 12.12.2026   Version: 1.0   Modified: 12.12.2026
 */
#pragma once

#include <QStringList>

class QWidget;

// Folder dialog in which several folders can be chosen at once (Ctrl/Shift + click).
// On Windows it is the system dialog (QFileDialog picks only one folder); elsewhere it
// falls back to QFileDialog. Returns paths with '/', empty when cancelled.
QStringList pickFolders(QWidget *parent, const QString &title, const QString &startDir = {});
