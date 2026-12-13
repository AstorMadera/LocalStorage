# LocalStorage - project folders backup to an external drive

QT       += core gui widgets network

CONFIG += c++17
TARGET = LocalStorage
include(version.pri)

include(core/core.pri)

INCLUDEPATH += ui
win32: LIBS += -lole32 -lshell32 -luuid
SOURCES += \
    main.cpp \
    mainwindow.cpp \
    ui/theme.cpp \
    ui/setlistmodel.cpp \
    ui/progresspanel.cpp \
    ui/seteditor.cpp \
    ui/previewdialog.cpp \
    ui/historydialog.cpp \
    ui/restoredialog.cpp \
    ui/drivesdialog.cpp \
    ui/settingsdialog.cpp \
    ui/scheduleedit.cpp \
    ui/sourcetree.cpp \
    ui/folderpicker.cpp \
    ui/activity.cpp \
    ui/logwiring.cpp \
    ui/folderactions.cpp \
    ui/syncflow.cpp \
    ui/firstrun.cpp \
    ui/busyindicator.cpp \
    ui/busymap.cpp

HEADERS += \
    mainwindow.h \
    ui/theme.h \
    ui/setlistmodel.h \
    ui/progresspanel.h \
    ui/seteditor.h \
    ui/previewdialog.h \
    ui/historydialog.h \
    ui/restoredialog.h \
    ui/drivesdialog.h \
    ui/settingsdialog.h \
    ui/scheduleedit.h \
    ui/sourcetree.h \
    ui/folderpicker.h \
    ui/activity.h \
    ui/logwiring.h \
    ui/folderactions.h \
    ui/syncflow.h \
    ui/firstrun.h \
    ui/busyindicator.h \
    ui/busymap.h

# Default rules for deployment.
qnx: target.path = /tmp/$${TARGET}/bin
else: unix:!android: target.path = /opt/$${TARGET}/bin
!isEmpty(target.path): INSTALLS += target
