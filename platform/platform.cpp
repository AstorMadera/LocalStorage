/*
 * LocalStorage - project folders backup to an external drive
 * File:    platform.cpp
 * Author:  Astor
 * Created: 04.12.2026   Version: 1.2   Modified: 13.12.2026
 */
#include "platform.h"

#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QProcess>
#include <QStorageInfo>

#include <mutex>

#ifdef Q_OS_WIN
#include <windows.h>
#include <winioctl.h>
#include <shellapi.h>

static std::wstring wide(const QString &s)
{
    return QDir::toNativeSeparators(s).toStdWString();
}

static quint64 ticks(const FILETIME &f)
{
    return (quint64(f.dwHighDateTime) << 32) | f.dwLowDateTime;
}

// Baseline of the CPU counters, shared by every systemLoad() caller.
namespace {
struct CpuSampler {
    std::mutex mutex;
    bool started = false;
    ULONGLONG at = 0;          // GetTickCount64 of the baseline
    quint64 idle = 0, total = 0, own = 0;
    int cpu = -1, ownCpu = -1; // last measured values
};
}

static void measureCpu(platform::SystemLoad *l)
{
    static CpuSampler s;
    FILETIME idle, kernel, user, created, exited, pKernel, pUser;
    if (!GetSystemTimes(&idle, &kernel, &user)
        || !GetProcessTimes(GetCurrentProcess(), &created, &exited, &pKernel, &pUser))
        return;
    // Kernel time includes idle time; all values are summed over the cores.
    const quint64 i = ticks(idle), t = ticks(kernel) + ticks(user);
    const quint64 o = ticks(pKernel) + ticks(pUser);
    const ULONGLONG now = GetTickCount64();
    std::lock_guard<std::mutex> lock(s.mutex);
    if (s.started && now - s.at >= 250 && t > s.total) {
        const double dt = double(t - s.total);
        const double busy = dt - double(i >= s.idle ? i - s.idle : 0);
        const double mine = double(o >= s.own ? o - s.own : 0);
        s.cpu = qBound(0, qRound(100.0 * busy / dt), 100);
        s.ownCpu = qBound(0, qRound(100.0 * mine / dt), 100);
    }
    if (!s.started || now - s.at >= 250) {
        s.started = true;
        s.at = now;
        s.idle = i;
        s.total = t;
        s.own = o;
    }
    l->cpuPercent = s.cpu;
    l->ownCpuPercent = s.ownCpu;
}
#endif

