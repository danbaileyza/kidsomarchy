QT += core gui network qml quick quickcontrols2
CONFIG += c++17 release
TARGET = kidshome
TEMPLATE = app
include(../core.pri)
INCLUDEPATH += ../kidstv/src
HEADERS += src/home.h ../kidstv/src/theme.h
SOURCES += src/main.cpp src/home.cpp ../kidstv/src/theme.cpp
RESOURCES += src/resources.qrc
