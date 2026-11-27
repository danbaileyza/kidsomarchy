TEMPLATE = app
CONFIG += c++17 console
CONFIG -= app_bundle
QT += core network
QT -= gui
TARGET = kidsd
include(../core.pri)
HEADERS += server.h
SOURCES += main.cpp server.cpp
