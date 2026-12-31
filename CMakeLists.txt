cmake_minimum_required(VERSION 3.23)
project(RiwoDrop VERSION 0.2.0 LANGUAGES CXX)

set(RIWODROP_GITEE_REPO "jin-xiaoqiang/riwo-drop" CACHE STRING "Primary Gitee release repository (owner/repo)")
set(RIWODROP_GITHUB_REPO "username-nullptr/riwo-drop" CACHE STRING "Trusted GitHub release mirror (owner/repo), empty disables fallback")
foreach(repo IN ITEMS RIWODROP_GITEE_REPO RIWODROP_GITHUB_REPO)
    if(NOT "${${repo}}" STREQUAL "" AND NOT "${${repo}}" MATCHES "^[a-zA-Z0-9_-][a-zA-Z0-9_.-]*/[a-zA-Z0-9_-][a-zA-Z0-9_.-]*$")
        message(FATAL_ERROR "${repo} must be owner/repo or empty")
    endif()
endforeach()
set(RIWODROP_UPDATE_KEY "" CACHE STRING "Optional pinned Ed25519 update public key (64 hex characters)")
string(LENGTH "${RIWODROP_UPDATE_KEY}" key_length)
if(NOT key_length EQUAL 0 AND (NOT key_length EQUAL 64 OR NOT RIWODROP_UPDATE_KEY MATCHES "^[0-9a-fA-F]+$"))
    message(FATAL_ERROR "RIWODROP_UPDATE_KEY must be the 32-byte Ed25519 public key in hex")
endif()

find_package(Qt6 6.5 REQUIRED COMPONENTS Quick QuickControls2 Network Widgets LinguistTools Multimedia)

set(RIWO_SOURCE "" CACHE PATH "Optional Riwo source tree for joint development (empty uses the installed package)")
if(RIWO_SOURCE)
    if(NOT EXISTS "${RIWO_SOURCE}/CMakeLists.txt" OR NOT EXISTS "${RIWO_SOURCE}/riwo.h")
        message(FATAL_ERROR "RIWO_SOURCE must point to a Riwo source tree: ${RIWO_SOURCE}")
    endif()
    message(STATUS "RiwoDrop: building Riwo from ${RIWO_SOURCE}")
    set(BUILD_TESTING OFF CACHE BOOL "Riwo tests")
    set(RIWO_BUILD_STATIC OFF CACHE BOOL "Build static Riwo libraries" FORCE)
    set(RIWO_OPENSSL_SUPPORT ON CACHE BOOL "TLS for Riwo Drop" FORCE)
    set(RIWO_HTTP2_SUPPORT ON CACHE STRING "HTTP/2 for Riwo Drop" FORCE)
    set(RIWO_BUILD_HTTP ON CACHE BOOL "")
    set(RIWO_BUILD_WEBSOCKET ON CACHE BOOL "")
    set(RIWO_BUILD_MSGBUS OFF CACHE BOOL "")
    set(RIWO_BUILD_TOOLKIT OFF CACHE BOOL "")
    add_subdirectory("${RIWO_SOURCE}" riwo EXCLUDE_FROM_ALL)
else()
    find_package(Riwo CONFIG REQUIRED COMPONENTS core system crypto http websocket)
    get_target_property(riwo_type Riwo::core TYPE)
    if(NOT riwo_type STREQUAL "SHARED_LIBRARY")
        message(FATAL_ERROR "RiwoDrop requires a shared Riwo installation (RIWO_BUILD_STATIC=OFF).")
    endif()
    message(STATUS "RiwoDrop: using installed Riwo ${Riwo_VERSION} from ${Riwo_DIR}")
endif()

find_package(OpenSSL 3.2 REQUIRED) # RFC 9180 HPKE for encrypted LAN discovery
add_library(drop STATIC
    src/share/relay.cpp src/share/readertracker.cpp
    src/files/filescan.cpp src/files/filemetadata.cpp
    src/network/tls.cpp src/network/network.cpp src/network/qr.cpp
    src/web/receiverpage.cpp vendor/qrcodegen.cpp)
