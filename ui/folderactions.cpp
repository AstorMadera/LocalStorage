/*
 * LocalStorage - project folders backup to an external drive
 * File:    folderactions.cpp
 * Author:  Astor
 * Created: 13.12.2026   Version: 1.0   Modified: 13.12.2026
 */
#include "folderactions.h"
#include "engine.h"
#include "format.h"
#include "seteditor.h"

#include <QDir>
#include <QFileInfo>
#include <QMessageBox>
#include <QPushButton>
#include <QWidget>

// ---------------------------------------------------------------------------------------
// Rules
// ---------------------------------------------------------------------------------------

namespace folderactions {

static QString withSlash(const QString &p)
{
    return p.endsWith('/') ? p : p + '/';
}

QString folderProblem(const QStringList &cleanSources, const QString &clean, const DriveInfo &d,
                      const QString &copyRoot, Folders whose)
{
    const bool wizard = whose == Folders::Wizard;
    for (const QString &c : cleanSources) {
        if (c.compare(clean, Qt::CaseInsensitive) == 0)
            return wizard ? "вже є в списку" : "вже є в категорії";
        if (withSlash(clean).startsWith(withSlash(c), Qt::CaseInsensitive))
            return "вже копіюється у складі " + QDir::toNativeSeparators(c);
        if (withSlash(c).startsWith(withSlash(clean), Qt::CaseInsensitive))
            return "містить теку " + QDir::toNativeSeparators(c)
                   + (wizard ? ", яка вже є в списку; спершу приберіть її"
                             : ", яка вже є в категорії; спершу приберіть її");
    }
    if (d.isValid()) {
        if (withSlash(QDir::cleanPath(copyRoot)).startsWith(withSlash(clean), Qt::CaseInsensitive))
            return wizard ? "у ній лежатиме сама копія на диску для копій"
                          : "у ній лежить сама копія на диску для копій";
        // Its copy would be on the same drive: no copy at all when the drive fails.
        const QString root = QDir::cleanPath(QDir::fromNativeSeparators(d.root.trimmed()));
        if (withSlash(clean).startsWith(withSlash(root), Qt::CaseInsensitive))
            return "лежить на самому диску для копій";
    }
    return {};
}

QString folderProblem(const BackupSet &s, const QString &clean, const DriveInfo &d)
{
    QStringList sources;
    for (const QString &src : s.sources)
        sources << QDir::cleanPath(src);
    return folderProblem(sources, clean, d, d.isValid() ? Engine::destRoot(s, d) : QString(),
                         Folders::Category);
}

BackupSet newCategory(const QVector<DriveInfo> &markedDrives, const QStringList &folders)
{
    BackupSet s;
    s.mode = BackupSet::OnConnect;
    const auto &drives = markedDrives;
    if (!drives.isEmpty()) {
        s.driveUuid = drives.first().uuid;
        s.driveLabel = drives.first().label;
    }
    for (const QString &f : folders)
        s.sources << QDir::fromNativeSeparators(f);
    if (!folders.isEmpty()) {
        s.name = QFileInfo(QDir::cleanPath(folders.first())).fileName();
        s.targetDir = SetEditor::safeFolderName(s.name);
        QStringList found;
        for (const QString &f : folders)
            for (const QString &p : SetEditor::detectPresets(f))
                if (!found.contains(p))
                    found << p;
        for (const auto &p : excludePresets())
            if (found.contains(p.first))
                for (const QString &x : p.second)
                    if (!s.excludes.contains(x))
                        s.excludes << x;
    }
    return s;
}

QString deleteQuestion(const BackupSet &s)
{
    return "Видалити категорію «" + s.name + "» з програми?\n\nКопія на диску "
           "лишиться без змін, її можна буде відкрити в Провіднику.";
}

AddResult addFolders(const BackupSet &cur, const QStringList &folders, const DriveInfo &d)
{
    AddResult r;
    r.set = cur;
    BackupSet &s = r.set;
    QStringList &problems = r.problems, &added = r.added;
    QStringList presets;
    for (const QString &f : folders) {
        const QString clean = QDir::cleanPath(QDir::fromNativeSeparators(f));
        const QString native = QDir::toNativeSeparators(clean);
        const QString problem = folderProblem(s, clean, d);
        if (!problem.isEmpty()) {
            problems << native + " - " + problem;
            continue;
        }
        // A folder removed earlier with its copy kept goes back into that copy.
        const QString base = QFileInfo(clean).fileName();
        for (int k = 0; k < s.keptFolders.size(); ++k)
            if (s.keptFolders[k].compare(base, Qt::CaseInsensitive) == 0) {
                s.labels.insert(BackupSet::labelKey(clean), s.keptFolders.takeAt(k));
                break;
            }
        s.sources << clean;
        added << clean;
        for (const QString &p : SetEditor::detectPresets(clean))
            if (!presets.contains(p))
                presets << p;
    }
    for (const auto &p : excludePresets())
        if (presets.contains(p.first))
            for (const QString &x : p.second)
                if (!s.excludes.contains(x))
                    s.excludes << x;
    return r;
}

QString addedMessage(const BackupSet &now, const QStringList &added)
{
    const QStringList labels = now.sourceLabels();
    QStringList where;
    for (const QString &a : added) {
        const int i = now.sources.indexOf(a);
        if (i >= 0)   // not left out at a name clash
            where << "«" + labels.value(i) + "»";
    }
    if (where.isEmpty())
        return {};
    return QString("«%1»: додано %2 - на диску в підтеці %3")
        .arg(now.name, fmt::plural(where.size(), "теку", "теки", "тек"), where.join(", "));
}

QString goneMessage(const QString &setName)
{
    return QString("Категорію «%1» тим часом видалено - зміни не збережено.").arg(setName);
}

QString busyRefusal()
{
    return "Програма зараз працює з цією категорією (синхронізація, перевірка чи виправлення "
           "копії, перенесення теки). Дочекайтеся завершення або скасуйте цю роботу.";
}

QString notAddedText(const QStringList &problems)
{
    return "Не додано:\n" + problems.join('\n');
}

RemovePrompt removePrompt(const BackupSet &s, const QString &source)
{
    RemovePrompt p;
    p.index = s.sources.indexOf(source);
    if (p.index < 0)
        return p;
    p.label = s.sourceLabels().value(p.index);
    p.text = QString("Прибрати теку\n%1\nз категорії «%2»?\n\nСама тека на комп'ютері не "
                     "зміниться. Що зробити з її копією на диску (підтека «%3»)?")
                 .arg(QDir::toNativeSeparators(source), s.name, p.label);
    p.dropButton = s.keepDeleted ? "Перенести копію в «_Видалені»" : "Видалити копію";
    return p;
}

BackupSet removeFolder(const BackupSet &cur, const RemovePrompt &p, CopyFate fate)
{
    if (fate == CopyFate::Cancel || p.index < 0)
        return cur;
    BackupSet s = cur;
    s.sources.removeAt(p.index);
    if (fate == CopyFate::Keep && !s.keptFolders.contains(p.label, Qt::CaseInsensitive))
        s.keptFolders << p.label;
    return s;
}

// More folders than fit a question: the list goes to the details (scrollable).
static const int kListInText = 8;

RemoveManyPrompt removeManyPrompt(const BackupSet &s, const QStringList &sources)
{
    RemoveManyPrompt p;
    const QStringList labels = s.sourceLabels();
    QStringList lines;
    for (const QString &src : sources) {
        const int i = s.sources.indexOf(src);
        if (i < 0 || p.sources.contains(src))
            continue;
        p.sources << src;
        p.labels << labels.value(i);
        lines << QString("%1 (підтека «%2»)").arg(QDir::toNativeSeparators(src), labels.value(i));
    }
    const bool inText = lines.size() <= kListInText;
    p.text = QString("Прибрати %1 з категорії «%2»?\n%3\n\nСамі теки на комп'ютері не "
                     "зміняться. Що зробити з їхніми копіями на диску?")
                 .arg(fmt::plural(p.sources.size(), "теку", "теки", "тек"), s.name,
                      inText ? lines.join('\n') : QString("Перелік - у подробицях."));
    if (!inText)
        p.details = lines.join('\n');
    p.keepButton = "Залишити копії";
    p.dropButton = s.keepDeleted ? "Перенести копії в «_Видалені»" : "Видалити копії";
    p.info = "«Залишити копії» - підтеки лишаться на диску як є, програма їх більше не "
             "змінюватиме. Видалення відбудеться під час наступної синхронізації.";
    return p;
}

BackupSet removeFolders(const BackupSet &cur, const QStringList &sources, CopyFate fate)
{
    if (fate == CopyFate::Cancel)
        return cur;
    BackupSet s = cur;
    const QStringList labels = cur.sourceLabels();
    for (const QString &src : sources) {
        const int i = cur.sources.indexOf(src);
        if (i < 0)
            continue;
        s.sources.removeAll(src);
        if (fate == CopyFate::Keep && !s.keptFolders.contains(labels[i], Qt::CaseInsensitive))
            s.keptFolders << labels[i];
    }
    return s;
}

QString removedMessage(const BackupSet &s, int n, CopyFate fate)
{
    const QString what = fmt::plural(n, "теку", "теки", "тек");
    if (fate == CopyFate::Keep)
        return QString("«%1»: прибрано %2, копії лишилися на диску").arg(s.name, what);
    return QString("«%1»: прибрано %2, копії буде %3 під час наступної синхронізації")
        .arg(s.name, what,
             s.keepDeleted ? QString("перенесено в «_Видалені»") : QString("видалено з диска"));
}

Clash clashOf(const BackupSet &s, const QString &src, const QVector<FolderGuard::Check> &checks)
{
    const int i = s.sources.indexOf(src);
    if (i < 0 || i >= checks.size() || !checks[i].blocks())
        return {};
    return {src, s.sourceLabels().value(i), checks[i]};
}

ClashPrompt clashPrompt(const QString &src, const QString &label, const FolderGuard::Check &c,
                        const QString &other)
{
    ClashPrompt p;
    p.text = QString("На диску в теці категорії вже є підтека «%1»:\n%2\n\nКуди "
                     "синхронізувати теку\n%3?")
                 .arg(label, c.owner, QDir::toNativeSeparators(src));
    if (c.canAdopt()) {
        p.adoptButton = "У наявну «" + label + "»";
        p.adoptInfo =
            "«У наявну» - якщо це та сама тека (копіювали вручну, перенесли на інше місце): "
            "однакові файли не копіюватимуться вдруге, змінені буде замінено, зайві файли "
            "на диску лишаться. Інакше оберіть окрему підтеку.";
    }
    p.separateButton = "В окрему «" + other + "»";
    return p;
}

void applyClash(BackupSet &s, const QString &src, const QString &label, const QString &other,
                ClashChoice choice)
{
    if (choice == ClashChoice::Adopt) {
        if (!s.adoptFolders.contains(label, Qt::CaseInsensitive))
            s.adoptFolders << label;
    } else if (choice == ClashChoice::Separate) {
        s.labels.insert(BackupSet::labelKey(src), other);
    } else {
        s.sources.removeAll(src);
        s.labels.remove(BackupSet::labelKey(src));
    }
}

BackupSet resolveClashes(
    const BackupSet &s, const QStringList &added, const QVector<FolderGuard::Check> &checks,
    const std::function<QString(const BackupSet &, const QString &)> &freeName,
    const std::function<ClashChoice(const Clash &, const ClashPrompt &)> &ask, bool *asked)
{
    // What is asked about each folder is found in s as it was, by the folder's path.
    QVector<Clash> clashes;
    for (const QString &src : added)
        if (const Clash c = clashOf(s, src, checks); c.valid())
            clashes << c;
    if (asked)
        *asked = !clashes.isEmpty();
    BackupSet out = s;
    for (const Clash &c : std::as_const(clashes)) {
        const QString other = freeName(out, c.label);
        const ClashChoice choice = ask(c, clashPrompt(c.src, c.label, c.check, other));
        applyClash(out, c.src, c.label, other, choice);
    }
    return out;
}

QString adoptQuestion(const QString &source, const QString &label)
{
    return QString("Синхронізувати теку\n%1\nу наявну підтеку «%2» на диску?\n\nОберіть це, лише "
                   "якщо там копія цієї самої теки (копіювали вручну або теку перенесено). "
                   "Однакові файли не копіюватимуться вдруге, змінені буде замінено, зайві "
                   "файли на диску лишаться.")
        .arg(QDir::toNativeSeparators(source), label);
}

BackupSet adoptFolder(const BackupSet &cur, const QString &label)
{
    BackupSet s = cur;
    if (!s.adoptFolders.contains(label, Qt::CaseInsensitive))
        s.adoptFolders << label;
    return s;
}

BackupSet separateFolder(const BackupSet &cur, const QString &source, const QString &label,
                         const QString &other)
{
    BackupSet s = cur;
    s.labels.insert(BackupSet::labelKey(source), other);
    s.adoptFolders.removeAll(label);
    return s;
}

QString separatedMessage(const QString &setName, const QString &source, const QString &other)
{
    return QString("«%1»: тека %2 копіюватиметься в підтеку «%3»")
        .arg(setName, QDir::toNativeSeparators(source), other);
}

LinkTarget linkTarget(const BackupSet &s, const QString &pcFolder)
{
    LinkTarget t;
    t.clean = QDir::cleanPath(QDir::fromNativeSeparators(pcFolder));
    t.native = QDir::toNativeSeparators(t.clean);
    for (int k = 0; k < s.sources.size(); ++k)
        if (QDir::cleanPath(s.sources[k]).compare(t.clean, Qt::CaseInsensitive) == 0)
            t.index = k;
    return t;
}

QString linkProblem(const BackupSet &s, const LinkTarget &t, const DriveInfo &d)
{
    const QString problem = folderProblem(s, t.clean, d);
    return problem.isEmpty() ? QString() : t.native + " - " + problem;
}

QString linkRefusal(const BackupSet &s, const LinkTarget &t, const QString &driveFolder,
                    const QVector<FolderGuard::Check> &checks)
{
    const int i = t.index;
    const QString label = s.sourceLabels().value(i);
    if (i < checks.size() && checks[i].state == FolderGuard::State::Ours
        && label.compare(driveFolder, Qt::CaseInsensitive) != 0)
        return QString("Тека %1 уже синхронізується в підтеку «%2». Щоб синхронізувати її в "
                       "«%3», спершу приберіть її з категорії, залишивши копію.")
            .arg(t.native, label, driveFolder);
    return {};
}

QString linkQuestion(const LinkTarget &t, const QString &driveFolder)
{
    return QString("Синхронізувати теку\n%1\nу підтеку «%2» на диску?\n\nОберіть це, якщо в "
                   "«%2» лежить копія саме цієї теки (скопійована вручну або тека перенесена). "
                   "Однакові файли не копіюватимуться вдруге, змінені буде замінено, нові - "
                   "додано. Файли, яких немає на комп'ютері, на диску лишаться.")
        .arg(t.native, driveFolder);
}

BackupSet linkFolder(const BackupSet &cur, const LinkTarget &t, const QString &driveFolder)
{
    BackupSet s = cur;
    if (t.index < 0) {
        s.sources << t.clean;
        for (const auto &p : excludePresets())
            if (SetEditor::detectPresets(t.clean).contains(p.first))
                for (const QString &x : p.second)
                    if (!s.excludes.contains(x))
                        s.excludes << x;
    } else {
        s.adoptFolders.removeAll(s.sourceLabels().value(t.index));
    }
    // The drive folder keeps its name, whatever the folder on this computer is called.
    s.labels.insert(BackupSet::labelKey(t.clean), driveFolder);
    if (!s.adoptFolders.contains(driveFolder, Qt::CaseInsensitive))
        s.adoptFolders << driveFolder;
    return s;
}

QString linkedMessage(const QString &setName, const LinkTarget &t, const QString &driveFolder)
{
    return QString("«%1»: тека %2 синхронізуватиметься в «%3»").arg(setName, t.native, driveFolder);
}

MoveSource moveSource(const BackupSet &from, const QString &folder)
{
    MoveSource m;
    const QStringList labels = from.sourceLabels();
    for (int i = 0; i < labels.size(); ++i)
        if (labels[i].compare(folder, Qt::CaseInsensitive) == 0)
            m.index = i;
    m.pc = m.index >= 0 ? QDir::toNativeSeparators(from.sources[m.index]) : QString();
    m.kept = from.keptFolders.contains(folder, Qt::CaseInsensitive);
    return m;
}

BackupSet newCategoryFor(const BackupSet &from, const QString &folder)
{
    BackupSet s;
    s.mode = BackupSet::OnConnect;
    s.driveUuid = from.driveUuid;
    s.driveLabel = from.driveLabel;
    s.name = folder;
    s.targetDir = SetEditor::safeFolderName(folder);
    s.keepDeleted = from.keepDeleted;
    s.verify = from.verify;
    return s;
}

QString newCategoryTitle(const QString &folder)
{
    return QString("Нова категорія для теки «%1»").arg(folder);
}

QString otherDriveText(const BackupSet &from, const BackupSet &ns, const QString &folder)
{
    if (ns.driveUuid == from.driveUuid)
        return {};
    return QString("Категорію «%1» створено на іншому диску, тому теку "
                   "«%2» туди не перенесено: переносити можна лише "
                   "в межах одного диска.")
        .arg(ns.name, folder);
}

QString moveQuestion(const BackupSet &from, const BackupSet &to, const QString &folder,
                     const QString &name, const MoveSource &m, const DriveInfo &d)
{
    const QString &toName = to.name;
    QString text = QString("Перенести теку «%1» з категорії «%2» у категорію «%3»?")
                       .arg(folder, from.name, toName);
    if (d.isValid()) {
        const QString a = QDir::toNativeSeparators(Engine::destRoot(from, d) + "/" + folder);
        const QString b = QDir::toNativeSeparators(Engine::destRoot(to, d) + "/" + name);
        if (a.compare(b, Qt::CaseInsensitive) != 0)
            text += QString("\n\nНа диску: %1\n  → %2\nФайли переносяться в межах диска, без "
                            "копіювання.")
                        .arg(a, b);
    }
    if (m.index >= 0)
        text += QString("\n\nТека %1 далі синхронізуватиметься в категорії «%2». Список "
                        "файлів копії переноситься разом із нею, тож нічого не перекопіюється.")
                    .arg(m.pc, toName);
    else if (m.kept)
        text += QString("\n\nЦе збережена копія теки, яку прибрали з категорії. У «%1» вона "
                        "теж буде збереженою копією.")
                    .arg(toName);
    else
        text += QString("\n\nЦю теку скопійовано вручну. У категорії «%1» її можна буде "
                        "прив'язати до теки на комп'ютері (контекстне меню).")
                    .arg(toName);
    if (name.compare(folder, Qt::CaseInsensitive) != 0)
        text += QString("\n\nНазва «%1» у категорії «%2» вже зайнята, тому тека називатиметься "
                        "«%3».")
                    .arg(folder, toName, name);
    return text;
}

QStringList moveExcludes(const BackupSet &from, const MoveSource &m)
{
    QStringList extra;
    if (m.index >= 0)
        for (const auto &p : excludePresets())
            if (SetEditor::detectPresets(from.sources[m.index]).contains(p.first))
                extra << p.second;
    return extra;
}

StatusText moveStarted(Controller::MoveWhen when, const QString &folder, const QString &toName)
{
    return {when == Controller::MoveWhen::Now
                ? QString("Тека «%1» переноситься в категорію «%2»...").arg(folder, toName)
            : when == Controller::MoveWhen::AfterStop
                ? QString("Теку «%1» буде перенесено в «%2», щойно зупиниться синхронізація")
                      .arg(folder, toName)
                : QString("Теку «%1» буде перенесено в «%2», щойно завершиться поточна робота з "
                          "диском")
                      .arg(folder, toName),
            when == Controller::MoveWhen::Now ? 15000 : 0};
}

QString movedText(const QString &folder, const QString &toName, const QString &name)
{
    return QString("Теку «%1» перенесено в категорію «%2»%3")
        .arg(folder, toName,
             name.compare(folder, Qt::CaseInsensitive) == 0
                 ? QString()
                 : QString(" під назвою «%1»").arg(name));
}

BackupSet newCategoryFor(const BackupSet &from, const QStringList &folders)
{
    return newCategoryFor(from, folders.value(0));
}

QString newCategoryTitle(const QStringList &folders)
{
    if (folders.size() == 1)
        return newCategoryTitle(folders.first());
    return QString("Нова категорія для %1").arg(fmt::plural(folders.size(), "теки", "тек", "тек"));
}

QString otherDriveText(const BackupSet &from, const BackupSet &ns, const QStringList &folders)
{
    if (ns.driveUuid == from.driveUuid)
        return {};
    return QString("Категорію «%1» створено на іншому диску, тому %2 туди не перенесено: "
                   "переносити можна лише в межах одного диска.")
        .arg(ns.name, folders.size() == 1 ? "теку «" + folders.first() + "»"
                                          : fmt::plural(folders.size(), "теку", "теки", "тек"));
}

ManyPrompt moveManyQuestion(const BackupSet &from, const BackupSet &to,
                            const QStringList &folders, const QStringList &names,
                            const DriveInfo &d)
{
    ManyPrompt p;
    QStringList lines, kept, byHand;
    bool synced = false;
    for (int i = 0; i < folders.size(); ++i) {
        const QString &f = folders[i];
        const MoveSource m = moveSource(from, f);
        QString line = "«" + f + "»";
        if (m.index >= 0) {
            line += " - тека " + m.pc;
            synced = true;
        } else if (m.kept) {
            line += " - збережена копія";
            kept << "«" + f + "»";
        } else {
            line += " - скопійовано вручну";
            byHand << "«" + f + "»";
        }
        const QString name = names.value(i, f);
        if (name.compare(f, Qt::CaseInsensitive) != 0)
            line += QString("; у «%1» називатиметься «%2» (назва зайнята)").arg(to.name, name);
        lines << line;
    }
    const bool inText = lines.size() <= kListInText;
    p.text = QString("Перенести %1 з категорії «%2» у категорію «%3»?\n%4")
                 .arg(fmt::plural(folders.size(), "теку", "теки", "тек"), from.name, to.name,
                      inText ? lines.join('\n') : QString("Перелік - у подробицях."));
    if (!inText)
        p.details = lines.join('\n');
    if (d.isValid()) {
        const QString a = QDir::toNativeSeparators(Engine::destRoot(from, d));
        const QString b = QDir::toNativeSeparators(Engine::destRoot(to, d));
        if (a.compare(b, Qt::CaseInsensitive) != 0)
            p.text += QString("\n\nНа диску: %1\n  → %2\nФайли переносяться в межах диска, без "
                              "копіювання.")
                          .arg(a, b);
    }
    if (synced)
        p.text += QString("\n\nТеки з комп'ютера далі синхронізуватимуться в категорії «%1». "
                          "Список файлів копії переноситься разом із ними, тож нічого не "
                          "перекопіюється.")
                      .arg(to.name);
    if (!kept.isEmpty())
        p.text += QString("\n\nЗбережені копії (%1) у «%2» теж будуть збереженими копіями.")
                      .arg(kept.join(", "), to.name);
    if (!byHand.isEmpty())
        p.text += QString("\n\nТеки, скопійовані вручну (%1), у категорії «%2» можна буде "
                          "прив'язати до тек на комп'ютері (контекстне меню).")
                      .arg(byHand.join(", "), to.name);
    return p;
}

StatusText moveManyStarted(Controller::MoveWhen first, int n, const QString &toName)
{
    const QString what = fmt::plural(n, "теку", "теки", "тек");
    // The subject in the nominative, the verb agreeing with the count: «1 тека переноситься»,
    // «3 теки переносяться», «5 тек переносяться».
    const QString moving = fmt::plural(n, "тека переноситься", "теки переносяться",
                                       "тек переносяться");
    return {first == Controller::MoveWhen::Now
                ? QString("%1 в категорію «%2»...").arg(moving, toName)
            : first == Controller::MoveWhen::AfterStop
                ? QString("%1 буде перенесено в «%2», щойно зупиниться синхронізація")
                      .arg(what, toName)
                : QString("%1 буде перенесено в «%2», щойно завершиться поточна робота з "
                          "диском")
                      .arg(what, toName),
            first == Controller::MoveWhen::Now ? 15000 : 0};
}

QString notMovedText(const QStringList &refusals)
{
    return "Не перенесено:\n" + refusals.join('\n');
}

QString dropKeptQuestion(const BackupSet &s, const QString &folder)
{
    const QString fate = s.keepDeleted ? "перенесено в «_Видалені»" : "видалено з диска";
    return QString("Підтеку «%1» буде %2 під час наступної синхронізації "
                   "категорії «%3». Продовжити?")
        .arg(folder, fate, s.name);
}

BackupSet dropKept(const BackupSet &cur, const QString &folder)
{
    BackupSet s = cur;
    s.keptFolders.removeAll(folder);
    return s;
}

DropKeptPrompt dropKeptManyPrompt(const BackupSet &s, const QStringList &folders)
{
    DropKeptPrompt p;
    for (const QString &f : folders)
        if (s.keptFolders.contains(f) && !p.folders.contains(f))
            p.folders << f;
    const QString fate = s.keepDeleted ? "перенесено в «_Видалені»" : "видалено з диска";
    QStringList quoted;
    for (const QString &f : std::as_const(p.folders))
        quoted << "«" + f + "»";
    if (quoted.size() <= kListInText) {
        p.text = QString("Підтеки %1 буде %2 під час наступної синхронізації категорії «%3». "
                         "Продовжити?")
                     .arg(quoted.join(", "), fate, s.name);
    } else {
        p.text = QString("%1 (перелік - у подробицях) буде %2 під час наступної синхронізації "
                         "категорії «%3». Продовжити?")
                     .arg(fmt::plural(quoted.size(), "збережену копію", "збережені копії",
                                      "збережених копій"),
                          fate, s.name);
        p.details = quoted.join('\n');
    }
    return p;
}

BackupSet dropKept(const BackupSet &cur, const QStringList &folders)
{
    BackupSet s = cur;
    for (const QString &f : folders)
        s.keptFolders.removeAll(f);
    return s;
}

QString droppedKeptMessage(const BackupSet &s, int n)
{
    return QString("«%1»: %2 буде %3 під час наступної синхронізації")
        .arg(s.name,
             fmt::plural(n, "збережену копію", "збережені копії", "збережених копій"),
             s.keepDeleted ? QString("перенесено в «_Видалені»") : QString("видалено з диска"));
}

PauseCall pauseCall(const QStringList &sources, bool pause)
{
    if (sources.isEmpty())
        return pause ? PauseCall::PauseSet : PauseCall::Resume;
    return pause ? PauseCall::PauseFolders : PauseCall::ResumeFolders;
}

PauseCall toggleCall(bool paused)
{
    return paused ? PauseCall::Resume : PauseCall::PauseSet;
}

MenuItem pauseItem(const SetState &st)
{
    // A pause lasts for the session only: said, so that it is not taken for a way to stop
    // the automatic syncs of the category for good.
    static const QString lasts = "Пауза діє, доки програму не закрито: після перезапуску "
                                 "категорія працює як звичайно.";
    if (st.paused)
        return {"Продовжити категорію", true,
                "Синхронізацію буде сплановано заново (уже скопійоване не копіюється вдруге)."};
    const bool works = st.phase == SetState::Queued || st.phase == SetState::Preparing
                       || st.phase == SetState::Running || st.phase == SetState::Verifying;
    return {"Призупинити категорію", works,
            (works ? QString("Зупинити синхронізацію чи перевірку копії цієї категорії; "
                             "синхронізації, що з'являться, теж чекатимуть «Продовжити». ")
                   : QString("Доступно, коли категорія синхронізується, перевіряється або чекає "
                             "в черзі. "))
                + lasts};
}

} // namespace folderactions

