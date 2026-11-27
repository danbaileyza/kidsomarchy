TEMPLATE = app
CONFIG += c++17 console testcase
CONFIG -= app_bundle
QT += core network testlib
QT -= gui
TARGET = tst_core
include(../../core.pri)
INCLUDEPATH += ../../kidsd
DEFINES += SOURCE_ROOT=\\\"$$clean_path($$PWD/../..)\\\"
HEADERS += ../../kidsd/server.h
SOURCES += tst_core.cpp ../../kidsd/server.cpp
