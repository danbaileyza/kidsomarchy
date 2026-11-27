QT += core gui qml quick quickcontrols2 webenginequick webenginecore
CONFIG += c++17 release
TARGET = kidstv
TEMPLATE = app
HEADERS += src/backend.h src/guard.h src/theme.h
SOURCES += src/main.cpp src/backend.cpp src/guard.cpp src/theme.cpp
RESOURCES += src/resources.qrc