// ---------------------------------------------------------------------------------------
// CategoryActions
// ---------------------------------------------------------------------------------------

using namespace folderactions;

CategoryActions::CategoryActions(Controller *c, QWidget *parent)
    : QObject(parent), m_c(c), m_parent(parent)
{
}

void CategoryActions::newSet(const QStringList &folders)
{
    const BackupSet s = newCategory(m_c->markedDrives(), folders);
    SetEditor dlg(m_c, s, true, m_parent);
    if (dlg.exec() == QDialog::Accepted)
        emit selectRequested(m_c->addSet(dlg.result()));
}

void CategoryActions::editSet(const QString &id)
{
    const BackupSet *s = m_c->set(id);
    if (!s)
        return;
    // Only what the user changes in the dialog is saved: what the program changed in the
    // category meanwhile (a run ended, a folder moved) stays.
    const BackupSet before = *s;
    SetEditor dlg(m_c, before, false, m_parent);
    if (dlg.exec() != QDialog::Accepted)
        return;
    QString err;
    if (!m_c->updateSet(dlg.result(), before, &err))
        emit message(err, 15000);
}

void CategoryActions::deleteSet(const QString &id)
{
    const BackupSet *s = m_c->set(id);
    if (!s)
        return;
    // A check of changes alone does not refuse: removeSet stops it.
    if (m_c->busyWith(id)) {
        QMessageBox::information(m_parent, s->name, busyRefusal());
        return;
    }
    if (QMessageBox::question(m_parent, "Видалити категорію", deleteQuestion(*s))
        == QMessageBox::Yes)
        m_c->removeSet(id);
}

