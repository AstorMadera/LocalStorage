# Single source of the program version: version.txt in the repository root.
# Gives qmake VERSION (Windows file version), and APP_VERSION and APP_BUILD (git commit)
# to the C++ code. Inno Setup reads the same file (installer/LocalStorage.iss).

APP_VERSION = $$cat($$PWD/version.txt)
APP_VERSION = $$first(APP_VERSION)
isEmpty(APP_VERSION): error("version.txt is empty")

APP_BUILD = $$system(git -C \"$$PWD\" rev-parse --short HEAD)
isEmpty(APP_BUILD): APP_BUILD = local
APP_DIRTY = $$system(git -C \"$$PWD\" status --porcelain --untracked-files=no)
!isEmpty(APP_DIRTY): APP_BUILD = $${APP_BUILD}+

VERSION = $$APP_VERSION
DEFINES += APP_VERSION=\\\"$$APP_VERSION\\\" APP_BUILD=\\\"$$APP_BUILD\\\"

win32 {
    QMAKE_TARGET_COMPANY = "Astor"
    QMAKE_TARGET_PRODUCT = "LocalStorage"
    QMAKE_TARGET_DESCRIPTION = "LocalStorage - backup to external drive"
    QMAKE_TARGET_COPYRIGHT = "(c) 2026 Astor, MIT License"
    RC_ICONS = $$PWD/resources/LocalStorage.ico
}