target_compile_features(drop PUBLIC cxx_std_20)
target_include_directories(drop PUBLIC src PRIVATE vendor)
target_compile_definitions(drop PUBLIC QT_NO_KEYWORDS RIWO_OPENSSL_SUPPORT=1)
target_link_libraries(drop PUBLIC Riwo::websocket Riwo::system Riwo::crypto Qt6::Core Qt6::Gui OpenSSL::SSL OpenSSL::Crypto)
if(MSVC)
    target_compile_options(drop PUBLIC /utf-8 /permissive- /bigobj)
    target_compile_definitions(drop PUBLIC _WIN32_WINNT=0x0A00 NOMINMAX)
endif()
qt_add_resources(drop "receiver" PREFIX "/" BASE "src" FILES
    src/web/receive.html src/web/browser-share.js src/web/structured-preview.js
    src/web/browser-formats.js src/web/browser-preview.js src/web/browser-download.js
    src/web/browser-selection.js src/web/browser-upload.js)
qt_add_resources(drop "browser_formats" PREFIX "/" FILES vendor/pdf.min.mjs vendor/pdf.worker.min.mjs vendor/tiff.min.mjs)
qt_add_resources(drop "browser_hash" PREFIX "/" FILES vendor/sha256.umd.min.js licenses/hash-wasm.txt)
qt_add_resources(drop "browser_markdown" PREFIX "/" FILES vendor/marked.umd.js licenses/marked.txt)
add_library(drop_ui STATIC
    src/app/controller.cpp src/app/instance.cpp src/updates/updates.cpp
    src/network/interfaces.cpp src/network/nearby.cpp src/network/nearbycatalog.cpp src/network/httpclient.cpp
    src/network/pinnedconnector.cpp src/network/platformnetwork.cpp
    src/downloads/downloads.cpp src/downloads/downloadrecord.cpp src/downloads/downloadhistory.cpp
    src/downloads/downloadscheduler.cpp src/downloads/transferengine.cpp
    src/preview/preview.cpp src/preview/previewrender.cpp src/preview/videoplayback.cpp
    src/ui/art.cpp src/ui/scenery.cpp
    src/capture/screenshot.cpp src/capture/captureoverlay.cpp)
# Only the standalone desktop build stages the bundled OCR runtime.
set(drop_ppocr_supported OFF)
if(PROJECT_IS_TOP_LEVEL AND (WIN32 OR CMAKE_SYSTEM_NAME STREQUAL "Linux"))
    option(RIWODROP_BUNDLE_OCR "Include offline OCR and its language models" ON)
    if(CMAKE_SIZEOF_VOID_P EQUAL 8 AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|amd64|AMD64)$"
            AND NOT CMAKE_GENERATOR_PLATFORM MATCHES "^(ARM|arm)"
            AND NOT CMAKE_CXX_COMPILER_ARCHITECTURE_ID MATCHES "^(ARM|arm)")
        set(drop_ppocr_supported ON)
    endif()
endif()
include(CMakeDependentOption)
cmake_dependent_option(RIWODROP_OCR_PADDLE "Use multilingual PP-OCRv5 on CPU" ON
    "drop_ppocr_supported;RIWODROP_BUNDLE_OCR;NOT RIWODROP_OCR_DETECTION" OFF)
if(RIWODROP_OCR_PADDLE)
    target_sources(drop_ui PRIVATE src/capture/ocrpaddle.cpp)
else()
    target_sources(drop_ui PRIVATE src/capture/ocr.cpp)
endif()
set(drop_qml
    src/qml/Main.qml src/qml/Startup.qml
    src/qml/controls/AppButton.qml src/qml/controls/AppComboBox.qml src/qml/controls/AppSwitch.qml
    src/qml/controls/Card.qml src/qml/controls/DesktopList.qml src/qml/controls/DesktopScrollView.qml
    src/qml/controls/Glyph.qml src/qml/controls/HoverFill.qml src/qml/controls/ListOption.qml
    src/qml/controls/ListPopup.qml src/qml/controls/MenuEnter.qml src/qml/controls/MenuExit.qml
    src/qml/controls/MenuSurface.qml src/qml/controls/OverlayScrollBar.qml src/qml/controls/ReaderButton.qml
    src/qml/controls/ScrollInput.qml src/qml/controls/Sheet.qml src/qml/controls/Theme.qml
    src/qml/controls/UiText.qml
    src/qml/window/Hero.qml src/qml/window/TopBar.qml src/qml/window/WindowControls.qml
    src/qml/window/WindowFrame.qml
    src/qml/sharing/FilePane.qml src/qml/sharing/SharePanel.qml src/qml/sharing/ReaderDetails.qml
    src/qml/settings/SettingsPage.qml src/qml/settings/AboutSheet.qml src/qml/settings/UpdateSheet.qml
    src/qml/preview/PreviewSheet.qml src/qml/preview/PreviewTable.qml src/qml/preview/PreviewImage.qml
    src/qml/preview/VideoPreview.qml
    src/qml/capture/Capture.qml src/qml/capture/PictureSaveDialog.qml src/qml/capture/PinnedPicture.qml)