namespace platform {
bool isRemovable(const QString &root)
{
#ifdef Q_OS_WIN
    const std::wstring r = wide(root.left(2) + "\\");
    return GetDriveTypeW(r.c_str()) == DRIVE_REMOVABLE;
#else
    Q_UNUSED(root)
    return false;
#endif
}

bool volumeInfo(const QString &root, VolumeInfo *v)
{
#ifdef Q_OS_WIN
    const std::wstring r = wide(root.left(2) + "\\");
    DWORD oldMode = 0;
    SetThreadErrorMode(SEM_FAILCRITICALERRORS, &oldMode);
    wchar_t name[MAX_PATH + 1] = {0}, fs[MAX_PATH + 1] = {0};
    DWORD serial = 0, maxLen = 0, flags = 0;
    const bool ok = GetVolumeInformationW(r.c_str(), name, MAX_PATH + 1, &serial, &maxLen,
                                          &flags, fs, MAX_PATH + 1);
    ULARGE_INTEGER freeAvail{}, total{};
    const bool space = ok && GetDiskFreeSpaceExW(r.c_str(), &freeAvail, &total, nullptr);
    SetThreadErrorMode(oldMode, nullptr);
    if (!ok)
        return false;
    v->label = QString::fromWCharArray(name);
    v->fsType = QString::fromWCharArray(fs);
    v->readOnly = flags & FILE_READ_ONLY_VOLUME;
    v->bytesFree = space ? qint64(freeAvail.QuadPart) : 0;
    v->bytesTotal = space ? qint64(total.QuadPart) : 0;
    return true;
#else
    QStorageInfo si(root);
    if (!si.isValid() || !si.isReady())
        return false;
    v->label = si.name();
    v->fsType = QString::fromLatin1(si.fileSystemType());
    v->readOnly = si.isReadOnly();
    v->bytesFree = si.bytesAvailable();
    v->bytesTotal = si.bytesTotal();
    return true;
#endif
}

bool isLocalDrive(const QString &root)
{
#ifdef Q_OS_WIN
    const std::wstring r = wide(root.left(2) + "\\");
    const UINT t = GetDriveTypeW(r.c_str());
    return t == DRIVE_FIXED || t == DRIVE_REMOVABLE;
#else
    Q_UNUSED(root)
    return true;
#endif
}

void setHidden(const QString &path)
{
#ifdef Q_OS_WIN
    const std::wstring p = wide(longPath(path));
    const DWORD a = GetFileAttributesW(p.c_str());
    if (a != INVALID_FILE_ATTRIBUTES)
        SetFileAttributesW(p.c_str(), a | FILE_ATTRIBUTE_HIDDEN);
#else
    Q_UNUSED(path)
#endif
}

QString longPath(const QString &path)
{
#ifdef Q_OS_WIN
    // Windows counts MAX_PATH with the terminating zero; folders get 12 characters less.
    // From 240 on, "\\?\" is put before the whole path so no limit applies (it also turns off
    // Windows' own clean-up of the path: hence absolute, cleaned and with '\').
    const QString n = QDir::toNativeSeparators(path);
    if (n.size() < 240 || n.startsWith("\\\\?\\") || n.startsWith("\\\\.\\"))
        return n;
    const QString abs =
        QDir::toNativeSeparators(QDir::cleanPath(QFileInfo(QDir::fromNativeSeparators(path))
                                                     .absoluteFilePath()));
    if (abs.startsWith("\\\\"))
        return "\\\\?\\UNC\\" + abs.mid(2);
    return "\\\\?\\" + abs;
#else
    return path;
#endif
}

QString finalPath(const QString &path)
{
#ifdef Q_OS_WIN
    // QFileInfo::canonicalFilePath() does not follow junctions; the handle's path does
    // (junctions, symbolic links, mount points, 8.3 names).
    const std::wstring p = wide(longPath(QDir::cleanPath(QFileInfo(path).absoluteFilePath())));
    const HANDLE h = CreateFileW(p.c_str(), FILE_READ_ATTRIBUTES,
                                 FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                 OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (h == INVALID_HANDLE_VALUE)
        return {};
    QString out;
    for (const DWORD kind : {DWORD(VOLUME_NAME_DOS), DWORD(VOLUME_NAME_GUID)}) {
        std::wstring buf(512, L'\0');
        DWORD n = GetFinalPathNameByHandleW(h, &buf[0], DWORD(buf.size()), kind);
        if (n >= buf.size()) {
            buf.resize(n + 1);
            n = GetFinalPathNameByHandleW(h, &buf[0], DWORD(buf.size()), kind);
        }
        if (n > 0 && n < buf.size()) {
            out = QString::fromWCharArray(buf.c_str(), int(n));
            break;
        }
    }
    CloseHandle(h);
    if (out.startsWith("\\\\?\\UNC\\"))
        out = "\\\\" + out.mid(8);
    else if (out.startsWith("\\\\?\\") && out.size() > 6 && out[5] == ':')
        out = out.mid(4);   // "\\?\C:\..." -> "C:\..."; a volume GUID path keeps its prefix
    return QDir::cleanPath(QDir::fromNativeSeparators(out));
#else
    return QFileInfo(path).canonicalFilePath();
#endif
}

bool sameFileName(const QString &a, const QString &b)
{
#ifdef Q_OS_WIN
    if (a.size() != b.size())
        return false;   // Windows' uppercase table maps one UTF-16 unit to one
    return CompareStringOrdinal(reinterpret_cast<LPCWCH>(a.utf16()), int(a.size()),
                                reinterpret_cast<LPCWCH>(b.utf16()), int(b.size()), TRUE)
           == CSTR_EQUAL;
#else
    return a == b;
#endif
}

quint32 volumeSerial(const QString &root)
{
#ifdef Q_OS_WIN
    if (root.size() < 2 || root[1] != ':')
        return 0;
    const std::wstring r = wide(root.left(2) + "\\");
    DWORD oldMode = 0;
    SetThreadErrorMode(SEM_FAILCRITICALERRORS, &oldMode);
    DWORD serial = 0;
    const bool ok = GetVolumeInformationW(r.c_str(), nullptr, 0, &serial, nullptr, nullptr,
                                          nullptr, 0);
    SetThreadErrorMode(oldMode, nullptr);
    return ok ? quint32(serial) : 0;
#else
    Q_UNUSED(root)
    return 0;
#endif
}

QString systemProgram(const QString &program)
{
    if (program.isEmpty() || program.contains('/') || program.contains('\\')
        || program.contains(':'))
        return program;
#ifdef Q_OS_WIN
    wchar_t dir[MAX_PATH + 1] = {0};
    const UINT n = GetSystemDirectoryW(dir, MAX_PATH + 1);
    if (n == 0 || n > MAX_PATH)
        return {};   // never fall back to a search that could find a planted copy
    return QDir::toNativeSeparators(QDir(QString::fromWCharArray(dir, int(n))).filePath(program));
#else
    return program;
#endif
}

bool canListDir(const QString &dir)
{
#ifdef Q_OS_WIN
    const std::wstring pattern = wide(longPath(QDir(dir).filePath("*")));
    WIN32_FIND_DATAW fd;
    const HANDLE h = FindFirstFileExW(pattern.c_str(), FindExInfoBasic, &fd,
                                      FindExSearchNameMatch, nullptr, 0);
    if (h == INVALID_HANDLE_VALUE)
        return GetLastError() == ERROR_FILE_NOT_FOUND;
    FindClose(h);
    return true;
#else
    return QDir(dir).isReadable();
#endif
}

#ifdef Q_OS_WIN
// The folder for a listing of its own: absolute, '\', always with "\\?\" (also below 240
// characters), so Windows neither limits the length nor trims trailing dots and spaces of
// folder names.
static QString listPath(const QString &dir)
{
    QString p = QDir::fromNativeSeparators(dir);
    if (p.startsWith("//?/") || p.startsWith("//./"))
        return QDir::toNativeSeparators(p);
    if (p.size() == 2 && p[1] == ':')
        p += '/';   // "E:" is the drive's root here
    if (QDir::isRelativePath(p))
        p = QDir::currentPath() + '/' + p;
    p = QDir::cleanPath(p);
    const QString n = QDir::toNativeSeparators(p);
    if (p.size() >= 3 && p[1] == ':' && p[2] == '/' && p[0].isLetter())
        return "\\\\?\\" + n;
    if (p.startsWith("//"))
        return "\\\\?\\UNC\\" + n.mid(2);
    return n;   // "/folder" without a drive: as Windows takes it
}

// As QFileInfo::lastModified().toMSecsSinceEpoch() for the same FILETIME: Qt goes through
// FileTimeToSystemTime (whole milliseconds, rounded down; tst_speedscan compares them from
// 1601 to 30828 and around daylight-saving changes). A time of 0 is "no time" to Qt, an
// invalid QDateTime, whose toMSecsSinceEpoch() is 0; FileTimeToSystemTime takes nothing above
// 0x7FFFFFFFFFFFFFFF.
static qint64 fileTimeMs(const FILETIME &f)
{
    const quint64 t = ticks(f);
    if (t == 0 || t > quint64(0x7FFFFFFFFFFFFFFFLL))
        return 0;
    return qint64(t / 10000) - 11644473600000LL;   // 1601-01-01 -> 1970-01-01
}
#endif

bool canOpenDir(const QString &dir)
{
#ifdef Q_OS_WIN
    QString pattern = listPath(dir);
    if (!pattern.endsWith('\\'))
        pattern += '\\';
    pattern += '*';
    WIN32_FIND_DATAW fd;
    const HANDLE h = FindFirstFileExW(reinterpret_cast<LPCWSTR>(pattern.utf16()), FindExInfoBasic,
                                      &fd, FindExSearchNameMatch, nullptr, 0);
    if (h == INVALID_HANDLE_VALUE)
        return GetLastError() == ERROR_FILE_NOT_FOUND;   // a drive's root without "."
    FindClose(h);
    return true;
#else
    return QFileInfo(dir).isDir() && QDir(dir).isReadable();
#endif
}

bool fileSizeTime(const QString &path, qint64 *size, qint64 *mtimeMs, bool *isDir,
                  quint32 *error)
{
    if (fileSizeTimeHook) {
        if (const quint32 e = fileSizeTimeHook(path)) {
            if (error)
                *error = e;
            return false;
        }
    }
#ifdef Q_OS_WIN
    const QString p = listPath(path);
    WIN32_FILE_ATTRIBUTE_DATA d;
    if (!GetFileAttributesExW(reinterpret_cast<LPCWSTR>(p.utf16()), GetFileExInfoStandard, &d)) {
        if (error)
            *error = quint32(GetLastError());
        return false;
    }
    const bool dir = d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY;
    if (isDir)
        *isDir = dir;
    *size = dir ? 0 : qint64((quint64(d.nFileSizeHigh) << 32) | d.nFileSizeLow);
    *mtimeMs = fileTimeMs(d.ftLastWriteTime);
    return true;
#else
    const QFileInfo fi(path);
    if (!fi.exists()) {
        if (error)
            *error = kErrorFileNotFound;
        return false;
    }
    if (isDir)
        *isDir = fi.isDir();
    *size = fi.isDir() ? 0 : fi.size();
    *mtimeMs = fi.lastModified().toMSecsSinceEpoch();
    return true;
#endif
}

bool listDir(const QString &dir, QVector<DirEntry> *out, QString *error,
             const std::function<bool()> &poll, bool *stopped)
{
    out->clear();
    if (stopped)
        *stopped = false;
    if (listDirHook) {
        if (const quint32 e = listDirHook(dir)) {
            if (error)
                *error = QString("Не вдалося прочитати теку %1 (код Windows %2)")
                             .arg(QDir::toNativeSeparators(dir))
                             .arg(e);
            return false;
        }
    }
    // The folder is open while poll runs: poll only checks a stop (see platform.h).
    auto polled = [&poll]() {
        if (listPollHook)
            listPollHook(true);
        const bool go = poll();
        if (listPollHook)
            listPollHook(false);
        return go;
    };
#ifdef Q_OS_WIN
    QString pattern = listPath(dir);
    if (!pattern.endsWith('\\'))
        pattern += '\\';
    pattern += '*';
    WIN32_FIND_DATAW fd;
    // Basic: no 8.3 name; large fetch: fewer calls into the file system for big folders.
    const HANDLE h = FindFirstFileExW(reinterpret_cast<LPCWSTR>(pattern.utf16()), FindExInfoBasic,
                                      &fd, FindExSearchNameMatch, nullptr,
                                      FIND_FIRST_EX_LARGE_FETCH);
    if (h == INVALID_HANDLE_VALUE) {
        const DWORD e = GetLastError();
        if (e == ERROR_FILE_NOT_FOUND)
            return true;   // nothing at all, not even "." (a drive's root)
        if (error)
            *error = QString("Не вдалося прочитати теку %1 (код Windows %2)")
                         .arg(QDir::toNativeSeparators(dir))
                         .arg(e);
        return false;
    }
    int n = 0;
    bool ok = true;
    do {
        const wchar_t *c = fd.cFileName;
        if (c[0] == L'.' && (c[1] == 0 || (c[1] == L'.' && c[2] == 0)))
            continue;
        DirEntry e;
        e.name = QString::fromWCharArray(c);
        const DWORD a = fd.dwFileAttributes;
        e.isDir = a & FILE_ATTRIBUTE_DIRECTORY;
        // dwReserved0 holds the reparse tag only when the attribute says it is one.
        e.isLink = (a & FILE_ATTRIBUTE_REPARSE_POINT)
                   && (fd.dwReserved0 == IO_REPARSE_TAG_SYMLINK
                       || fd.dwReserved0 == IO_REPARSE_TAG_MOUNT_POINT);
        e.hidden = a & FILE_ATTRIBUTE_HIDDEN;
        e.system = a & FILE_ATTRIBUTE_SYSTEM;
        e.size = e.isDir ? 0 : qint64((quint64(fd.nFileSizeHigh) << 32) | fd.nFileSizeLow);
        e.mtimeMs = fileTimeMs(fd.ftLastWriteTime);
        out->append(std::move(e));
        if ((++n & 255) == 0 && poll && !polled()) {
            ok = false;
            break;
        }
    } while (FindNextFileW(h, &fd));
    const DWORD e = ok ? GetLastError() : DWORD(ERROR_NO_MORE_FILES);
    FindClose(h);
    if (!ok) {
        out->clear();
        if (stopped)
            *stopped = true;
        if (error)
            *error = "Перелік теки зупинено";
        return false;
    }
    if (e != ERROR_NO_MORE_FILES) {
        // Broken off half way (device gone, I/O error): no listing rather than half of one.
        out->clear();
        if (error)
            *error = QString("Не вдалося дочитати теку %1 (код Windows %2)")
                         .arg(QDir::toNativeSeparators(dir))
                         .arg(e);
        return false;
    }
    return true;
#else
    QDir d(dir);
    if (!d.exists()) {
        if (error)
            *error = QString("Не вдалося прочитати теку %1").arg(dir);
        return false;
    }
    int n = 0;
    QDirIterator it(dir, QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System);
    while (it.hasNext()) {
        const QFileInfo fi = it.nextFileInfo();
        DirEntry e;
        e.name = fi.fileName();
        e.isLink = fi.isSymLink();
        e.isDir = fi.isDir();
        e.hidden = fi.isHidden();
        e.size = e.isDir ? 0 : fi.size();
        e.mtimeMs = fi.lastModified().toMSecsSinceEpoch();
        out->append(std::move(e));
        if ((++n & 255) == 0 && poll && !polled()) {
            out->clear();
            if (stopped)
                *stopped = true;
            if (error)
                *error = "Перелік теки зупинено";
            return false;
        }
    }
    return true;
#endif
}

bool replaceFile(const QString &tmp, const QString &dst, QString *error)
{
#ifdef Q_OS_WIN
    const std::wstring a = wide(longPath(tmp)), b = wide(longPath(dst));
    const DWORD attr = GetFileAttributesW(b.c_str());
    if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_READONLY))
        SetFileAttributesW(b.c_str(), attr & ~FILE_ATTRIBUTE_READONLY);
    if (MoveFileExW(a.c_str(), b.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        return true;
    if (error)
        *error = QString("Не вдалося замінити файл (код Windows %1)").arg(GetLastError());
    return false;
#else
    QFile::remove(dst);
    if (QFile::rename(tmp, dst))
        return true;
    if (error)
        *error = "Не вдалося замінити файл";
    return false;
#endif
}

bool ejectVolume(const QString &root, QString *error)
{
#ifdef Q_OS_WIN
    const std::wstring path = L"\\\\.\\" + root.left(2).toStdWString();
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0,
                           nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        if (error)
            *error = QString("Не вдалося відкрити том (код Windows %1)").arg(GetLastError());
        return false;
    }
    DWORD bytes = 0;
    // Lock, dismount, eject. A dismounted volume is safe to unplug even if eject fails.
    bool locked = false;
    for (int i = 0; i < 10 && !locked; ++i) {
        locked = DeviceIoControl(h, FSCTL_LOCK_VOLUME, nullptr, 0, nullptr, 0, &bytes, nullptr);
        if (!locked)
            Sleep(300);
    }
    if (!locked) {
        CloseHandle(h);
        if (error)
            *error = "Диск використовує інша програма (наприклад, відкрито файл або "
                     "вікно Провідника). Закрийте її й повторіть.";
        return false;
    }
    DeviceIoControl(h, FSCTL_DISMOUNT_VOLUME, nullptr, 0, nullptr, 0, &bytes, nullptr);
    PREVENT_MEDIA_REMOVAL pmr;
    pmr.PreventMediaRemoval = FALSE;
    DeviceIoControl(h, IOCTL_STORAGE_MEDIA_REMOVAL, &pmr, sizeof(pmr), nullptr, 0, &bytes,
                    nullptr);
    const bool ejected = DeviceIoControl(h, IOCTL_STORAGE_EJECT_MEDIA, nullptr, 0, nullptr, 0,
                                         &bytes, nullptr);
    CloseHandle(h);
    if (!ejected && error)
        *error = "Том демонтовано, але диск не вийнято програмно. Його вже можна "
                 "від'єднати.";
    return true;
#else
    Q_UNUSED(root)
    if (error)
        *error = "Підтримується лише у Windows";
    return false;
#endif
}

bool showInExplorer(const QString &path)
{
    QString p = QDir::cleanPath(QDir::fromNativeSeparators(path));
    if (p.isEmpty())
        return false;
    const bool exact = QFileInfo::exists(p);
    while (!QFileInfo(p).isDir()) {
        const QString up = QFileInfo(p).absolutePath();
        if (up == p)
            return false;
        p = up;
    }
#ifdef Q_OS_WIN
    QProcess explorer;
    explorer.setProgram("explorer.exe");
    const QString target = QDir::toNativeSeparators(
        exact ? QDir::cleanPath(QDir::fromNativeSeparators(path)) : p);
    explorer.setNativeArguments(exact ? "/select,\"" + target + "\"" : "\"" + target + "\"");
    if (!explorer.startDetached())
        return false;
#else
    if (!QProcess::startDetached("xdg-open", {p}))
        return false;
#endif
    return exact;
}

quintptr startElevated(const QString &program, const QString &arguments, QString *error)
{
#ifdef Q_OS_WIN
    // A bare name would also be looked for in the current folder: only the system one counts.
    const QString path = systemProgram(program);
    if (path.isEmpty()) {
        if (error)
            *error = QString("Не вдалося знайти %1 у системній теці Windows.").arg(program);
        return 0;
    }
    const std::wstring file = path.toStdWString();
    const std::wstring args = arguments.toStdWString();
    SHELLEXECUTEINFOW info = {};
    info.cbSize = sizeof(info);
    info.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
    info.lpVerb = L"runas";
    info.lpFile = file.c_str();
    info.lpParameters = args.c_str();
    info.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&info) || !info.hProcess) {
        const DWORD e = GetLastError();
        if (error)
            *error = e == ERROR_CANCELLED
                         ? QString("Права адміністратора не надано - запуск скасовано.")
                         : QString("Не вдалося запустити %1 (код %2).").arg(program).arg(e);
        return 0;
    }
    return quintptr(info.hProcess);
