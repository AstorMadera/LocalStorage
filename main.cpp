/*
 * LocalStorage - project folders backup to an external drive
 * File:    main.cpp
 * Author:  Astor
 * Created: 04.12.2026   Version: 1.2   Modified: 13.12.2026
 */
#include "appversion.h"
#include "controller.h"
#include "logger.h"
#include "logwiring.h"
#include "mainwindow.h"
#include "theme.h"

#include <QTimer>
#include <QApplication>
#include <QLibraryInfo>
#include <QTranslator>
#include <QLocalServer>
#include <QLocalSocket>
#include <QMessageBox>
#include <QProcess>

#include <cstdlib>

// «Перезапустити зараз» in the settings: SettingsDialog sets the property "restart" on qApp and
// exits the event loop. The new instance starts after main() has returned, so this one's
// single-instance server, log and settings are already released (it would otherwise just
// ask this one to show its window).
static QString g_restartExe;
static QStringList g_restartArgs;

static void restartAtExit(const QStringList &args)
{
    g_restartExe = QCoreApplication::applicationFilePath();
    g_restartArgs = args.mid(1);
    g_restartArgs.removeAll("--minimized");
    std::atexit([]() {
        qInstallMessageHandler(nullptr);   // the log of this instance is closed
        QProcess::startDetached(g_restartExe, g_restartArgs);
    });
}

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);
    // No organization name: the data folder is %APPDATA%\LocalStorage.
    QApplication::setApplicationName("LocalStorage");
    QApplication::setApplicationVersion(appver::version());
    QApplication::setQuitOnLastWindowClosed(false);

    const QStringList args = app.arguments();
    const int di = args.indexOf("--data");
    const bool ownData = di > 0 && di + 1 < args.size();
    if (ownData)
        Config::setDataDir(args[di + 1]);

    const QString serverName = "LocalStorage-" + qEnvironmentVariable("USERNAME")
                               + (di > 0 ? "-" + QString::number(qHash(Config::dataDir())) : QString());
    {
        QLocalSocket probe;
        probe.connectToServer(serverName);
        if (probe.waitForConnected(300)) {
            probe.write("show");
            probe.waitForBytesWritten(300);
            return 0;
        }
    }
    QLocalServer::removeServer(serverName);
    QLocalServer server;
    server.listen(serverName);

    // Diagnostic log in <data folder>/log; only this (first) instance writes it.
    logging::install(logging::debugWanted(args));
    logging::logStartup();

    qRegisterMetaType<Plan>();
    qRegisterMetaType<Verdict>();
    qRegisterMetaType<DriveInfo>();
    qRegisterMetaType<RunResult>();
    qRegisterMetaType<Progress>();

    QTranslator qtTr;
    if (qtTr.load("qtbase_uk", QLibraryInfo::path(QLibraryInfo::TranslationsPath))
        || qtTr.load("qtbase_uk", QCoreApplication::applicationDirPath() + "/translations"))
        app.installTranslator(&qtTr);

    // The look (settings «Вигляд»), read before anything else is built.
    const QString look = Config::normalizedLook(Config::readOption("look").toString());
    app.setProperty("startLook", look);   // SettingsDialog: whether a restart is needed
    theme::requestLook(theme::lookFromKey(look));
    theme::apply(app);
    app.setWindowIcon(theme::appIcon());

    // The program itself restores categories from the backup drives and writes its record
    // there (tests never do).
    Controller::allowRealDrives(true);
    Controller controller;
    logging::attach(&controller);
    QString err;
    if (!controller.init(&err)) {
        qWarning().noquote() << "settings not read:" << err;
        QMessageBox::warning(nullptr, "LocalStorage",
                             "Не вдалося прочитати налаштування: " + err
                                 + "\nПрограма почне з порожнього переліку категорій.");
    }

    MainWindow w(&controller);
    QObject::connect(&server, &QLocalServer::newConnection, &w, [&]() {
        while (QLocalSocket *s = server.nextPendingConnection()) {
            QObject::connect(s, &QLocalSocket::disconnected, s, &QObject::deleteLater);
            w.showFromTray();
        }
    });
    if (!args.contains("--minimized")) {
        w.show();
        QTimer::singleShot(0, &w, [&w]() { w.firstRun(); });
    }
    const int code = app.exec();
    qInfo() << "=== stopped, exit code" << code;
    if (app.property("restart").toBool())
        restartAtExit(args);
    return code;
}
