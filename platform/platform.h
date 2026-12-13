/*
 * LocalStorage - project folders backup to an external drive
 * File:    platform.h
 * Author:  Astor
 * Created: 04.12.2026   Version: 1.2   Modified: 13.12.2026
 */
#pragma once

#include <QString>
#include <QVector>

#include <functional>

// Volume data read through the Windows API.
struct VolumeInfo {
    QString label;
    QString fsType;
    qint64 bytesFree = 0;
    qint64 bytesTotal = 0;
    bool readOnly = false;
};

// In the namespace: <windows.h> has a global enumerator SystemLoad (winnt.h), so write
// platform::SystemLoad where windows.h may be included.
namespace platform {
// How busy the computer is now, for polite background work (platform::systemLoad()).
// -1 = unknown (not Windows, the call failed, or not measured yet).
struct SystemLoad {
    int userIdleSecs = -1;        // since the last keyboard/mouse input in this session
    int cpuPercent = -1;          // whole system, all cores, 0..100
    int ownCpuPercent = -1;       // this process alone over the same interval, 0..100
    bool onBattery = false;       // no AC power
    bool fullScreenBusy = false;  // presentation mode, full-screen D3D game/video, "busy"
    // Share of time the physical disk was busy, 0..100; only systemLoadFor(root) fills it.
    // This program's own I/O is included (Windows keeps no busy time per process).
    int diskBusyPercent = -1;
};

// When a polite background task may run (platform::mayRunWhenIdle()).
struct IdlePolicy {
    int minIdleSecs = 60;         // the user has not touched keyboard/mouse this long
    int maxCpuPercent = 40;       // CPU used by other programs (this process not counted)
    bool allowOnBattery = false;
    int maxDiskBusyPercent = 50;  // when diskBusyPercent is known
};

// Why a "when idle" task may not run now (platform::blockers()); flags, 0 = may run.
enum Blocker {
    BlockBattery = 0x01,      // on battery and that is not allowed
    BlockFullScreen = 0x02,   // full-screen program / presentation / "busy"
    BlockUser = 0x04,         // keyboard or mouse used less than minIdleSecs ago
    BlockCpu = 0x08,          // other programs use more CPU than maxCpuPercent
    BlockDisk = 0x10          // the disk is busier than maxDiskBusyPercent
};
using Blockers = int;

// CPU, I/O and memory priority of a thread (platform::threadPriorities()), for diagnostics.
// cpu: GetThreadPriority (0 normal, -4 in background mode); io: 0 very low, 1 low, 2 normal;
// memory: 1..5 (5 normal). -100 / -1 when unknown.
struct ThreadPriorities {
    int cpu = -100;
    int io = -1;
    int memory = -1;
};

// One entry of a folder listing (platform::listDir()).
struct DirEntry {
    QString name;          // as the file system gives it
    bool isDir = false;
    bool isLink = false;   // symbolic link or junction (reparse tag SYMLINK / MOUNT_POINT)
    bool hidden = false;
    bool system = false;
    qint64 size = 0;       // files
    qint64 mtimeMs = 0;    // last write time, UTC, ms since the epoch (as QDateTime::toMSecsSinceEpoch)
};
}

