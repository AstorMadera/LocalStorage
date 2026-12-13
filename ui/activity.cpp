/*
 * LocalStorage - project folders backup to an external drive
 * File:    activity.cpp
 * Author:  Astor
 * Created: 12.12.2026   Version: 1.0   Modified: 13.12.2026
 */
#include "activity.h"
#include "controller.h"
#include "theme.h"

#include <QPainter>
#include <QPainterPath>

namespace activity {

bool spins(Mark m)
{
    return m == Scan || m == Compare || m == Copy || m == Remove || m == Finish || m == Verify;
}

QColor color(Mark m)
{
    // The stage colours are fixed; on the dark look lighter ones, >= 4.5:1 against the dark
    // Base, AlternateBase and Button (#2A2D32, #2F3237, #33373D).
    if (theme::scheme() == theme::Scheme::Dark) {
        switch (m) {
        case Compare:
            return QColor(0x4C, 0xC2, 0xCF);   // teal
        case Copy:
        case Done:
            return QColor(0x62, 0xC2, 0x77);   // green
        case Remove:
            return QColor(0xEE, 0x9A, 0x4C);   // orange
        case Finish:
            return QColor(0xB9, 0x8F, 0xE0);   // purple
        case Verify:
            return QColor(0xEC, 0x7D, 0xB6);   // magenta
        case Error:
            return QColor(0xF0, 0x8A, 0x7B);   // red
        default:
            break;   // the theme's own colours: already for the dark look
        }
    }
    // Light: the same hues, dark enough to be read as text: >= 4.5:1 against the classic
    // window (#F0F0F0) and white (the darkest of them only as much as needed).
    switch (m) {
    case Scan:
        return theme::other;                  // blue
    case Compare:
        return QColor(0x19, 0x77, 0x82);      // teal
    case Copy:
        return QColor(0x2F, 0x7A, 0x40);      // green
    case Remove:
        return QColor(0xA1, 0x5A, 0x1D);      // orange
    case Finish:
        return QColor(0x89, 0x54, 0xB2);      // purple
    case Verify:
        return QColor(0xB9, 0x3A, 0x7F);      // magenta
    case Paused:
        return theme::warn;
    case Done:
        return QColor(0x2F, 0x7A, 0x40);
    case Error:
        return QColor(0xC6, 0x3B, 0x2F);
    case Queued:
    case Waiting:
    case None:
        break;
    }
    return theme::muted;
}

QColor errorSign()
{
    // White on the light look's red (5.1:1); on the dark look's lighter red white would be
    // 2.4:1, so the sign is near-black there (6.9:1).
    return theme::scheme() == theme::Scheme::Dark ? QColor(0x1B, 0x1D, 0x21) : QColor(Qt::white);
}

QString text(Mark m)
{
    switch (m) {
    case Queued:
        return "у черзі";
    case Waiting:
        return "чекає своєї черги";
    case Scan:
        return "перевірка: перегляд файлів на комп'ютері";
    case Compare:
        return "перевірка: порівняння з копією на диску";
    case Copy:
        return "копіювання";
    case Remove:
        return "прибирання з копії файлів, видалених на комп'ютері";
    case Finish:
        return "завершення: зберігаю список файлів копії";
    case Verify:
        return "перевірка копії на диску";
    case Paused:
        return "призупинено";
    case Done:
        return "синхронізовано без помилок";
    case Error:
        return "є помилки - звіт у контекстному меню";
    case None:
        break;
    }
    return QString();
}

QString stageText(const SetState &st, Mark m)
{
    if (m == Finish && st.phase == SetState::Verifying)
        return "завершення перевірки копії: зберігаю контрольні суми";
    if (st.phase == SetState::Checking && !st.userCheck && (m == Scan || m == Compare))
        return "фонова " + text(m);
    return text(m);
}

QString foldersText(const QStringList &folders, int max)
{
    if (folders.size() <= max)
        return folders.join(", ");
    return folders.mid(0, max).join(", ") + QString(" і ще %1").arg(folders.size() - max);
}

QString where(const QString &setName, const QString &folder, const QStringList &runFolders)
{
    // As the activity indicator writes it: "Projects › @Qt".
    if (!folder.isEmpty())
        return setName + QString::fromUtf8(" › ") + folder;
    if (!runFolders.isEmpty())
        return QString("%1 (%2)").arg(setName, foldersText(runFolders));
    return setName;
}

Mark ofState(const SetState &st, bool paused)
{
    if (st.phase == SetState::Checking && st.idleWait)
        return Waiting;   // the check waits for the computer to become idle
    switch (st.phase) {
    case SetState::Queued:
        return Queued;
    case SetState::Verifying:
        if (st.stage == Progress::Finish)
            return Finish;   // the new checksums go into the manifest
        return paused ? Paused : Verify;
    case SetState::Checking:
    case SetState::Preparing:
    case SetState::Running: {
        Mark m = Scan;
        switch (st.stage) {
        case Progress::Compare:
            m = Compare;
            break;
        case Progress::Copy:
            m = Copy;
            break;
        case Progress::Remove:
            m = Remove;
            break;
        case Progress::Finish:
            m = Finish;
            break;
        default:
            break;
        }
        if (paused && st.phase == SetState::Running && (m == Copy || m == Remove))
            m = Paused;
        return m;
    }
    case SetState::Idle:
        return paused ? Paused : None;   // a paused category
    }
    return None;
}

void paint(QPainter *p, const QRectF &r, Mark m, int angle)
{
    if (m == None)
        return;
    p->save();
    p->setRenderHint(QPainter::Antialiasing);
    const qreal s = qMin(r.width(), r.height());
    const QRectF box(r.center().x() - s / 2, r.center().y() - s / 2, s, s);
    const qreal w = qMax<qreal>(1.6, s * 0.15);
    const QRectF ring = box.adjusted(w, w, -w, -w);
    QColor c = color(m);

    if (spins(m)) {
        QColor faint = c;
        faint.setAlpha(55);
        p->setPen(QPen(faint, w));
        p->drawEllipse(ring);
        p->setPen(QPen(c, w, Qt::SolidLine, Qt::RoundCap));
        p->drawArc(ring, -angle * 16, 110 * 16);
    } else if (m == Queued) {
        p->setPen(QPen(c, w * 0.8, Qt::DotLine, Qt::RoundCap));
        p->drawEllipse(ring);
    } else if (m == Waiting) {
        QColor faint = c;
        faint.setAlpha(90);
        p->setPen(QPen(faint, w * 0.8));
        p->drawEllipse(ring);
        p->setPen(Qt::NoPen);
        p->setBrush(c);
        p->drawEllipse(box.center(), s * 0.14, s * 0.14);
    } else if (m == Paused) {
        p->setPen(Qt::NoPen);
        p->setBrush(c);
        const qreal bw = s * 0.18, bh = s * 0.56;
        p->drawRoundedRect(QRectF(box.center().x() - bw * 1.4, box.center().y() - bh / 2, bw, bh),
                           1, 1);
        p->drawRoundedRect(QRectF(box.center().x() + bw * 0.4, box.center().y() - bh / 2, bw, bh),
                           1, 1);
    } else if (m == Done) {
        QPainterPath tick;
        tick.moveTo(box.left() + s * 0.2, box.top() + s * 0.52);
        tick.lineTo(box.left() + s * 0.42, box.top() + s * 0.74);
        tick.lineTo(box.left() + s * 0.82, box.top() + s * 0.28);
        p->setPen(QPen(c, w * 1.15, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p->drawPath(tick);
    } else if (m == Error) {
        p->setPen(Qt::NoPen);
        p->setBrush(c);
        p->drawEllipse(box.adjusted(s * 0.06, s * 0.06, -s * 0.06, -s * 0.06));
        p->setBrush(errorSign());
        const qreal bw = s * 0.13;
        p->drawRoundedRect(QRectF(box.center().x() - bw / 2, box.top() + s * 0.22, bw, s * 0.36),
                           bw / 2, bw / 2);
        p->drawEllipse(QPointF(box.center().x(), box.top() + s * 0.72), bw * 0.6, bw * 0.6);
    }
    p->restore();
}

QPixmap pixmap(Mark m, int angle, int size, qreal dpr)
{
    QPixmap pm(QSize(size, size) * dpr);
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    paint(&p, QRectF(0, 0, size, size), m, angle);
    return pm;
}

QString legend(Mark m)
{
    return QString("<span style='color:%1'>&#9679;</span>&nbsp;%2").arg(color(m).name(), text(m));
}

} // namespace activity