void CategoryActions::addFolders(const QString &id, const QStringList &folders)
{
    const BackupSet *cur = m_c->set(id);
    if (!cur)
        return;
    const BackupSet before = *cur;
    const AddResult r = folderactions::addFolders(before, folders, m_c->driveFor(before));
    if (!r.added.isEmpty()) {
        m_c->updateSet(r.set, before);
        resolveNewFolders(id, r.added);
        // Those left out at a name clash are not counted.
        if (const BackupSet *now = m_c->set(id))
            if (const QString text = addedMessage(*now, r.added); !text.isEmpty())
                emit message(text, 12000);
    }
    if (!r.problems.isEmpty())
        QMessageBox::information(m_parent, before.name, notAddedText(r.problems));
}

void CategoryActions::removeFolder(const QString &id, const QString &source)
{
    const BackupSet *cur = m_c->set(id);
    if (!cur)
        return;
    const RemovePrompt p = removePrompt(*cur, source);
    if (p.index < 0)
        return;
    const QString name = cur->name;
    if (m_c->busyWith(id)) {   // a check of changes alone goes on (Controller::updateSet)
        QMessageBox::information(m_parent, name, busyRefusal());
        return;
    }
    QMessageBox box(QMessageBox::Question, "Прибрати теку", p.text, QMessageBox::NoButton,
                    m_parent);
    auto *keep = box.addButton("Залишити копію", QMessageBox::AcceptRole);
    auto *drop = box.addButton(p.dropButton, QMessageBox::DestructiveRole);
    box.addButton("Скасувати", QMessageBox::RejectRole);
    box.setDefaultButton(keep);
    box.setInformativeText("«Залишити копію» - підтека лишиться на диску як є, програма її більше "
                           "не змінюватиме. Видалення відбудеться під час наступної "
                           "синхронізації.");
    box.exec();
    if (box.clickedButton() != keep && box.clickedButton() != drop)
        return;
    // The category as it is after the question (the list may have changed meanwhile).
    const BackupSet *now = m_c->set(id);
    if (!now) {
        emit message(goneMessage(name), 15000);
        return;
    }
    const RemovePrompt again = removePrompt(*now, source);
    if (again.index < 0)
        return;   // moved or removed meanwhile
    const BackupSet before = *now;
    m_c->updateSet(folderactions::removeFolder(before, again,
                                               box.clickedButton() == keep ? CopyFate::Keep
                                                                           : CopyFate::Drop),
                   before);
}

