/*
 * LocalStorage - project folders backup to an external drive
 * File:    setlistmodel.h
 * Author:  Astor
 * Created: 04.12.2026   Version: 1.1   Modified: 04.12.2026
 */
#pragma once

#include <QAbstractListModel>
#include <QColor>
#include <QStyledItemDelegate>

class Controller;
struct BackupSet;

// One-line status of a set and its colour.
struct StatusView {
    QString text;
    QColor color;
};
StatusView statusOf(const Controller *c, const BackupSet &s);
// The share done in whole percent, 0..100 (never above 100: files added while it runs); 0
// when the total is not known.
int percentOf(double done, double total);

// List of sets for the main window.
class SetListModel : public QAbstractListModel
{
    Q_OBJECT
public:
    enum Roles { IdRole = Qt::UserRole + 1, StatusTextRole, StatusColorRole, ModeRole };
    explicit SetListModel(Controller *c, QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    void reload();
    void refreshRow(const QString &id);
    int rowOf(const QString &id) const;

private:
    Controller *m_c;
};

// Draws a set as a two-line card with a status dot.
class SetDelegate : public QStyledItemDelegate
{
    Q_OBJECT
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    void paint(QPainter *p, const QStyleOptionViewItem &opt, const QModelIndex &idx) const override;
    QSize sizeHint(const QStyleOptionViewItem &opt, const QModelIndex &idx) const override;

    // The colour the style really fills a row with in opt's state (a selected row: the
    // highlight as drawn, e.g. pale under the classic light look's platform style).
    static QColor rowBackground(const QStyleOptionViewItem &opt);
    // want if it reaches `min` contrast on bg, else alt1 if it does, else the better of the two.
    static QColor readableOn(const QColor &want, const QColor &bg, const QColor &alt1,
                             const QColor &alt2, double min = 4.5);
    // WCAG contrast ratio of two opaque colours.
    static double contrast(const QColor &a, const QColor &b);
    // The category's name elided to what the mode (right-aligned on the same line, in
    // modeFont) leaves of width.
    static QString elidedName(const QString &name, const QString &mode, int width,
                              const QFont &nameFont, const QFont &modeFont);
};
