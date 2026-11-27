TEMPLATE = app
CONFIG += c++17 console
CONFIG -= app_bundle
QT += core network
QT -= gui
TARGET = kidsctl
include(../core.pri)
HEADERS += browser.h
SOURCES += main.cpp browser.cpp