void CategoryActions::resolveNewFolders(const QString &id, const QStringList &added)
{
    const BackupSet *cur = m_c->set(id);
    if (!cur)
        return;
    const BackupSet before = *cur;
    const QVector<FolderGuard::Check> checks = m_c->folderChecks(before);
    if (checks.isEmpty())
        return;   // drive not connected: checked again before every sync
    bool asked = false;
    const BackupSet s = resolveClashes(
        before, added, checks,
        [this](const BackupSet &now, const QString &label) {
            return m_c->freeFolderName(now, label);
        },
        [this, &before](const Clash &, const ClashPrompt &p) {
            QMessageBox box(QMessageBox::Question, before.name, p.text, QMessageBox::NoButton,
                            m_parent);
            QAbstractButton *adopt = nullptr;
            if (!p.adoptButton.isEmpty()) {
                adopt = box.addButton(p.adoptButton, QMessageBox::AcceptRole);
                box.setInformativeText(p.adoptInfo);
            }
            auto *separate = box.addButton(p.separateButton, QMessageBox::AcceptRole);
            box.addButton("Не додавати", QMessageBox::RejectRole);
            box.setDefaultButton(separate);
            box.exec();
            return box.clickedButton() == adopt      ? ClashChoice::Adopt
                   : box.clickedButton() == separate ? ClashChoice::Separate
                                                     : ClashChoice::Skip;
        },
        &asked);
    QString err;
    if (asked && !m_c->updateSet(s, before, &err))
        emit message(err, 15000);
}

