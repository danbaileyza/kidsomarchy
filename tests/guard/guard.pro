TEMPLATE = app
CONFIG += c++17 console testcase
CONFIG -= app_bundle
QT += core webenginecore testlib
TARGET = tst_guard
INCLUDEPATH += ../../kidstv/src
HEADERS += ../../kidstv/src/guard.h
SOURCES += tst_guard.cpp ../../kidstv/src/guard.cpp
