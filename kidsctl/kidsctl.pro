TEMPLATE = app
CONFIG += c++17 console
CONFIG -= app_bundle
QT += core network
QT -= gui
TARGET = kidsctl
include(../core.pri)
HEADERS += browser.h programs.h setup.h
SOURCES += main.cpp browser.cpp programs.cpp setup.cpp
LIBS += -lacl
