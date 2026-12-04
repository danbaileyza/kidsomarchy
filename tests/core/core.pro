TEMPLATE = app
CONFIG += c++17 console testcase
CONFIG -= app_bundle
QT += core network testlib
QT -= gui
TARGET = tst_core
include(../../core.pri)
INCLUDEPATH += ../../kidsd ../../kidsctl
DEFINES += SOURCE_ROOT=\\\"$$clean_path($$PWD/../..)\\\"
HEADERS += ../../kidsd/server.h ../../kidsctl/programs.h ../../kidsctl/setup.h
SOURCES += tst_core.cpp ../../kidsd/server.cpp ../../kidsctl/programs.cpp ../../kidsctl/setup.cpp
LIBS += -lacl
