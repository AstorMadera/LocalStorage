# Core library sources, shared by the app and tests/tests.pro
INCLUDEPATH += $$PWD $$PWD/../platform

SOURCES += \
    $$PWD/backupset.cpp \
    $$PWD/config.cpp \
    $$PWD/format.cpp \
    $$PWD/drivewatcher.cpp \
    $$PWD/scanner.cpp \
    $$PWD/manifest.cpp \
    $$PWD/planner.cpp \
    $$PWD/safetyguard.cpp \
    $$PWD/copier.cpp \
    $$PWD/engine.cpp \
    $$PWD/history.cpp \
    $$PWD/controller.cpp \
    $$PWD/controller_queue.cpp \
    $$PWD/controller_results.cpp \
    $$PWD/controller_checks.cpp \
    $$PWD/controller_moves.cpp \
    $$PWD/controller_verify.cpp \
    $$PWD/controller_drives.cpp \
    $$PWD/controller_pause.cpp \
    $$PWD/folderguard.cpp \
    $$PWD/verifier.cpp \
    $$PWD/logger.cpp \
    $$PWD/throttle.cpp \
    $$PWD/checkcache.cpp \
    $$PWD/restorer.cpp \
    $$PWD/../platform/platform.cpp

HEADERS += \
    $$PWD/types.h \
    $$PWD/appversion.h \
    $$PWD/backupset.h \
    $$PWD/config.h \
    $$PWD/format.h \
    $$PWD/drivewatcher.h \
    $$PWD/scanner.h \
    $$PWD/manifest.h \
    $$PWD/planner.h \
    $$PWD/safetyguard.h \
    $$PWD/copier.h \
    $$PWD/engine.h \
    $$PWD/history.h \
    $$PWD/controller.h \
    $$PWD/folderguard.h \
    $$PWD/verifier.h \
    $$PWD/logger.h \
    $$PWD/throttle.h \
    $$PWD/checkcache.h \
    $$PWD/restorer.h \
    $$PWD/../platform/platform.h