#else
    Q_UNUSED(program)
    Q_UNUSED(arguments)
    if (error)
        *error = "Підтримується лише у Windows";
    return 0;
#endif
}

bool processRunning(quintptr handle)
{
#ifdef Q_OS_WIN
    if (!handle)
        return false;
    if (WaitForSingleObject(HANDLE(handle), 0) == WAIT_TIMEOUT)
        return true;
    CloseHandle(HANDLE(handle));
    return false;
#else
    Q_UNUSED(handle)
    return false;
#endif
}

bool setThreadBackground(bool on)
{
#ifdef Q_OS_WIN
    if (SetThreadPriority(GetCurrentThread(),
                          on ? THREAD_MODE_BACKGROUND_BEGIN : THREAD_MODE_BACKGROUND_END))
        return true;
    // Already in (or already out of) background mode: the wanted state holds.
    const DWORD e = GetLastError();
    return e == (on ? ERROR_THREAD_MODE_ALREADY_BACKGROUND : ERROR_THREAD_MODE_NOT_BACKGROUND);
#else
    Q_UNUSED(on)
    return false;
#endif
}

SystemLoad systemLoad()
{
    SystemLoad l;
#ifdef Q_OS_WIN
    LASTINPUTINFO lii = {};
    lii.cbSize = sizeof(lii);
    // DWORD arithmetic: correct across the 49.7-day wrap of the tick count.
    if (GetLastInputInfo(&lii))
        l.userIdleSecs = int(DWORD(GetTickCount() - lii.dwTime) / 1000);
    measureCpu(&l);
    SYSTEM_POWER_STATUS ps = {};
    if (GetSystemPowerStatus(&ps))
        l.onBattery = ps.ACLineStatus == 0;
    QUERY_USER_NOTIFICATION_STATE st = QUNS_ACCEPTS_NOTIFICATIONS;
    if (SUCCEEDED(SHQueryUserNotificationState(&st)))
        l.fullScreenBusy = st == QUNS_BUSY || st == QUNS_RUNNING_D3D_FULL_SCREEN
                           || st == QUNS_PRESENTATION_MODE;
#endif
    return l;
}

