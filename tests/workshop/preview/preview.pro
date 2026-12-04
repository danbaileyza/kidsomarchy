TEMPLATE = app
CONFIG += c++17 console testcase
CONFIG -= app_bundle
QT += core gui network quick testlib webenginecore webenginequick texttospeech
TARGET = tst_preview
INCLUDEPATH += ../../../workshop/src
DEFINES += SOURCE_DIR=\\\"$$PWD\\\"
HEADERS += ../../../workshop/src/readaloud.h ../../../workshop/src/backend.h ../../../workshop/src/preview.h ../../../workshop/src/projectfiles.h
SOURCES += tst_preview.cpp ../../../workshop/src/readaloud.cpp ../../../workshop/src/backend.cpp ../../../workshop/src/preview.cpp ../../../workshop/src/projectfiles.cpp
