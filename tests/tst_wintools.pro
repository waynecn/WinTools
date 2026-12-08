QT += core testlib

CONFIG += console c++14
CONFIG -= app_bundle
TEMPLATE = app
TARGET = tst_wintools

DEFINES += NOMINMAX

INCLUDEPATH += ../src

SOURCES += \
    tst_wintools.cpp \
    ../src/domain/item.cpp \
    ../src/domain/config.cpp \
    ../src/domain/config_store.cpp \
    ../src/domain/path_resolver.cpp \
    ../src/domain/command_builder.cpp \
    ../src/domain/browser_catalog.cpp \
    ../src/domain/launch_planner.cpp \
    ../src/domain/launch_runner.cpp \
    ../src/domain/logger.cpp
