/*
 * LocalStorage - project folders backup to an external drive
 * File:    setlistmodel.cpp
 * Author:  Astor
 * Created: 04.12.2026   Version: 1.1   Modified: 13.12.2026
 */
#include "setlistmodel.h"
#include "activity.h"
#include "controller.h"
#include "format.h"
#include "theme.h"

#include <QApplication>
#include <QHash>
#include <QImage>
#include <QPainter>

#include <cmath>

double SetDelegate::contrast(const QColor &a, const QColor &b)
{
    auto lum = [](const QColor &c) {
        auto ch = [](double v) {
            return v <= 0.03928 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4);
        };
        return 0.2126 * ch(c.redF()) + 0.7152 * ch(c.greenF()) + 0.0722 * ch(c.blueF());
    };
    const double x = lum(a), y = lum(b);
    return (qMax(x, y) + 0.05) / (qMin(x, y) + 0.05);
}

QColor SetDelegate::readableOn(const QColor &want, const QColor &bg, const QColor &alt1,
                               const QColor &alt2, double min)
{
    if (contrast(want, bg) >= min)
        return want;
    if (contrast(alt1, bg) >= min)
        return alt1;
    return contrast(alt2, bg) > contrast(alt1, bg) ? alt2 : alt1;
}

QColor SetDelegate::rowBackground(const QStyleOptionViewItem &opt)
{
    // What the style really draws: the classic light look's platform style fills a selected
    // row with a pale native colour, not with QPalette::Highlight; Fusion and the modern look
    // with their highlight. Drawn once per style, state and palette into a small image and
    // read in the middle (away from the modern look's accent bar and any focus frame).
    const QStyle *style = QApplication::style();
    const QPalette::ColorGroup cg = !(opt.state & QStyle::State_Enabled) ? QPalette::Disabled
                                    : (opt.state & QStyle::State_Active) ? QPalette::Active
                                                                         : QPalette::Inactive;
    const QStyle::State st = opt.state
                             & (QStyle::State_Selected | QStyle::State_Active
                                | QStyle::State_Enabled | QStyle::State_HasFocus
                                | QStyle::State_MouseOver);
    const QString key = QString("%1/%2/%3/%4")
                            .arg(quintptr(style))
                            .arg(int(st))
                            .arg(opt.palette.color(cg, QPalette::Highlight).rgba())
                            .arg(opt.palette.color(cg, QPalette::Base).rgba());
    static QHash<QString, QColor> cache;
    if (const auto it = cache.constFind(key); it != cache.cend())
        return *it;
    QStyleOptionViewItem o(opt);
    o.rect = QRect(0, 0, 80, 32);
    o.state = st;
    o.text.clear();
    o.icon = QIcon();
    o.features = QStyleOptionViewItem::None;
    QImage img(o.rect.size(), QImage::Format_ARGB32_Premultiplied);
    const QColor base = opt.palette.color(cg, QPalette::Base);
    img.fill(base);
    {
        QPainter ip(&img);
        style->drawPrimitive(QStyle::PE_PanelItemViewItem, &o, &ip, opt.widget);
    }
    QColor c = img.pixelColor(48, 16);
    c.setAlpha(255);
    cache.insert(key, c);
    return c;
}

int percentOf(double done, double total)
{
    return total > 0 ? qBound(0, int(100.0 * done / total), 100) : 0;
}

