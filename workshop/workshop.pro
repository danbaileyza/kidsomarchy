QT += core gui network qml quick quickcontrols2 webenginequick webenginecore texttospeech
CONFIG += c++17 release
TARGET = workshop
TEMPLATE = app
HEADERS += src/backend.h src/preview.h src/projectfiles.h src/readaloud.h src/theme.h
SOURCES += src/main.cpp src/backend.cpp src/preview.cpp src/projectfiles.cpp src/readaloud.cpp src/theme.cpp
RESOURCES += src/resources.qrc
