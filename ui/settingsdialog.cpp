/*
 * LocalStorage - project folders backup to an external drive
 * File:    settingsdialog.cpp
 * Author:  Astor
 * Created: 04.12.2026   Version: 1.2   Modified: 13.12.2026
 */
#include "settingsdialog.h"
#include "appversion.h"
#include "busyindicator.h"
#include "busymap.h"
#include "controller.h"
#include "logger.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QDir>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QSpinBox>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

SettingsDialog::SettingsDialog(Controller *c, QWidget *parent) : QDialog(parent), m_c(c)
{
    setWindowTitle("Налаштування");
    setMinimumWidth(520);
    const AppOptions o = c->options();

    auto *general = new QGroupBox("Загальні");
    auto *g = new QVBoxLayout(general);
    m_autostart = new QCheckBox("Запускати разом із Windows (згорнутою в трей)");
    m_autostart->setChecked(Config::autostart());
    m_tray = new QCheckBox("Під час закриття вікна працювати далі в треї");
    m_tray->setChecked(o.closeToTray);
    m_notify = new QCheckBox("Показувати сповіщення");
    m_notify->setChecked(o.notifications);
    auto *remindRow = new QHBoxLayout;
    remindRow->addWidget(new QLabel("Нагадувати, якщо категорію не копіювали"));
    m_remind = new QSpinBox;
    m_remind->setRange(0, 365);
    m_remind->setValue(o.remindDays);
    m_remind->setSpecialValueText("ніколи");
    m_remind->setSuffix(" дн.");
    remindRow->addWidget(m_remind);
    remindRow->addStretch();
    g->addWidget(m_autostart);
    g->addWidget(m_tray);
    g->addWidget(m_notify);
    g->addLayout(remindRow);
    m_computer = new QLineEdit(o.computerName);
    auto *pcRow = new QHBoxLayout;
    pcRow->addWidget(new QLabel("Назва цього комп'ютера:"));
    pcRow->addWidget(m_computer, 1);
    g->addLayout(pcRow);
    auto *pcHint = new QLabel("Під цією назвою теки з цього комп'ютера видно на дисках для копій "
                              "з інших комп'ютерів.");
    pcHint->setObjectName("hint");
    pcHint->setWordWrap(true);
    g->addWidget(pcHint);

    // The look: main() reads it before any widget is built, so it applies after a restart.
    m_look = new QComboBox;
    m_look->addItem("Класичний", "classic");
    m_look->addItem("Сучасний світлий", "modern-light");
    m_look->addItem("Сучасний темний", "modern-dark");
    m_look->addItem("Сучасний, як у системі", "modern-system");
    m_look->setCurrentIndex(qMax(0, m_look->findData(Config::normalizedLook(o.look))));
    m_restart = new QPushButton("Перезапустити зараз");
    auto *lookRow = new QHBoxLayout;
    lookRow->addWidget(new QLabel("Вигляд:"));
    lookRow->addWidget(m_look);
    lookRow->addStretch();
    lookRow->addWidget(m_restart);
    g->addLayout(lookRow);
    auto *lookHint = new QLabel("Новий вигляд застосовується після перезапуску програми.");
    lookHint->setObjectName("hint");
    lookHint->setWordWrap(true);
    g->addWidget(lookHint);
    // The look this instance started with (main.cpp); unknown: offer the restart always.
    const QVariant started = qApp->property("startLook");
    auto updateRestart = [this, started]() {
        m_restart->setVisible(!started.isValid()
                              || m_look->currentData().toString() != started.toString());
    };
    updateRestart();
    connect(m_look, &QComboBox::currentIndexChanged, this, updateRestart);
    connect(m_restart, &QPushButton::clicked, this, &SettingsDialog::restartNow);

    // How the automatic check of changes (at start, when a drive appears) may load the
    // computer. Values: Throttle::Mode. Syncs and checks started by hand run at full speed.
    auto *check = new QGroupBox("Перевірка змін у фоні");
    auto *cv = new QVBoxLayout(check);
    m_checkMode = new QComboBox;
    m_checkMode->addItem("Лише коли комп'ютер вільний", 2);
    m_checkMode->addItem("У фоні, поступаючись іншим програмам", 1);
    m_checkMode->addItem("Швидко", 0);
    m_checkMode->setCurrentIndex(qMax(0, m_checkMode->findData(o.checkMode)));
    auto *ageRow = new QHBoxLayout;
    ageRow->addWidget(new QLabel("Вважати результат перевірки свіжим:"));
    m_checkAge = new QSpinBox;
    m_checkAge->setRange(1, 168);
    m_checkAge->setValue(o.checkMaxAgeHours);
    m_checkAge->setSuffix(" год.");
    ageRow->addWidget(m_checkAge);
    ageRow->addStretch();
    auto *checkHint = new QLabel(
        "Після запуску програми й підключення диска вона перевіряє, що змінилося в теках. "
        "«Лише коли комп'ютер вільний» - перевірка чекає, поки ви не користуєтеся комп'ютером "
        "і інші програми його не навантажують; «У фоні» - іде з найнижчим пріоритетом; "
        "«Швидко» - на повну швидкість. Синхронізація, яку ви запускаєте, завжди йде першою, а "
        "перевірка продовжується після неї з тієї теки, де зупинилася. Теки, перевірені "
        "нещодавніше, ніж вказано, після перезапуску не перевіряються вдруге.");
    checkHint->setObjectName("hint");
    checkHint->setWordWrap(true);
    cv->addWidget(m_checkMode);
    cv->addLayout(ageRow);
    cv->addWidget(checkHint);

    auto *bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    bb->button(QDialogButtonBox::Ok)->setText("Зберегти");
    bb->button(QDialogButtonBox::Ok)->setObjectName("primary");
    bb->button(QDialogButtonBox::Cancel)->setText("Скасувати");
    connect(bb, &QDialogButtonBox::accepted, this, &SettingsDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, this, &QDialog::reject);

    auto *lay = new QVBoxLayout(this);
    lay->addWidget(general);
    lay->addWidget(check);
    auto *version = new QLabel("Версія програми: " + appver::full());
    version->setObjectName("hint");
    version->setTextInteractionFlags(Qt::TextSelectableByMouse);
    lay->addWidget(version);

    // Diagnostic log: where it is, to send it when something went wrong.
    const QString logDir = QDir::toNativeSeparators(logging::folder());
    auto *logRow = new QHBoxLayout;
    logRow->addWidget(new QLabel("Файли діагностики:"));
    auto *logPath = new QLabel;
    logPath->setObjectName("hint");
    logPath->setText(logPath->fontMetrics().elidedText(logDir, Qt::ElideMiddle, 300));
    logPath->setToolTip(logDir);
    logRow->addWidget(logPath, 1);
    auto *openLog = new QPushButton("Відкрити теку діагностики");
    logRow->addWidget(openLog);
    lay->addLayout(logRow);
    connect(openLog, &QPushButton::clicked, this, []() {
        QDir().mkpath(logging::folder());
        QDesktopServices::openUrl(QUrl::fromLocalFile(logging::folder()));
    });
    lay->addWidget(bb);
}