set(RIWODROP_PRERELEASE "" CACHE STRING "Optional preview suffix without the leading dash, e.g. beta.1")
set(drop_version "${PROJECT_VERSION}")
if(NOT RIWODROP_PRERELEASE STREQUAL "")
    if(NOT RIWODROP_PRERELEASE MATCHES "^[A-Za-z0-9-]+([.][A-Za-z0-9-]+)*$")
        message(FATAL_ERROR "Invalid RIWODROP_PRERELEASE")
    endif()
    string(APPEND drop_version "-${RIWODROP_PRERELEASE}")
endif()
target_compile_definitions(drop_ui PRIVATE DROP_VERSION="${drop_version}")
set_source_files_properties(src/updates/updates.cpp PROPERTIES COMPILE_DEFINITIONS
    "DROP_GITEE=\"${RIWODROP_GITEE_REPO}\";DROP_GITHUB=\"${RIWODROP_GITHUB_REPO}\";DROP_UPDATE_KEY=\"${RIWODROP_UPDATE_KEY}\";DROP_PROCESSOR=\"${CMAKE_SYSTEM_PROCESSOR}\"")
qt_add_resources(drop_ui "notices" PREFIX "/licenses" BASE "licenses" FILES
    licenses/Riwo.txt licenses/Asio.txt licenses/Nayuki.txt
    licenses/OpenSSL.txt licenses/nghttp2.txt
    licenses/LGPL-3.0-only.txt licenses/GPL-3.0-only.txt licenses/Qt-ThirdParty.txt)