// Windows-specific helpers.
namespace platform {
bool volumeInfo(const QString &root, VolumeInfo *v);
bool isRemovable(const QString &root);
bool isLocalDrive(const QString &root);
void setHidden(const QString &path);
// False when the folder's contents cannot be listed (no access, I/O error). Needed because
// QDir::isReadable() is true for such folders on Windows and they list as empty.
bool canListDir(const QString &dir);
// The same for the folder exactly as named, through "\\?\" as listDir() opens it (a name
// ending in a dot or a space is that folder, not another one): false when it is gone or its
// listing cannot be opened now.
bool canOpenDir(const QString &dir);
// Lists `dir` in one pass ("." and ".." left out), unsorted. Long paths (over 260) work.
// false: the folder cannot be listed (error says why); an empty folder is true with no entries.
// `poll`, if given, is called every 256 entries; returning false stops the listing (false, *stopped = true).
// The folder stays open (in use) while poll runs: poll must only check a stop, never wait.
// Everything comes from the folder's own listing (FindFirstFileExW), no query per entry.
// NTFS keeps a folder's entry of a hard link up to date only when the file is used through
// that name: written through another name, the listing shows the old size and time.
bool listDir(const QString &dir, QVector<DirEntry> *out, QString *error = nullptr,
             const std::function<bool()> &poll = {}, bool *stopped = nullptr);
// Windows error codes (fileSizeTime's *error) that say a file or folder is not there.
constexpr quint32 kErrorFileNotFound = 2;
constexpr quint32 kErrorPathNotFound = 3;
inline bool notFound(quint32 error)
{
    return error == kErrorFileNotFound || error == kErrorPathNotFound;
}
// Size and last write time (as DirEntry::mtimeMs) of path from the file's own record
// (GetFileAttributesExW), not from its folder's listing: right also for a hard link written
// through another name. Long paths work. false: not found or not readable (nothing set but
// *error: the Windows error code; notFound() tells "not there" from "could not be asked").
// *isDir: path is a folder (its size is then 0).
bool fileSizeTime(const QString &path, qint64 *size, qint64 *mtimeMs, bool *isDir = nullptr,
                  quint32 *error = nullptr);
// Tests only. fileSizeTimeHook: asked first by fileSizeTime(); nonzero makes the call fail
// with that Windows error code. listDirHook: asked first by listDir(); nonzero makes the
// listing fail with that code. listPollHook: called by listDir() right before (true) and
// right after (false) each call of its poll, while the folder is open.
inline std::function<quint32(const QString &)> fileSizeTimeHook;
inline std::function<quint32(const QString &)> listDirHook;
inline std::function<void(bool)> listPollHook;
// path for a Windows call of its own: native separators and, from 240 characters on,
// "\\?\" ("\\?\UNC\" for a network path) so MAX_PATH does not apply. Elsewhere: path.
QString longPath(const QString &path);
// Where an existing file or folder really is ('/', cleaned): junctions, symbolic links and
// mount points followed (GetFinalPathNameByHandle), unlike QFileInfo::canonicalFilePath(),
// which does not follow junctions. A volume without a letter keeps "//?/Volume{...}/".
// Empty when it does not exist or cannot be opened.
QString finalPath(const QString &path);
// True when Windows takes a and b for one file name: case ignored through the system's
// uppercase table (CompareStringOrdinal), as NTFS does. Not QString case folding, which
// differs for some letters (KELVIN SIGN and "k" are two files on NTFS). Elsewhere: a == b.
bool sameFileName(const QString &a, const QString &b);
// Serial number of the volume at root ("E:/"); 0 when unknown or not a drive letter.
quint32 volumeSerial(const QString &root);
// The file startElevated() runs: a program given with a path as it is; a bare name
// ("cmd.exe") only from the Windows system folder, never the current folder or PATH.
// Empty when the system folder is unknown.
QString systemProgram(const QString &program);
// Long paths allowed (longPath()).
bool replaceFile(const QString &tmp, const QString &dst, QString *error);
bool ejectVolume(const QString &root, QString *error);
// Opens Explorer with path selected. When path does not exist, opens the nearest folder
// above it that does; returns false then (and when nothing could be opened).
bool showInExplorer(const QString &path);
// Starts program with administrator rights (Windows asks the user first) in a window of its
// own. Returns a handle for processRunning(), or 0 and *error (also when the user said no).
// A bare program name is looked up by systemProgram().
quintptr startElevated(const QString &program, const QString &arguments, QString *error);
// Whether the process is still running. Once it has ended the handle is closed.
bool processRunning(quintptr handle);

// Windows background processing mode for the CALLING thread only: lowers its CPU, disk I/O
// and memory priority together (SetThreadPriority with THREAD_MODE_BACKGROUND_BEGIN/_END).
// Not counted: on twice = on, off twice = off, one off always leaves the mode; "already
// on/off" is success. Turn it off before the thread goes back to a pool or does
// user-visible work. The thread's normal priority level is restored by off. Returns
// success; on other platforms does nothing and returns false.
bool setThreadBackground(bool on);
// Current load. cpuPercent/ownCpuPercent are measured between consecutive calls from any
// thread of the process: the first call returns -1, and so does any call less than 250 ms
// after the last measurement (it then repeats the last values). Thread-safe; a few cheap
// system calls, meant to be called about once a second.
SystemLoad systemLoad();
// Pure decision for a "when idle" task: false on battery (unless allowed), in full-screen
// / presentation / busy state, when the user was active less than minIdleSecs ago, or when
// other programs use more than maxCpuPercent (cpuPercent - ownCpuPercent, so the task does
// not stop itself). Unknown (-1) idle time or CPU counts as allowed.
bool mayRunWhenIdle(const SystemLoad &load, const IdlePolicy &policy = {});
// Which of the conditions above block the task now (pure; mayRunWhenIdle() == !blockers()).
// Unknown (-1) values block nothing. BlockDisk only when load.diskBusyPercent is known.
Blockers blockers(const SystemLoad &load, const IdlePolicy &policy = {});
// systemLoad() plus diskBusyPercent of the physical disk that holds diskRoot ("E:/", or any
// path on it). The disk figure is measured between consecutive calls for the same disk from
// any thread: -1 on the first call, repeated within 250 ms of the last measurement, -1 when
// unknown (no drive letter, network drive, the call failed). Cost: one
// IOCTL_DISK_PERFORMANCE (about 5-25 us) plus, on the first call for a disk, finding it.
// Safe to call once a second per disk; no elevation needed.
SystemLoad systemLoadFor(const QString &diskRoot);
// Only the disk figure of systemLoadFor(diskRoot).
int diskBusyPercent(const QString &diskRoot);

// Handle of the CALLING thread usable from other threads (boostThread, threadPriorities);
// 0 when unavailable. Close it with closeThread().
quintptr openCurrentThread();
void closeThread(quintptr handle);
// Any thread: gives the thread normal CPU, I/O and memory priority NOW, also while it is in
// background mode (which only the thread itself can leave: THREAD_MODE_BACKGROUND_END on
// another thread fails). The thread stays flagged as background: its own
// setThreadBackground(false) later still succeeds and ends the mode for good. Returns success.
bool boostThread(quintptr handle);
// 0 = the calling thread.
ThreadPriorities threadPriorities(quintptr handle = 0);
// Whether Windows shows animations (Settings > Accessibility > "Show animations",
// SPI_GETCLIENTAREAANIMATION); true when unknown or on other platforms.
bool animationsEnabled();

// Windows shutdown/log-off while the program still finishes writing: Windows lists it with
// `reason` instead of "this app is preventing shutdown" (ShutdownBlockReasonCreate). The
// reason is set on a hidden top-level window of its own, created on the CALLING thread, so it
// outlives the main window; it stays until unblockShutdown() or the end of the process.
// Call both from the GUI thread. A second block only changes the reason. Returns success;
// on other platforms does nothing and returns false.
bool blockShutdown(const QString &reason);
void unblockShutdown();
}