void CategoryActions::adoptFolder(const QString &id, const QString &source)
{
    const BackupSet *cur = m_c->set(id);
    if (!cur)
        return;
    const int i = cur->sources.indexOf(source);
    if (i < 0)
        return;
    const QString name = cur->name;
    const QString label = cur->sourceLabels().value(i);
    if (QMessageBox::question(m_parent, name, adoptQuestion(source, label)) != QMessageBox::Yes)
        return;
    const BackupSet *now = m_c->set(id);
    if (!now) {
        emit message(goneMessage(name), 15000);
        return;
    }
    const int k = now->sources.indexOf(source);
    if (k < 0 || now->sourceLabels().value(k).compare(label, Qt::CaseInsensitive) != 0)
        return;   // moved, removed or given another subfolder meanwhile
    const BackupSet before = *now;
    m_c->updateSet(folderactions::adoptFolder(before, label), before);
}

void CategoryActions::linkFolder(const QString &id, const QString &driveFolder,
                                 const QString &pcFolder)
{
    const BackupSet *cur = m_c->set(id);
    if (!cur)
        return;
    // Asked and checked again after the question, with the category as it is then.
    auto refusal = [this, &driveFolder](const BackupSet &s, const LinkTarget &t) {
        return t.index < 0 ? linkProblem(s, t, m_c->driveFor(s))
                           : linkRefusal(s, t, driveFolder, m_c->folderChecks(s));
    };
    const QString name = cur->name;
    {
        const BackupSet s = *cur;
        const LinkTarget t = linkTarget(s, pcFolder);
        if (const QString refused = refusal(s, t); !refused.isEmpty()) {
            QMessageBox::information(m_parent, name, refused);
            return;
        }
        if (QMessageBox::question(m_parent, name, linkQuestion(t, driveFolder))
            != QMessageBox::Yes)
            return;
    }
    const BackupSet *now = m_c->set(id);
    if (!now) {
        emit message(goneMessage(name), 15000);
        return;
    }
    const BackupSet before = *now;
    const LinkTarget t = linkTarget(before, pcFolder);
    if (const QString refused = refusal(before, t); !refused.isEmpty()) {
        emit message(refused, 15000);
        return;
    }
    m_c->updateSet(folderactions::linkFolder(before, t, driveFolder), before);
    emit message(linkedMessage(before.name, t, driveFolder), 12000);
}

