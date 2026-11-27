TEMPLATE = app
CONFIG += c++17 console
CONFIG -= app_bundle
QT += core network
QT -= gui
TARGET = kidsctl
include(../core.pri)
SOURCES += main.cpp