void SettingsDialog::accept()
{
    AppOptions o = m_c->options();
    o.closeToTray = m_tray->isChecked();
    o.notifications = m_notify->isChecked();
    o.remindDays = m_remind->value();
    o.computerName = m_computer->text().trimmed();
    o.checkMode = m_checkMode->currentData().toInt();
    o.checkMaxAgeHours = m_checkAge->value();
    o.look = m_look->currentData().toString();
    m_c->setOptions(o);
    Config::setAutostart(m_autostart->isChecked());
    QDialog::accept();
}

QString SettingsDialog::restartBlockedBy(const ActivityInfo &a)
{
    using I = ActivityInfo;
    switch (a.kind) {
    case I::Idle:
    case I::Queued:       // nothing runs
    case I::Optimizing:   // Windows optimizes the drive, not this program
    case I::Waiting:      // a background check waits for the computer
    case I::Verifying:
    case I::VerifyFinishing:
        return {};
    case I::Checking:
        return a.background ? QString() : QString("перевірка змін");
    case I::Stopping: {
        // The job asked to stop has not returned yet: a sync may still be writing.
        if (a.stoppingKind == I::VerifyJob
            || (a.stoppingKind == I::CheckJob && a.stoppingBackground))
            return {};
        return "зупинка попередньої дії";
    }
    default:
        break;
    }
    const QString noun = BusyIndicator::jobNoun(busymap::toBusy(a).kind);
    return noun.isEmpty() ? QString("робота") : noun;
}

void SettingsDialog::restartNow()
{
    // As «Вийти» in the tray: work that changes the copy (a sync, a move, a repair, a check
    // the user asked for) is not cut short; a background check or a verification just stops.
    const ActivityInfo a = m_c->activity();
    const QString job = restartBlockedBy(a);
    if (!job.isEmpty()) {
        const QString where = a.setName.isEmpty() ? QString() : QString(" (%1)").arg(a.setName);
        QMessageBox::information(this, "Перезапуск",
                                 QString("Зараз іде %1%2. Збережіть налаштування й "
                                         "перезапустіть програму, коли робота завершиться.")
                                     .arg(job, where));
        return;
    }
    accept();   // saves the options, the look among them
    // A check or a verification just stops, as when Windows ends the session.
    if (m_c->busy())
        m_c->cancel();
    // main() starts the new instance once this one is gone (the property "restart" there);
    // exit, not quit: quit() would close the main window, which goes to the tray instead.
    qApp->setProperty("restart", true);
    QTimer::singleShot(0, qApp, []() { QCoreApplication::exit(0); });
}
