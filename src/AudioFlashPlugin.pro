#---------------------------------------------------------#
# Audio Flash Plugin — OpenRGB plugin qmake project        #
#---------------------------------------------------------#

QT += core gui widgets

TEMPLATE = lib
TARGET   = AudioFlashPlugin
CONFIG  += plugin c++17 release silent

DESTDIR     = release
OBJECTS_DIR = _intermediate/.obj
MOC_DIR     = _intermediate/.moc
RCC_DIR     = _intermediate/.qrc
UI_DIR      = _intermediate/.ui

#---------------------------------------------------------#
# OpenRGB plugin SDK headers (vendored copy in ../sdk)     #
#---------------------------------------------------------#
INCLUDEPATH += \
    ../sdk \
    ../sdk/RGBController \
    ../sdk/dependencies/json

HEADERS += \
    AudioFlashPlugin.h \
    AudioFlashTab.h \
    AudioCapture.h \
    LightingScene.h \
    LightingEditor.h

SOURCES += \
    AudioFlashPlugin.cpp \
    AudioFlashTab.cpp \
    AudioCapture.cpp \
    LightingScene.cpp \
    LightingEditor.cpp

#---------------------------------------------------------#
# Windows configuration                                    #
#---------------------------------------------------------#
win32 {
    DEFINES += WIN32 _CRT_SECURE_NO_WARNINGS WIN32_LEAN_AND_MEAN NOMINMAX
    LIBS += -lole32 -luser32 -lgdi32 -lws2_32 -lmmdevapi
}