if(WIN32 OR CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(drop_ffmpeg_notices licenses/linux/FFmpeg.txt licenses/linux/FFmpeg-ThirdParty.txt
        licenses/linux/LGPL-2.1-only.txt)
    qt_add_resources(drop_ui "ffmpeg_notices" PREFIX "/licenses" BASE "licenses/linux" FILES ${drop_ffmpeg_notices})
endif()
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set_source_files_properties(cmake/Qt-Linux.txt PROPERTIES QT_RESOURCE_ALIAS "Qt.txt")
    qt_add_resources(drop_ui "linux_notices" PREFIX "/licenses" BASE "licenses/linux" FILES
        cmake/Qt-Linux.txt licenses/linux/QtWayland.txt licenses/linux/ICU.txt)
elseif(WIN32)
    qt_add_resources(drop_ui "windows_notices" PREFIX "/licenses" BASE "licenses" FILES licenses/Qt.txt)
endif()
qt_add_resources(drop_ui "desktop" PREFIX "/" BASE "src" FILES ${drop_qml} src/qml/controls/qmldir)
set_target_properties(drop_ui PROPERTIES AUTOMOC ON)
qt_add_translations(drop_ui
    TS_FILES
        translations/drop_zh_TW.ts translations/drop_en.ts translations/drop_ru.ts
        translations/drop_ko.ts translations/drop_ja.ts
        translations/drop_de.ts translations/drop_es.ts translations/drop_fr.ts
        translations/drop_it.ts translations/drop_pt_BR.ts translations/drop_tr.ts
    INCLUDE_DIRECTORIES src
    SOURCES src/downloads/downloads.h src/downloads/downloads.cpp
        src/app/controller.h src/app/controller.cpp src/network/nearbycatalog.cpp
        src/share/relay.cpp src/files/filescan.cpp src/preview/preview.cpp
        src/main.cpp src/app/instance.cpp src/app/traymenu.cpp src/capture/screenshot.cpp src/capture/captureoverlay.cpp
        ${drop_qml}
    LUPDATE_OPTIONS -source-language zh_CN -locations none -no-obsolete
    RESOURCE_PREFIX "/i18n"
)
target_link_libraries(drop_ui PUBLIC drop Qt6::Quick Qt6::QuickControls2 Qt6::Network Qt6::Multimedia)
qt_add_executable(RiwoDrop WIN32 src/main.cpp src/app/traymenu.cpp)
target_link_libraries(RiwoDrop PRIVATE drop_ui Qt6::Widgets Qt6::Multimedia)
if(WIN32 OR CMAKE_SYSTEM_NAME STREQUAL "Linux")
    qt_add_executable(RiwoUpdater WIN32 src/updates/updater.cpp src/updates/updatefiles.cpp)
    target_link_libraries(RiwoUpdater PRIVATE Qt6::Core)
    target_compile_features(RiwoUpdater PRIVATE cxx_std_20)
    target_compile_definitions(RiwoUpdater PRIVATE DROP_VERSION="${drop_version}")
    add_dependencies(RiwoDrop RiwoUpdater)
endif()
if(WIN32)
    target_link_libraries(RiwoUpdater PRIVATE shell32 ole32 iphlpapi)
    target_link_libraries(drop_ui PRIVATE comctl32 dwmapi iphlpapi ole32 crypt32 windowsapp)
    # Qt 6.5.2's EVR scheduler can spin on a paused presentation clock.
    if(MSVC AND Qt6_VERSION VERSION_EQUAL "6.5.2")
        set(media_source "${QT6_INSTALL_PREFIX}/../Src/qtmultimedia")
        if(NOT EXISTS "${media_source}/.cmake.conf")
            set(media_source "")
        endif()
        set(RIWODROP_QTMULTIMEDIA_SOURCE "${media_source}" CACHE PATH "Qt 6.5.2 sources for the Windows EVR fix")
        if(RIWODROP_QTMULTIMEDIA_SOURCE)
            add_subdirectory(cmake/windowsmedia)
            add_dependencies(RiwoDrop windowsmediaplugin)
        else()
            message(WARNING "Using the SDK Windows media plugin without the paused seek fix. Set RIWODROP_QTMULTIMEDIA_SOURCE to the Qt 6.5.2 qtmultimedia tree.")
        endif()
    endif()
    # All executables link drop and share one runtime directory. Refresh DLLs
    # even when a DLL changes without changing its import library.
    add_custom_target(riwo_runtime
        COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_FILE_DIR:RiwoDrop>"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            "$<TARGET_FILE:Riwo::core>" "$<TARGET_FILE:Riwo::system>"
            "$<TARGET_FILE:Riwo::crypto>" "$<TARGET_FILE:Riwo::http>"
            "$<TARGET_FILE:Riwo::websocket>" "$<TARGET_FILE_DIR:RiwoDrop>"
        VERBATIM)
    add_dependencies(drop riwo_runtime)
    # FindOpenSSL exposes import libraries, but the portable build needs the DLLs too.
    find_file(DROP_SSL_DLL libssl-3-x64.dll HINTS "${OPENSSL_INCLUDE_DIR}/../bin")
    find_file(DROP_CRYPTO_DLL libcrypto-3-x64.dll HINTS "${OPENSSL_INCLUDE_DIR}/../bin")
    find_file(DROP_NGHTTP2_DLL nghttp2.dll HINTS "${RIWO_NGHTTP2_INCLUDE_DIR}/../bin" "${OPENSSL_INCLUDE_DIR}/../bin")
    if(DROP_NGHTTP2_DLL)
        add_custom_command(TARGET riwo_runtime POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${DROP_NGHTTP2_DLL}"
                "$<TARGET_FILE_DIR:RiwoDrop>" VERBATIM)
    endif()
    if(DROP_SSL_DLL AND DROP_CRYPTO_DLL)
        add_custom_command(TARGET riwo_runtime POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${DROP_SSL_DLL}" "${DROP_CRYPTO_DLL}"
                "$<TARGET_FILE_DIR:RiwoDrop>" VERBATIM)
    endif()

    enable_language(RC)
    target_include_directories(RiwoDrop PRIVATE src/app) # Resource compiler icon lookup
    set(drop_rc "${CMAKE_CURRENT_BINARY_DIR}/riwo-drop.rc")
    configure_file(src/app/riwo-drop.rc "${drop_rc}" @ONLY)
    target_sources(RiwoDrop PRIVATE "${drop_rc}")
    set_source_files_properties("${drop_rc}" PROPERTIES
        OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/app/riwo-drop.ico")
endif()

option(RIWODROP_TESTS "Build the transfer and UI tests" ON)
if(RIWODROP_TESTS)
    enable_testing()
    add_executable(relay_test test/relay_test.cpp)
    target_link_libraries(relay_test PRIVATE drop)
    add_test(NAME relay COMMAND relay_test)
    find_program(NODE_EXECUTABLE NAMES node nodejs)
    if(NODE_EXECUTABLE)
        execute_process(COMMAND "${NODE_EXECUTABLE}" -p "process.versions.node"
                        OUTPUT_VARIABLE node_version OUTPUT_STRIP_TRAILING_WHITESPACE)
        if(node_version VERSION_GREATER_EQUAL 18.1)
            add_test(NAME mobile_receive COMMAND "${NODE_EXECUTABLE}" --test
                     "${CMAKE_CURRENT_SOURCE_DIR}/test/receive_test.mjs")
        endif()
    endif()
    find_package(Qt6 6.5 REQUIRED COMPONENTS Test WebSockets)
    add_executable(instance_test test/instance_test.cpp)
    target_link_libraries(instance_test PRIVATE drop_ui Qt6::Test)
    add_test(NAME instance COMMAND instance_test)
    set_tests_properties(instance PROPERTIES TIMEOUT 45 ENVIRONMENT "QT_QUICK_BACKEND=software")
    add_executable(window_test test/window_test.cpp
        test/window/shell.cpp test/window/lists.cpp test/window/appearance.cpp
        test/window/sharing.cpp test/window/preferences.cpp test/window/downloads.cpp
        test/window/capture.cpp test/window/preview.cpp test/window/formats.cpp
        test/window/video.cpp test/window/transfers.cpp)
    target_precompile_headers(window_test PRIVATE test/window/desktop.h)
    target_link_libraries(window_test PRIVATE drop_ui Qt6::Test Qt6::WebSockets Qt6::Widgets Qt6::Multimedia)
    add_test(NAME desktop COMMAND window_test -platform offscreen)
    add_test(NAME window_motion COMMAND window_test -platform offscreen --motion)
    add_test(NAME screenshot COMMAND window_test -platform offscreen --screenshot)
    add_test(NAME ocr COMMAND window_test -platform offscreen --ocr)
    set_tests_properties(ocr PROPERTIES TIMEOUT 45 SKIP_RETURN_CODE 77)
    add_test(NAME preview_modes COMMAND window_test -platform offscreen --preview-modes)
    set_tests_properties(window_motion screenshot preview_modes PROPERTIES TIMEOUT 30 ENVIRONMENT "QT_QUICK_BACKEND=software")
    add_test(NAME download_ui COMMAND window_test -platform offscreen --downloads)
    add_test(NAME preview COMMAND window_test -platform offscreen --preview)
    add_test(NAME preview_formats COMMAND window_test -platform offscreen --formats)
    set_tests_properties(preview_formats PROPERTIES TIMEOUT 45 ENVIRONMENT "QT_QUICK_BACKEND=software")
    add_test(NAME video COMMAND window_test -platform offscreen --video "${CMAKE_CURRENT_SOURCE_DIR}/test/colors.mp4")
    set_tests_properties(video PROPERTIES TIMEOUT 45 ENVIRONMENT "QT_QUICK_BACKEND=software")
    if(WIN32)
        add_test(NAME hotkey_windows COMMAND window_test -platform windows --hotkey)
        set_tests_properties(hotkey_windows PROPERTIES TIMEOUT 10)
        set_property(TEST video APPEND PROPERTY ENVIRONMENT "QT_MEDIA_BACKEND=ffmpeg")
        add_test(NAME video_windows COMMAND window_test -platform offscreen --video "${CMAKE_CURRENT_SOURCE_DIR}/test/colors.mp4")
        set_tests_properties(video_windows PROPERTIES TIMEOUT 45
            ENVIRONMENT "QT_QUICK_BACKEND=software;QT_MEDIA_BACKEND=windows;RIWODROP_TEST_TEXTURES=0")
        if(TARGET windowsmediaplugin)
            add_dependencies(window_test windowsmediaplugin)
            add_executable(windows_seek_test test/windows_seek_test.cpp)
            target_link_libraries(windows_seek_test PRIVATE Qt6::Multimedia Qt6::Test)
            add_dependencies(windows_seek_test windowsmediaplugin)
            add_test(NAME windows_seek COMMAND windows_seek_test -platform offscreen
                "${CMAKE_CURRENT_SOURCE_DIR}/test/colors.mp4")
            set_tests_properties(windows_seek PROPERTIES TIMEOUT 20 ENVIRONMENT "QT_MEDIA_BACKEND=windows")
            set_property(TEST video_windows windows_seek APPEND PROPERTY ENVIRONMENT_MODIFICATION
                "QT_PLUGIN_PATH=path_list_prepend:$<TARGET_FILE_DIR:windowsmediaplugin>/..")
        endif()
    endif()
    add_test(NAME menu COMMAND window_test -platform offscreen --menu)
    add_executable(tray_test test/tray_test.cpp src/app/traymenu.cpp)
    target_link_libraries(tray_test PRIVATE drop_ui Qt6::Widgets Qt6::Test)
    add_test(NAME tray COMMAND tray_test -platform offscreen)
    add_test(NAME about COMMAND window_test -platform offscreen --about)
    add_test(NAME themes COMMAND window_test -platform offscreen --themes)
    add_test(NAME languages COMMAND window_test -platform offscreen --languages)
    add_test(NAME mobile_themes COMMAND window_test -platform offscreen --mobile-themes)
    add_test(NAME selection COMMAND window_test -platform offscreen --selection)
    add_test(NAME scrolling COMMAND window_test -platform offscreen --scrolling)
    add_test(NAME list_motion COMMAND window_test -platform offscreen --rows)
    add_test(NAME preferences COMMAND window_test -platform offscreen --preferences)
    set_tests_properties(desktop download_ui preview menu about themes languages mobile_themes selection scrolling list_motion preferences PROPERTIES ENVIRONMENT "QT_QUICK_BACKEND=software")
    # Qt's offscreen plugin otherwise measures translated labels as square placeholders.
    if(WIN32 AND IS_DIRECTORY "$ENV{WINDIR}/Fonts")
        file(TO_CMAKE_PATH "$ENV{WINDIR}/Fonts" windows_fonts)
        set_property(TEST instance desktop window_motion screenshot ocr about preview preview_modes preview_formats
            preferences selection themes languages download_ui video video_windows menu tray mobile_themes
            scrolling list_motion APPEND PROPERTY ENVIRONMENT "QT_QPA_FONTDIR=${windows_fonts}")
    endif()
    add_executable(nearby_test test/nearby_test.cpp)
    target_link_libraries(nearby_test PRIVATE drop_ui Qt6::Test Qt6::WebSockets)
    add_test(NAME nearby COMMAND nearby_test)
    add_executable(proxy_test test/proxy_test.cpp)
    target_link_libraries(proxy_test PRIVATE drop_ui Qt6::Test)
    add_test(NAME proxy COMMAND proxy_test)
    set_tests_properties(proxy PROPERTIES TIMEOUT 45)
    add_executable(catalog_test test/catalog_test.cpp)
    target_link_libraries(catalog_test PRIVATE drop_ui Qt6::Test)
    add_test(NAME catalog COMMAND catalog_test)
    add_executable(download_test test/download_test.cpp)
    target_link_libraries(download_test PRIVATE drop_ui Qt6::Test Qt6::WebSockets)
    add_test(NAME download COMMAND download_test)
    add_test(NAME download_history COMMAND download_test --numbered-copies)
    set_tests_properties(download_history PROPERTIES TIMEOUT 20)
    add_executable(update_test test/update_test.cpp src/updates/updatefiles.cpp)
    set_target_properties(update_test PROPERTIES AUTOMOC ON)
    target_link_libraries(update_test PRIVATE drop_ui Qt6::Test)
    target_compile_definitions(update_test PRIVATE DROP_VERSION="${drop_version}")
    if(TARGET RiwoUpdater)
        add_dependencies(update_test RiwoUpdater)
    endif()
    add_test(NAME updates COMMAND update_test)
    set_tests_properties(updates PROPERTIES TIMEOUT 45)
    set_tests_properties(relay desktop download_ui preview menu tray nearby catalog download about themes languages mobile_themes selection scrolling list_motion preferences PROPERTIES TIMEOUT 45)
endif()

if(PROJECT_IS_TOP_LEVEL)
    include(cmake/Packaging.cmake)
endif()
