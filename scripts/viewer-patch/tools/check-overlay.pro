QT += gui qml network svg
TEMPLATE = app
TARGET = ViewerOverlayCheck
CONFIG += console c++17
CONFIG -= app_bundle debug_and_release
DEFINES += MOONLIGHT_HDR_OVERLAY
appdir = $$PWD/../../../app
INCLUDEPATH += $$appdir
SOURCES += $$PWD/check-overlay.cpp \
           $$appdir/streaming/video/overlaystatsbar.cpp \
           $$appdir/viewer/winstatssurface.cpp
HEADERS += $$appdir/streaming/video/overlayrasterwindow.h \
           $$appdir/streaming/video/overlaystatsbar.h
RESOURCES += $$PWD/check-overlay.qrc
LIBS += -ld3d11 -ldxgi -ldcomp -luser32