StatusView statusOf(const Controller *c, const BackupSet &s)
{
    const SetState st = c->state(s.id);
    const activity::Mark mark = activity::ofState(st, st.paused);
    // The folder after the action, as the indicator and the bottom panel put it after the
    // category ("Копіювання 45 %: @Qt"; the category is the row itself).
    const QString in = st.folder.isEmpty() ? QString() : ": " + st.folder;
    // A stage about the whole run: its folders.
    const QString run = !st.folder.isEmpty()       ? ": " + st.folder
                        : st.runFolders.isEmpty() ? QString()
                                                  : " (" + activity::foldersText(st.runFolders) + ")";
    if (st.phase == SetState::Running) {
        if (mark == activity::Paused)
            return {"Призупинено", theme::warn};
        switch (st.stage) {
        case Progress::Copy: {
            const int pct = percentOf(st.done, st.total);
            return {QString("Копіювання %1 %%2").arg(pct).arg(in), activity::color(mark)};
        }
        case Progress::Remove:
            return {"Прибирання видалених" + in, activity::color(mark)};
        case Progress::Finish:
            return {"Завершення" + run + ": зберігаю список файлів копії", activity::color(mark)};
        case Progress::Compare:
            return {"Підготовка синхронізації: порівняння з копією" + run + "...",
                    activity::color(mark)};
        default:
            return {"Підготовка синхронізації" + in + "...", activity::color(mark)};
        }
    }
    if (st.phase == SetState::Verifying) {
        if (mark == activity::Paused)
            return {"Перевірку копії призупинено", theme::warn};
        if (st.stage == Progress::Finish)
            return {"Завершення перевірки копії" + run + ": зберігаю контрольні суми",
                    activity::color(mark)};
        const int pct = st.total > 0 ? percentOf(st.done, st.total)
                                     : percentOf(st.files, st.filesTotal);
        return {QString("Перевірка копії %1 %%2").arg(pct).arg(in), activity::color(mark)};
    }
    if (st.phase == SetState::Queued)
        return {c->optimizing(s.driveUuid) ? "Категорія чекає: диск оптимізується" : "У черзі",
                theme::accent};
    if (st.paused)
        return {"Призупинено", theme::warn};
    if (c->optimizing(s.driveUuid))
        return {"Диск оптимізується...", theme::accent};
    if (st.phase == SetState::Checking && st.idleWait)
        return {"Фонова перевірка змін чекає, поки комп'ютер звільниться" + in, theme::muted};
    if (st.phase == SetState::Checking || st.phase == SetState::Preparing) {
        // Work the user asked for is worded apart from the background pass; the words are
        // those of the activity indicator and the progress panel.
        const QString lead = st.phase == SetState::Preparing ? "Підготовка синхронізації"
                             : st.userCheck                  ? "Перевірка змін"
                                                             : "Фонова перевірка змін";
        return {st.stage == Progress::Compare ? lead + ": порівняння з копією" + run + "..."
                                              : lead + in + "...",
                activity::color(mark)};
    }
    if (!s.enabled)
        return {"Вимкнено", theme::muted};
    if (s.sources.isEmpty())
        return {"Додайте теки з комп'ютера", theme::muted};
    if (!c->driveFor(s).isValid())
        return {QString("Диск «%1» не підключено").arg(s.driveLabel.isEmpty() ? "?" : s.driveLabel),
                theme::muted};
    if (s.lastStatus == "failed")
        return {"Помилка останнього запуску", theme::error};
    if (s.lastStatus == "stopped")
        return {"Зупинено: потрібне рішення", theme::warn};
    // The check: totals of the folders with a fresh result (some may not have one yet).
    if (!st.checkError.isEmpty()
        || (st.checkedFolders > 0 && st.failedFolders.size() == st.checkedFolders))
        return {"Помилка перевірки", theme::error};
    if (st.checkedFolders > 0 && (st.pendingFiles > 0 || st.pendingRemoved > 0 || st.pendingDirs > 0)) {
        QString t = "Є зміни: ";
        if (st.pendingFiles > 0)
            t += QString("%1, %2").arg(fmt::files(st.pendingFiles), fmt::size(st.pendingBytes));
        else if (st.pendingRemoved > 0)
            t += QString("видалено %1").arg(fmt::files(st.pendingRemoved));
        else
            t += QString("порожні теки: %1").arg(st.pendingDirs);
        return {t, theme::warn};
    }
    if (s.lastStatus == "partial")
        return {"Скопійовано з помилками", theme::warn};
    if (st.checked)
        return {"Актуально", theme::ok};
    if (st.checkedFolders > 0)
        return {QString("Є неперевірені теки: %1").arg(st.unchecked), theme::muted};
    return {"Не перевірено", theme::muted};
}

SetListModel::SetListModel(Controller *c, QObject *parent) : QAbstractListModel(parent), m_c(c) {}

int SetListModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : m_c->sets().size();
}

QVariant SetListModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() >= m_c->sets().size())
        return {};
    const BackupSet &s = m_c->sets().at(index.row());
    switch (role) {
    case Qt::DisplayRole:
        return s.name;
    case IdRole:
        return s.id;
    case StatusTextRole:
        return statusOf(m_c, s).text;
    case StatusColorRole:
        return statusOf(m_c, s).color;
    case ModeRole:
        return s.mode == BackupSet::OnConnect ? "при підключенні"
               : s.mode == BackupSet::Scheduled ? "за розкладом"
                                                : "за командою";
    }
    return {};
}