bool mayRunWhenIdle(const SystemLoad &load, const IdlePolicy &policy)
{
    return blockers(load, policy) == 0;
}

Blockers blockers(const SystemLoad &load, const IdlePolicy &policy)
{
    Blockers b = 0;
    if (load.onBattery && !policy.allowOnBattery)
        b |= BlockBattery;
    if (load.fullScreenBusy)
        b |= BlockFullScreen;
    if (load.userIdleSecs >= 0 && load.userIdleSecs < policy.minIdleSecs)
        b |= BlockUser;
    if (load.cpuPercent >= 0) {
        const int others = load.ownCpuPercent >= 0 ? qMax(0, load.cpuPercent - load.ownCpuPercent)
                                                   : load.cpuPercent;
        if (others > policy.maxCpuPercent)
            b |= BlockCpu;
    }
    if (load.diskBusyPercent >= 0 && load.diskBusyPercent > policy.maxDiskBusyPercent)
        b |= BlockDisk;
    return b;
}

#ifdef Q_OS_WIN
// Physical disk number of the volume that holds path; -1 when unknown.
static int diskNumber(const QString &path)
{
    wchar_t vol[MAX_PATH + 1] = {};
    if (!GetVolumePathNameW(wide(QDir::cleanPath(path)).c_str(), vol, MAX_PATH))
        return -1;
    std::wstring v(vol);   // "E:\"
    if (v.size() != 3 || v[1] != L':' || GetDriveTypeW(v.c_str()) == DRIVE_REMOTE)
        return -1;
    const std::wstring dev = L"\\\\.\\" + v.substr(0, 2);
    // No access rights asked: a query handle, no elevation, does not lock the volume.
    HANDLE h = CreateFileW(dev.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                           OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE)
        return -1;
    STORAGE_DEVICE_NUMBER n = {};
    DWORD got = 0;
    const bool ok = DeviceIoControl(h, IOCTL_STORAGE_GET_DEVICE_NUMBER, nullptr, 0, &n, sizeof n,
                                    &got, nullptr);
    CloseHandle(h);
    return ok && n.DeviceType == FILE_DEVICE_DISK ? int(n.DeviceNumber) : -1;
}