void CategoryActions::separateFolder(const QString &id, const QString &source)
{
    const BackupSet *cur = m_c->set(id);
    if (!cur)
        return;
    const int i = cur->sources.indexOf(source);
    if (i < 0)
        return;
    const BackupSet before = *cur;
    const QString label = before.sourceLabels().value(i);
    const QString other = m_c->freeFolderName(before, label);
    m_c->updateSet(folderactions::separateFolder(before, source, label, other), before);
    emit message(separatedMessage(before.name, source, other), 12000);
}

void CategoryActions::moveFolder(const QString &id, const QString &folder, QString toId)
{
    if (!m_c->set(id))
        return;
    const BackupSet from = *m_c->set(id);   // a copy: adding a category moves the list

    bool created = false;
    if (toId.isEmpty()) {
        SetEditor dlg(m_c, newCategoryFor(from, folder), true, m_parent);
        dlg.setWindowTitle(newCategoryTitle(folder));
        if (dlg.exec() != QDialog::Accepted)
            return;
        const BackupSet ns = dlg.result();
        toId = m_c->addSet(ns);
        const QString otherDrive = otherDriveText(from, ns, folder);
        if (!otherDrive.isEmpty()) {
            QMessageBox::information(m_parent, ns.name, otherDrive);
            return;
        }
        created = true;
    }
    const BackupSet *to = m_c->set(toId);
    if (!to)
        return;
    const QString toName = to->name;
    if (!created) {
        const QString text = moveQuestion(from, *to, folder, m_c->moveName(id, folder, toId),
                                          moveSource(from, folder), m_c->driveFor(from));
        if (QMessageBox::question(m_parent, "Перенести в категорію", text) != QMessageBox::Yes)
            return;
    }
    // The category as it is after the dialogs: the folder's source may have changed.
    const BackupSet *now = m_c->set(id);
    if (!now) {
        emit message(goneMessage(from.name), 15000);
        return;
    }
    const QStringList extra = moveExcludes(*now, moveSource(*now, folder));
    QString err;
    Controller::MoveWhen when = Controller::MoveWhen::Now;
    if (m_c->moveFolder(id, folder, toId, extra, &err, &when).isEmpty()) {
        QMessageBox::warning(m_parent, "Перенести в категорію", err);
        return;
    }
    // The move is a job of the engine: its end comes with Controller::folderMoved.
    const StatusText started = moveStarted(when, folder, toName);
    emit message(started.text, started.msec);
    if (created)
        emit selectRequested(toId);
}