void SetListModel::reload()
{
    beginResetModel();
    endResetModel();
}

int SetListModel::rowOf(const QString &id) const
{
    for (int i = 0; i < m_c->sets().size(); ++i)
        if (m_c->sets().at(i).id == id)
            return i;
    return -1;
}

void SetListModel::refreshRow(const QString &id)
{
    const int r = rowOf(id);
    if (r >= 0)
        emit dataChanged(index(r), index(r));
}

QString SetDelegate::elidedName(const QString &name, const QString &mode, int width,
                               const QFont &nameFont, const QFont &modeFont)
{
    // The mode is right-aligned on the same line: the name gets what it leaves, measured
    // (a fixed allowance was too small for «при підключенні» in a larger font).
    const int modeW = mode.isEmpty() ? 0 : QFontMetrics(modeFont).horizontalAdvance(mode) + 10;
    return QFontMetrics(nameFont).elidedText(name, Qt::ElideRight, qMax(0, width - modeW));
}

QSize SetDelegate::sizeHint(const QStyleOptionViewItem &opt, const QModelIndex &) const
{
    const int h = opt.fontMetrics.height();
    return QSize(240, 2 * h + 22);
}

void SetDelegate::paint(QPainter *p, const QStyleOptionViewItem &opt, const QModelIndex &idx) const
{
    QStyleOptionViewItem o(opt);
    initStyleOption(&o, idx);
    o.text.clear();
    QApplication::style()->drawControl(QStyle::CE_ItemViewItem, &o, p, o.widget);

    p->save();
    p->setRenderHint(QPainter::Antialiasing);
    const QRect r = opt.rect.adjusted(14, 8, -10, -8);
    const bool selected = opt.state & QStyle::State_Selected;
    const QPalette::ColorGroup cg = !(opt.state & QStyle::State_Enabled) ? QPalette::Disabled
                                    : (opt.state & QStyle::State_Active) ? QPalette::Active
                                                                         : QPalette::Inactive;
    const QColor dot = idx.data(SetListModel::StatusColorRole).value<QColor>();
    // Every look, one rule: on a selected row each text keeps its colour when it is readable
    // on what the style really drew there (>= 4.5:1), otherwise it takes the highlighted text
    // colour (or the text colour, whichever reads better). The status dot needs 3:1, else it
    // gets a ring in the text colour.
    const QColor bg = selected ? rowBackground(opt) : QColor();
    auto readable = [&](const QColor &want, double min = 4.5) {
        return selected ? readableOn(want, bg, opt.palette.color(cg, QPalette::HighlightedText),
                                     opt.palette.color(cg, QPalette::Text), min)
                        : want;
    };
    const QColor textColor = readable(opt.palette.color(cg, QPalette::Text));

    const int fh = opt.fontMetrics.height();
    const QPointF dotAt(r.left() + 4, r.top() + fh / 2.0);
    if (selected && contrast(dot, bg) < 3.0)
        p->setPen(QPen(textColor, 1.5));
    else
        p->setPen(Qt::NoPen);
    p->setBrush(dot);
    p->drawEllipse(dotAt, 4.5, 4.5);

    QFont bold = opt.font;
    bold.setWeight(QFont::DemiBold);
    p->setFont(bold);
    p->setPen(textColor);
    const QRect nameRect(r.left() + 16, r.top(), r.width() - 16, fh);
    const QString mode = idx.data(SetListModel::ModeRole).toString();
    QFont small = opt.font;
    small.setPointSizeF(opt.font.pointSizeF() * 0.9);
    p->drawText(nameRect, Qt::AlignLeft | Qt::AlignVCenter,
                elidedName(idx.data().toString(), mode, nameRect.width(), bold, small));
    p->setFont(small);
    p->setPen(readable(theme::muted));
    p->drawText(nameRect, Qt::AlignRight | Qt::AlignVCenter, mode);

    p->setPen(readable(dot == theme::muted ? opt.palette.color(cg, QPalette::PlaceholderText)
                                           : dot));
    const QRect stRect(r.left() + 16, r.top() + fh + 4, r.width() - 16, fh);
    p->drawText(stRect, Qt::AlignLeft | Qt::AlignVCenter,
                QFontMetrics(small).elidedText(idx.data(SetListModel::StatusTextRole).toString(),
                                               Qt::ElideRight, stRect.width()));
    p->restore();
}
