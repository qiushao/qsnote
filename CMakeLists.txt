cmake_minimum_required(VERSION 3.18)
project(qsnote VERSION 1.0.0 LANGUAGES C CXX)

if (APPLE)
    enable_language(OBJCXX)
endif ()

set(APP_VERSION "" CACHE STRING "Application version (empty to detect from Git)")
if (NOT APP_VERSION)
    find_package(Git QUIET)
    if (GIT_FOUND)
        execute_process(
            COMMAND "${GIT_EXECUTABLE}" describe --tags --abbrev=0
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
            OUTPUT_VARIABLE APP_VERSION
            OUTPUT_STRIP_TRAILING_WHITESPACE
            ERROR_QUIET
            RESULT_VARIABLE GIT_VERSION_RESULT
        )
        if (GIT_VERSION_RESULT EQUAL 0)
            string(REGEX REPLACE "^[vV]" "" APP_VERSION "${APP_VERSION}")
        else ()
            set(APP_VERSION "")
        endif ()
    endif ()
    if (NOT APP_VERSION)
        set(APP_VERSION "${PROJECT_VERSION}")
    endif ()
endif ()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_AUTOUIC ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(QSNOTE_UNCOMPRESSED_RESOURCES "Store Qt resources uncompressed for smaller release archives" OFF)
if (QSNOTE_UNCOMPRESSED_RESOURCES)
    list(APPEND CMAKE_AUTORCC_OPTIONS "--no-compress")
endif ()

if (MSVC)
    add_compile_options(/utf-8 $<$<CONFIG:Release>:/Gy> $<$<CONFIG:Release>:/Gw>)
    add_link_options($<$<CONFIG:Release>:/OPT:REF> $<$<CONFIG:Release>:/OPT:ICF>)
elseif (APPLE)
    add_link_options($<$<CONFIG:Release>:-Wl,-dead_strip>)
endif ()

if (DEFINED ENV{Qt6_DIR})
    list(PREPEND CMAKE_PREFIX_PATH "$ENV{Qt6_DIR}")
endif ()

find_package(Qt6 REQUIRED COMPONENTS Core Core5Compat Gui Widgets Svg Network Xml Concurrent QuickWidgets Pdf)
if (NOT TARGET Qt6::GuiPrivate)
    find_package(Qt6GuiPrivate REQUIRED)
endif ()

option(QSNOTE_CLANG_TIDY_ENABLE "Run clang-tidy" ON)
if (QSNOTE_CLANG_TIDY_ENABLE AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
    find_program(CLANG_TIDY_EXECUTABLE NAMES clang-tidy REQUIRED)
    set(CMAKE_CXX_CLANG_TIDY "${CLANG_TIDY_EXECUTABLE}")
endif ()

include(GNUInstallDirs)
add_subdirectory(third_party)
add_subdirectory(src)

if (CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(CPACK_GENERATOR "DEB")
    set(CPACK_PACKAGE_NAME "qsnote")
    set(CPACK_PACKAGE_VERSION "${APP_VERSION}")
    set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "QSNote Qt desktop application")
    set(CPACK_DEBIAN_PACKAGE_MAINTAINER "qiushao")
    set(CPACK_DEBIAN_PACKAGE_SECTION "utils")
    set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
    set(CPACK_DEBIAN_PACKAGE_DEPENDS "plantuml, graphviz, default-jre-headless, qml6-module-qtquick-pdf, qml6-module-qtqml-workerscript, qml6-module-qtquick-layouts")
    set(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)
    set(CPACK_RPM_FILE_NAME RPM-DEFAULT)
    set(CPACK_RPM_PACKAGE_RELEASE_DIST ON)
    set(CPACK_RPM_PACKAGE_GROUP "Applications/Productivity")
    set(CPACK_RPM_PACKAGE_DESCRIPTION "QSNote is a local-first Markdown notebook with offline diagram and math rendering.")
    set(CPACK_RPM_PACKAGE_LICENSE "LicenseRef-Unknown")
    set(CPACK_RPM_PACKAGE_VENDOR "qiushao")
    set(CPACK_RPM_PACKAGE_URL "https://github.com/qiushao/qsnote")
    set(CPACK_RPM_PACKAGE_REQUIRES "plantuml, graphviz, java-headless, qt6-qtpdf, qt6-qtdeclarative, hicolor-icon-theme")
    set(CPACK_RPM_EXCLUDE_FROM_AUTO_FILELIST_ADDITION
            /usr/share/applications /usr/share/licenses /usr/share/icons
            /usr/share/icons/hicolor /usr/share/icons/hicolor/128x128 /usr/share/icons/hicolor/128x128/apps)
    set(CPACK_PACKAGING_INSTALL_PREFIX "/usr")
    include(CPack)
endif ()