namespace {
struct DiskSampler {
    std::mutex mutex;
    struct Disk {
        ULONGLONG at = 0;           // GetTickCount64 of the baseline
        qint64 idle = 0, query = 0; // DISK_PERFORMANCE, 100 ns units
        int busy = -1;              // last measured value
    };
    QHash<int, Disk> disks;
    QHash<QString, int> numbers;   // volume root (upper case) -> disk number
};
}

static int measureDisk(const QString &root)
{
    static DiskSampler s;
    const QString key = QDir::cleanPath(root).left(2).toUpper();
    int num;
    {
        std::lock_guard<std::mutex> lock(s.mutex);
        num = s.numbers.value(key, -2);
    }
    if (num == -2) {
        num = diskNumber(root);
        std::lock_guard<std::mutex> lock(s.mutex);
        s.numbers.insert(key, num);
    }
    if (num < 0)
        return -1;
    const std::wstring dev = L"\\\\.\\PhysicalDrive" + std::to_wstring(num);
    HANDLE h = CreateFileW(dev.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                           OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        std::lock_guard<std::mutex> lock(s.mutex);
        s.numbers.remove(key);   // unplugged or renumbered: look it up again next time
        return -1;
    }
    DISK_PERFORMANCE dp = {};
    DWORD got = 0;
    const bool ok = DeviceIoControl(h, IOCTL_DISK_PERFORMANCE, nullptr, 0, &dp, sizeof dp, &got,
                                    nullptr);
    CloseHandle(h);
    if (!ok)
        return -1;
    const ULONGLONG now = GetTickCount64();
    std::lock_guard<std::mutex> lock(s.mutex);
    DiskSampler::Disk &d = s.disks[num];
    const qint64 idle = dp.IdleTime.QuadPart, query = dp.QueryTime.QuadPart;
    if (d.at && now - d.at >= 250 && query > d.query && idle >= d.idle) {
        const double dt = double(query - d.query);
        d.busy = qBound(0, qRound(100.0 * (1.0 - double(idle - d.idle) / dt)), 100);
    }
    if (!d.at || now - d.at >= 250 || idle < d.idle) {
        d.at = now;
        d.idle = idle;
        d.query = query;
    }
    return d.busy;
}
#endif

