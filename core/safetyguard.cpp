/*
 * LocalStorage - project folders backup to an external drive
 * File:    safetyguard.cpp
 * Author:  Astor
 * Created: 04.12.2026   Version: 1.1   Modified: 04.12.2026
 */
#include "safetyguard.h"
#include "format.h"

#include <QDir>

Verdict SafetyGuard::check(const Plan &plan, qint64 bytesFree)
{
    Verdict v;
    if (!plan.valid()) {
        v.ok = false;
        v.reasons << plan.error;
        return v;
    }
    const qint64 need = plan.bytesToCopy() + kSpaceReserve;
    if (plan.bytesToCopy() > 0 && need > bytesFree) {
        v.ok = false;
        v.reasons << QString("Недостатньо місця на диску: потрібно %1, вільно %2.")
                         .arg(fmt::size(need), fmt::size(bytesFree));
    }
    if (plan.manifestCount >= kMinFiles) {
        const int touched = plan.remove.size() + plan.copyChanged.size();
        const double frac = double(touched) / plan.manifestCount;
        if (frac > kChangeThreshold) {
            v.needConfirm = true;
            v.reasons << QString("Змінено або видалено %1 з %2 файлів копії (%3 %). Так буває "
                                 "після масової зміни файлів, випадкового видалення або дії "
                                 "шифрувальника. Перевірте план, перш ніж продовжувати.")
                             .arg(touched).arg(plan.manifestCount)
                             .arg(qRound(frac * 100));
        }
    }
    if (!plan.tooLarge.isEmpty())
        v.reasons << QString("%1 понад 4 ГБ не поміститься на диск FAT32 і буде пропущено. "
                             "Відформатуйте диск у exFAT або NTFS.")
                         .arg(fmt::files(plan.tooLarge.size()));
    v.reasons << plan.conflicts;
    for (const QString &src : plan.missingSources)
        v.reasons << QString("Теку не знайдено: %1. Її пропущено, копію на диску не змінено.")
                         .arg(QDir::toNativeSeparators(src));
    if (!plan.scanErrors.isEmpty())
        v.reasons << QString("Не вдалося прочитати %1 - перелік на вкладці «Помилки читання» "
                             "плану синхронізації.")
                         .arg(fmt::plural(plan.scanErrors.size(), "теку", "теки", "тек"));
    return v;
}
