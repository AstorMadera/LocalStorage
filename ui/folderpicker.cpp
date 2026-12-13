/*
 * LocalStorage - project folders backup to an external drive
 * File:    folderpicker.cpp
 * Author:  Astor
 * Created: 12.12.2026   Version: 1.0   Modified: 12.12.2026
 */
#include "folderpicker.h"

#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QWidget>

#ifdef Q_OS_WIN
#include <windows.h>
#include <shobjidl.h>

static QStringList pickWindows(QWidget *parent, const QString &title, const QString &startDir,
                               bool *ok)
{
    QStringList out;
    *ok = false;
    const HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    IFileOpenDialog *dlg = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                   IID_IFileOpenDialog, reinterpret_cast<void **>(&dlg)))) {
        *ok = true;
        FILEOPENDIALOGOPTIONS opts = 0;
        dlg->GetOptions(&opts);
        dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_ALLOWMULTISELECT | FOS_FORCEFILESYSTEM
                        | FOS_PATHMUSTEXIST);
        dlg->SetTitle(reinterpret_cast<LPCWSTR>(title.utf16()));
        const QString okText = "Додати теки";
        dlg->SetOkButtonLabel(reinterpret_cast<LPCWSTR>(okText.utf16()));
        if (!startDir.isEmpty() && QFileInfo(startDir).isDir()) {
            const QString native = QDir::toNativeSeparators(startDir);
            IShellItem *folder = nullptr;
            if (SUCCEEDED(SHCreateItemFromParsingName(reinterpret_cast<LPCWSTR>(native.utf16()),
                                                      nullptr, IID_IShellItem,
                                                      reinterpret_cast<void **>(&folder)))) {
                dlg->SetFolder(folder);
                folder->Release();
            }
        }
        HWND owner = parent ? reinterpret_cast<HWND>(parent->window()->winId()) : nullptr;
        IShellItemArray *items = nullptr;
        if (SUCCEEDED(dlg->Show(owner)) && SUCCEEDED(dlg->GetResults(&items))) {
            DWORD n = 0;
            items->GetCount(&n);
            for (DWORD i = 0; i < n; ++i) {
                IShellItem *it = nullptr;
                if (FAILED(items->GetItemAt(i, &it)))
                    continue;
                PWSTR path = nullptr;
                if (SUCCEEDED(it->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
                    out << QDir::fromNativeSeparators(QString::fromWCharArray(path));
                    CoTaskMemFree(path);
                }
                it->Release();
            }
            items->Release();
        }
        dlg->Release();
    }
    if (SUCCEEDED(init))
        CoUninitialize();
    return out;
}
#endif

QStringList pickFolders(QWidget *parent, const QString &title, const QString &startDir)
{
#ifdef Q_OS_WIN
    bool ok = false;
    const QStringList picked = pickWindows(parent, title, startDir, &ok);
    if (ok)
        return picked;
#endif
    const QString d = QFileDialog::getExistingDirectory(parent, title, startDir);
    return d.isEmpty() ? QStringList() : QStringList{QDir::fromNativeSeparators(d)};
}