int diskBusyPercent(const QString &diskRoot)
{
#ifdef Q_OS_WIN
    return measureDisk(diskRoot);
#else
    Q_UNUSED(diskRoot)
    return -1;
#endif
}

SystemLoad systemLoadFor(const QString &diskRoot)
{
    SystemLoad l = systemLoad();
    l.diskBusyPercent = diskBusyPercent(diskRoot);
    return l;
}

quintptr openCurrentThread()
{
#ifdef Q_OS_WIN
    const HANDLE h = OpenThread(THREAD_SET_INFORMATION | THREAD_QUERY_INFORMATION, FALSE,
                                GetCurrentThreadId());
    return quintptr(h);
#else
    return 0;
#endif
}

void closeThread(quintptr handle)
{
#ifdef Q_OS_WIN
    if (handle)
        CloseHandle(HANDLE(handle));
#else
    Q_UNUSED(handle)
#endif
}

#ifdef Q_OS_WIN
// ntdll thread information: I/O priority has no documented Win32 call. Class 22 =
// ThreadIoPriority, values 0 very low .. 2 normal (raising above normal needs a privilege).
using NtThreadInfoFn = LONG(NTAPI *)(HANDLE, ULONG, PVOID, ULONG);
using NtQueryThreadFn = LONG(NTAPI *)(HANDLE, ULONG, PVOID, ULONG, PULONG);
static const ULONG kThreadIoPriority = 22;
#endif