void CategoryActions::dropKeptCopy(const QString &id, const QString &folder)
{
    const BackupSet *cur = m_c->set(id);
    if (!cur || !cur->keptFolders.contains(folder))
        return;
    const QString name = cur->name;
    if (m_c->busyWith(id)) {   // a check of changes alone goes on (Controller::updateSet)
        QMessageBox::information(m_parent, name, busyRefusal());
        return;
    }
    if (QMessageBox::question(m_parent, "Збережена копія", dropKeptQuestion(*cur, folder))
        != QMessageBox::Yes)
        return;
    const BackupSet *now = m_c->set(id);
    if (!now) {
        emit message(goneMessage(name), 15000);
        return;
    }
    if (!now->keptFolders.contains(folder))
        return;   // moved meanwhile
    const BackupSet before = *now;
    m_c->updateSet(dropKept(before, folder), before);
}

void CategoryActions::removeFolders(const QString &id, const QStringList &sources)
{
    const BackupSet *cur = m_c->set(id);
    if (!cur)
        return;
    const RemoveManyPrompt p = removeManyPrompt(*cur, sources);
    if (p.sources.size() <= 1) {
        if (!p.sources.isEmpty())
            removeFolder(id, p.sources.first());
        return;
    }
    const QString name = cur->name;
    if (m_c->busyWith(id)) {   // a check of changes alone goes on (Controller::updateSet)
        QMessageBox::information(m_parent, name, busyRefusal());
        return;
    }
    QMessageBox box(QMessageBox::Question, "Прибрати теки", p.text, QMessageBox::NoButton,
                    m_parent);
    auto *keep = box.addButton(p.keepButton, QMessageBox::AcceptRole);
    auto *drop = box.addButton(p.dropButton, QMessageBox::DestructiveRole);
    box.addButton("Скасувати", QMessageBox::RejectRole);
    box.setDefaultButton(keep);
    box.setInformativeText(p.info);
    if (!p.details.isEmpty())
        box.setDetailedText(p.details);
    box.exec();
    if (box.clickedButton() != keep && box.clickedButton() != drop)
        return;
    const CopyFate fate = box.clickedButton() == keep ? CopyFate::Keep : CopyFate::Drop;
    // The category as it is after the question: folders moved or removed meanwhile are left.
    const BackupSet *now = m_c->set(id);
    if (!now) {
        emit message(goneMessage(name), 15000);
        return;
    }
    const BackupSet before = *now;
    const BackupSet after = folderactions::removeFolders(before, p.sources, fate);
    const int n = int(before.sources.size() - after.sources.size());
    if (n == 0)
        return;
    m_c->updateSet(after, before);
    emit message(removedMessage(before, n, fate), 12000);
}

