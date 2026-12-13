/*
 * LocalStorage - project folders backup to an external drive
 * File:    logger.cpp
 * Author:  Astor
 * Created: 12.12.2026   Version: 1.0   Modified: 12.12.2026
 */
#include "logger.h"
#include "appversion.h"
#include "config.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QMutex>
#include <QSysInfo>

#include <atomic>
#include <cstring>

namespace {

const int kKeep = 3;   // localstorage.1.log ... .3.log

// The members below the mutex are used under it, from any thread.
struct State {
    QMutex mutex;
    QFile file;                   // one object, closed and opened again on rotation
    QString dir;                  // log folder, fixed at install()
    qint64 size = 0;              // bytes in the file
    qint64 rotateAt = 0;          // rotate before the file grows past it
    qint64 maxSize = 2 * 1024 * 1024;
    std::atomic<bool> debug{false};
    std::atomic<bool> installed{false};
    std::atomic<QtMessageHandler> prev{nullptr};
};

// Never destroyed: messages may come while static objects are being destroyed.
State &state()
{
    static State *s = new State;
    return *s;
}

// A message written while writing one (a warning of QFile, say) only goes to prev.
thread_local bool t_inside = false;

QString rotated(const State &s, int n)
{
    return s.dir + QString("/localstorage.%1.log").arg(n);
}

bool openFile(State &s)
{
    s.file.setFileName(s.dir + "/localstorage.log");
    if (!s.file.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Unbuffered))
        return false;
    s.size = s.file.size();
    return true;
}

// localstorage.log -> .1 -> .2 -> .3, the oldest is dropped.
void rotate(State &s)
{
    s.file.close();
    QFile::remove(rotated(s, kKeep));
    for (int n = kKeep - 1; n >= 1; --n)
        if (QFile::exists(rotated(s, n)))
            QFile::rename(rotated(s, n), rotated(s, n + 1));
    const bool moved = QFile::rename(s.file.fileName(), rotated(s, 1));
    if (!openFile(s))
        return;
    // Not renamed (held open by another process): go on appending, try again later.
    s.rotateAt = moved ? s.maxSize : s.size + s.maxSize;
}

char levelOf(QtMsgType type)
{
    switch (type) {
    case QtDebugMsg:
        return 'D';
    case QtInfoMsg:
        return 'I';
    case QtWarningMsg:
        return 'W';
    case QtCriticalMsg:
    case QtFatalMsg:
        return 'E';
    }
    return 'I';
}

void write(QtMsgType type, const QMessageLogContext &ctx, const QString &msg)
{
    State &s = state();
    if (type == QtDebugMsg && !s.debug)
        return;
    QString text = msg;
    text.replace("\r\n", "\n");
    text.replace('\n', "\n    ");   // continuation lines stay with their entry
    QString line = QDateTime::currentDateTime().toString("yyyy-MM-dd HH:mm:ss.zzz") + " ["
                   + QChar(levelOf(type)) + "] ";
    if (ctx.category && std::strcmp(ctx.category, "default") != 0)
        line += QString::fromLatin1(ctx.category) + ": ";
    line += text;
#ifdef Q_OS_WIN
    line += "\r\n";
#else
    line += '\n';
#endif
    const QByteArray bytes = line.toUtf8();

    QMutexLocker lock(&s.mutex);
    if (!s.file.isOpen())
        return;
    if (s.size > 0 && s.size + bytes.size() > s.rotateAt) {
        rotate(s);
        if (!s.file.isOpen())
            return;
    }
    const qint64 n = s.file.write(bytes);
    if (n > 0)
        s.size += n;
    s.file.flush();
}

void handler(QtMsgType type, const QMessageLogContext &ctx, const QString &msg)
{
    if (!t_inside) {
        t_inside = true;
        write(type, ctx, msg);
        t_inside = false;
    }
    if (QtMessageHandler prev = state().prev.load())
        prev(type, ctx, msg);
}

}

namespace logging {

QString folder()
{
    return QDir(Config::dataDir()).filePath("log");
}

QString filePath()
{
    return QDir(folder()).filePath("localstorage.log");
}

qint64 maxSize()
{
    State &s = state();
    QMutexLocker lock(&s.mutex);
    return s.maxSize;
}

void setMaxSize(qint64 bytes)
{
    State &s = state();
    QMutexLocker lock(&s.mutex);
    s.maxSize = qMax<qint64>(bytes, 1024);
    s.rotateAt = s.maxSize;
}

bool install(bool debug)
{
    uninstall();
    State &s = state();
    {
        QMutexLocker lock(&s.mutex);
        s.debug = debug;
        s.rotateAt = s.maxSize;
        s.dir = QDir::cleanPath(folder());
        if (QDir().mkpath(s.dir) && openFile(s) && s.size > s.maxSize)
            rotate(s);
    }
    s.prev.store(qInstallMessageHandler(handler));
    s.installed = true;
    return active();
}

void uninstall()
{
    State &s = state();
    if (!s.installed.exchange(false))
        return;
    qInstallMessageHandler(s.prev.load());
    QMutexLocker lock(&s.mutex);
    s.file.close();
    s.size = 0;
}

bool active()
{
    State &s = state();
    QMutexLocker lock(&s.mutex);
    return s.file.isOpen();
}

bool debugWanted(const QStringList &args)
{
    return qEnvironmentVariable("LOCALSTORAGE_DEBUG") == "1" || args.contains("--debug");
}

void logStartup()
{
    const bool debug = state().debug;
    qInfo().noquote() << QString("=== %1 started, pid %2; Qt %3 (built with %4); %5, "
                                 "kernel %6, %7; data folder: %8%9")
                             .arg("LocalStorage " + appver::full())
                             .arg(QCoreApplication::applicationPid())
                             .arg(qVersion(), QT_VERSION_STR, QSysInfo::prettyProductName(),
                                  QSysInfo::kernelVersion(),
                                  QSysInfo::currentCpuArchitecture(),
                                  QDir::toNativeSeparators(Config::dataDir()),
                                  debug ? "; debug lines on" : "");
}

}