bool boostThread(quintptr handle)
{
#ifdef Q_OS_WIN
    if (!handle)
        return false;
    const HANDLE h = HANDLE(handle);
    bool ok = SetThreadPriority(h, THREAD_PRIORITY_NORMAL);
    static const auto setInfo = reinterpret_cast<NtThreadInfoFn>(reinterpret_cast<void *>(
        GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtSetInformationThread")));
    ULONG io = 2;
    ok = (setInfo && setInfo(h, kThreadIoPriority, &io, sizeof io) == 0) && ok;
    MEMORY_PRIORITY_INFORMATION mp = {};
    mp.MemoryPriority = MEMORY_PRIORITY_NORMAL;
    ok = SetThreadInformation(h, ThreadMemoryPriority, &mp, sizeof mp) && ok;
    return ok;
#else
    Q_UNUSED(handle)
    return false;
#endif
}

ThreadPriorities threadPriorities(quintptr handle)
{
    ThreadPriorities t;
#ifdef Q_OS_WIN
    const HANDLE h = handle ? HANDLE(handle) : GetCurrentThread();
    const int p = GetThreadPriority(h);
    if (p != THREAD_PRIORITY_ERROR_RETURN)
        t.cpu = p;
    static const auto query = reinterpret_cast<NtQueryThreadFn>(reinterpret_cast<void *>(
        GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationThread")));
    ULONG io = 0, len = 0;
    if (query && query(h, kThreadIoPriority, &io, sizeof io, &len) == 0)
        t.io = int(io);
    MEMORY_PRIORITY_INFORMATION mp = {};
    if (GetThreadInformation(h, ThreadMemoryPriority, &mp, sizeof mp))
        t.memory = int(mp.MemoryPriority);
#else
    Q_UNUSED(handle)
#endif
    return t;
}

bool animationsEnabled()
{
#ifdef Q_OS_WIN
    BOOL on = TRUE;
    if (SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &on, 0))
        return on != FALSE;
#endif
    return true;
}

#ifdef Q_OS_WIN
static HWND s_shutdownBlocker = nullptr;   // hidden window that carries the block reason
#endif

bool blockShutdown(const QString &reason)
{
#ifdef Q_OS_WIN
    if (!s_shutdownBlocker) {
        const HINSTANCE inst = GetModuleHandleW(nullptr);
        const wchar_t *cls = L"LocalStorageShutdownBlock";
        WNDCLASSW wc = {};
        wc.lpfnWndProc = DefWindowProcW;
        wc.hInstance = inst;
        wc.lpszClassName = cls;
        RegisterClassW(&wc);   // fails harmlessly when already registered
        // Top level (not message-only): Windows lists only top-level windows at shutdown.
        s_shutdownBlocker = CreateWindowExW(WS_EX_TOOLWINDOW, cls, L"LocalStorage", WS_POPUP, 0,
                                            0, 0, 0, nullptr, nullptr, inst, nullptr);
        if (!s_shutdownBlocker)
            return false;
    }
    return ShutdownBlockReasonCreate(s_shutdownBlocker, reason.toStdWString().c_str());
#else
    Q_UNUSED(reason)
    return false;
#endif
}

void unblockShutdown()
{
#ifdef Q_OS_WIN
    if (!s_shutdownBlocker)
        return;
    ShutdownBlockReasonDestroy(s_shutdownBlocker);
    DestroyWindow(s_shutdownBlocker);
    s_shutdownBlocker = nullptr;
#endif
}

} // namespace platform
