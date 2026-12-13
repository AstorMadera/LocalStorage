/*
 * LocalStorage - project folders backup to an external drive
 * File:    format.cpp
 * Author:  Astor
 * Created: 04.12.2026   Version: 1.1   Modified: 04.12.2026
 */
#include "format.h"

#include <QLocale>

namespace fmt {
static QLocale uk()
{
    return QLocale(QLocale::Ukrainian, QLocale::Ukraine);
}

QString size(qint64 bytes)
{
    static const char *units[] = {"Б", "КБ", "МБ", "ГБ", "ТБ"};
    double v = double(bytes);
    int u = 0;
    while (v >= 1024.0 && u < 4) {
        v /= 1024.0;
        ++u;
    }
    const int prec = (u == 0 || v >= 100) ? 0 : 1;
    return QString("%1 %2").arg(uk().toString(v, 'f', prec), QString::fromUtf8(units[u]));
}

QString duration(qint64 ms)
{
    qint64 s = ms / 1000;
    if (s < 1)
        return "менше секунди";
    if (s < 60)
        return QString("%1 с").arg(s);
    const qint64 m = s / 60;
    s %= 60;
    if (m < 60)
        return s ? QString("%1 хв %2 с").arg(m).arg(s) : QString("%1 хв").arg(m);
    return QString("%1 год %2 хв").arg(m / 60).arg(m % 60);
}

QString when(const QDateTime &t)
{
    if (!t.isValid())
        return "ніколи";
    const QDate today = QDate::currentDate();
    const QString hm = t.toString("HH:mm");
    if (t.date() == today)
        return "сьогодні " + hm;
    if (t.date() == today.addDays(-1))
        return "вчора " + hm;
    if (t.date().year() == today.year())
        return uk().toString(t.date(), "d MMM") + " " + hm;
    return uk().toString(t.date(), "d MMM yyyy");
}

QString plural(int n, const char *one, const char *few, const char *many)
{
    const int a = qAbs(n) % 100;
    const int b = a % 10;
    const char *w = many;
    if (a < 11 || a > 14) {
        if (b == 1)
            w = one;
        else if (b >= 2 && b <= 4)
            w = few;
    }
    return QString("%1 %2").arg(uk().toString(n), QString::fromUtf8(w));
}

QString files(int n)
{
    return plural(n, "файл", "файли", "файлів");
}

} // namespace fmt
