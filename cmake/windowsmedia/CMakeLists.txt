# Also shipped with the plugin so it can be rebuilt without the application.
cmake_minimum_required(VERSION 3.23)
project(RiwoWindowsMedia LANGUAGES CXX)
find_package(Qt6 6.5.2 EXACT REQUIRED COMPONENTS Multimedia)
set(RIWODROP_QTMULTIMEDIA_SOURCE "" CACHE PATH "Qt Multimedia 6.5.2 source directory")
file(STRINGS "${RIWODROP_QTMULTIMEDIA_SOURCE}/.cmake.conf" version
    REGEX "^set\\(QT_REPO_MODULE_VERSION \"6[.]5[.]2\"\\)")
if(NOT version)
    message(FATAL_ERROR "The Windows media plugin requires matching Qt Multimedia 6.5.2 sources")
endif()
message(STATUS "Building Windows media plugin with paused seek fix from ${RIWODROP_QTMULTIMEDIA_SOURCE}")
file(REAL_PATH "${RIWODROP_QTMULTIMEDIA_SOURCE}/src/plugins/multimedia/windows" src)
set(presenter "${src}/evr/evrcustompresenter.cpp")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${presenter}")

# A requeued early sample must yield to the scheduler's message loop. A
# sub-millisecond delay rounds down to zero and, while paused, never changes.
# Clamp after rate scaling so Flush and Terminate can always be dispatched.
file(READ "${presenter}" code)
set(scale "nextSleep = (LONG)(nextSleep / qFabs(m_playbackRate));")
string(REPLACE "${scale}" "${scale}\n            nextSleep = qMax<LONG>(1, nextSleep);" patched "${code}")
if(patched STREQUAL code)
    message(FATAL_ERROR "Unexpected Qt EVR scheduler source in ${presenter}")
endif()
file(CONFIGURE OUTPUT evrcustompresenter.cpp CONTENT "${patched}" @ONLY)

file(GLOB sources "${src}/*.cpp" "${src}/*/*.cpp" "${src}/*_p.h" "${src}/*/*_p.h")
list(REMOVE_ITEM sources "${presenter}")
add_library(windowsmediaplugin MODULE ${sources} "${CMAKE_CURRENT_BINARY_DIR}/evrcustompresenter.cpp")
set_target_properties(windowsmediaplugin PROPERTIES AUTOMOC ON DEBUG_POSTFIX d
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/qtmedia/$<CONFIG>/multimedia")
target_compile_definitions(windowsmediaplugin PRIVATE QT_PLUGIN)
target_include_directories(windowsmediaplugin PRIVATE "${src}" "${src}/common" "${src}/decoder"
    "${src}/evr" "${src}/player" "${src}/mediacapture")
target_link_libraries(windowsmediaplugin PRIVATE Qt6::MultimediaPrivate Qt6::CorePrivate Qt6::GuiPrivate
    uuid d3d9 dxva2 evr gdi32 ksuser mf mfcore mfplat mfreadwrite mfuuid ole32 oleaut32
    propsys shlwapi strmiids amstrmid user32 winmm wmcodecdspuuid dmoguids msdmo)