void CategoryActions::dropKeptCopies(const QString &id, const QStringList &folders)
{
    const BackupSet *cur = m_c->set(id);
    if (!cur)
        return;
    const DropKeptPrompt p = dropKeptManyPrompt(*cur, folders);
    if (p.folders.size() <= 1) {
        if (!p.folders.isEmpty())
            dropKeptCopy(id, p.folders.first());
        return;
    }
    const QString name = cur->name;
    if (m_c->busyWith(id)) {   // a check of changes alone goes on (Controller::updateSet)
        QMessageBox::information(m_parent, name, busyRefusal());
        return;
    }
    QMessageBox box(QMessageBox::Question, "Збережені копії", p.text,
                    QMessageBox::Yes | QMessageBox::No, m_parent);
    if (!p.details.isEmpty())
        box.setDetailedText(p.details);
    if (box.exec() != QMessageBox::Yes)
        return;
    const BackupSet *now = m_c->set(id);
    if (!now) {
        emit message(goneMessage(name), 15000);
        return;
    }
    const BackupSet before = *now;
    const BackupSet after = dropKept(before, p.folders);
    const int n = int(before.keptFolders.size() - after.keptFolders.size());
    if (n == 0)
        return;   // moved meanwhile
    m_c->updateSet(after, before);
    emit message(droppedKeptMessage(before, n), 12000);
}

void CategoryActions::moveFolders(const QString &id, const QStringList &folders, QString toId)
{
    if (folders.size() == 1) {
        moveFolder(id, folders.first(), toId);
        return;
    }
    const BackupSet *cur = m_c->set(id);
    if (!cur || folders.isEmpty())
        return;
    const BackupSet from = *cur;   // a copy: adding a category moves the list
    bool created = false;
    if (toId.isEmpty()) {
        // One new category for all of them.
        SetEditor dlg(m_c, newCategoryFor(from, folders), true, m_parent);
        dlg.setWindowTitle(newCategoryTitle(folders));
        if (dlg.exec() != QDialog::Accepted)
            return;
        const BackupSet ns = dlg.result();
        toId = m_c->addSet(ns);
        const QString otherDrive = otherDriveText(from, ns, folders);
        if (!otherDrive.isEmpty()) {
            QMessageBox::information(m_parent, ns.name, otherDrive);
            return;
        }
        created = true;
    }
    const BackupSet *to = m_c->set(toId);
    if (!to)
        return;
    const QString toName = to->name;
    if (!created) {
        QStringList names;
        for (const QString &f : folders)
            names << m_c->moveName(id, f, toId);
        const ManyPrompt q = moveManyQuestion(from, *to, folders, names, m_c->driveFor(from));
        QMessageBox box(QMessageBox::Question, "Перенести в категорію", q.text,
                        QMessageBox::Yes | QMessageBox::No, m_parent);
        if (!q.details.isEmpty())
            box.setDetailedText(q.details);
        if (box.exec() != QMessageBox::Yes)
            return;
    }
    const BackupSet *now = m_c->set(id);
    if (!now) {
        emit message(goneMessage(from.name), 15000);
        return;
    }
    // One move job per folder, in this order: each runs on the categories as the one before
    // left them (Controller::moveFolder); their ends come with Controller::folderMoved.
    const BackupSet fresh = *now;
    QStringList refused;
    int accepted = 0;
    Controller::MoveWhen first = Controller::MoveWhen::Now;
    for (const QString &f : folders) {
        QString err;
        Controller::MoveWhen when = Controller::MoveWhen::Now;
        if (m_c->moveFolder(id, f, toId, moveExcludes(fresh, moveSource(fresh, f)), &err, &when)
                .isEmpty()) {
            refused << QString("«%1» - %2").arg(f, err);
            continue;
        }
        if (accepted++ == 0)
            first = when;
    }
    if (accepted > 0) {
        const StatusText started = moveManyStarted(first, accepted, toName);
        emit message(started.text, started.msec);
    }
    if (!refused.isEmpty())
        QMessageBox::warning(m_parent, "Перенести в категорію", notMovedText(refused));
    if (created)
        emit selectRequested(toId);
}

static void callPause(Controller *c, const QString &id, const QStringList &sources, PauseCall p)
{
    switch (p) {
    case PauseCall::PauseSet:
        c->pauseSet(id);
        break;
    case PauseCall::Resume:
        c->resume(id);
        break;
    case PauseCall::PauseFolders:
        c->pauseFolders(id, sources);
        break;
    case PauseCall::ResumeFolders:
        c->resumeFolders(id, sources);
        break;
    }
}

void CategoryActions::pause(const QString &id, const QStringList &sources, bool pause)
{
    callPause(m_c, id, sources, pauseCall(sources, pause));
}

void CategoryActions::togglePause(const QString &id)
{
    callPause(m_c, id, {}, toggleCall(m_c->isPaused(id)));
}
