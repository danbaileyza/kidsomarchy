# Shared logic for the daemon, kidsctl and the tests. No UI, no main().
TEMPLATE = lib
CONFIG += staticlib c++17
QT += core network
QT -= gui
TARGET = kidscore

HEADERS += screentime.h browserpolicy.h anthropic.h identity.h ledger.h models.h settings.h workshop.h
SOURCES += screentime.cpp browserpolicy.cpp anthropic.cpp identity.cpp ledger.cpp models.cpp settings.cpp workshop.cpp
RESOURCES += core.qrc
