if(POLICY CMP0177)
    cmake_policy(SET CMP0177 NEW)
endif()

# Keep the deployed set explicit. Qt 6.5.2 prefers FFmpeg when available.
set(qt_modules Core Gui Network OpenGL Svg Pdf Widgets Multimedia MultimediaQuick
    Qml QmlModels QmlWorkerScript Quick QuickControls2 QuickControls2Impl QuickTemplates2
    QuickLayouts QuickDialogs2 QuickDialogs2QuickImpl QuickDialogs2Utils QuickShapes QuickEffects)
set(qt_plugins platforms/qoffscreen imageformats/qgif imageformats/qico imageformats/qjpeg
    imageformats/qsvg imageformats/qtiff imageformats/qpdf
    iconengines/qsvgicon)
set(RIWODROP_WEBP_PLUGIN "" CACHE FILEPATH "Replacement qwebp built with a patched libwebp (see cmake/webp)")
set(qt_plugin_dir "plugins")
set(qt_lib "${QT6_INSTALL_PREFIX}/${QT6_INSTALL_LIBS}")
set(qt_qml "${QT6_INSTALL_PREFIX}/${QT6_INSTALL_QML}")
set(qt_translations "${QT6_INSTALL_PREFIX}/${QT6_INSTALL_TRANSLATIONS}")

if(WIN32)
    set(qt_plugin_dir ".")
    list(APPEND qt_plugins platforms/qwindows multimedia/ffmpegmediaplugin
        networkinformation/qnetworklistmanager)
    if(TARGET windowsmediaplugin)
        install(TARGETS windowsmediaplugin LIBRARY DESTINATION multimedia)
        install(FILES cmake/windowsmedia/CMakeLists.txt DESTINATION licenses/windowsmedia)
    else()
        list(APPEND qt_plugins multimedia/windowsmediaplugin)
    endif()
    # The 6.5.2 kit links FFmpeg into the plugin. Other kits may ship DLLs.
    foreach(codec IN ITEMS avcodec avformat avutil swresample swscale avfilter avdevice)
        file(GLOB runtime "${QT6_INSTALL_PREFIX}/${QT6_INSTALL_BINS}/${codec}-[0-9]*.dll")
        if(runtime)
            install(FILES ${runtime} DESTINATION .)
        endif()
    endforeach()
    foreach(module IN LISTS qt_modules)
        install(FILES "${QT6_INSTALL_PREFIX}/${QT6_INSTALL_BINS}/Qt6${module}.dll" DESTINATION .)
    endforeach()
else()
    list(APPEND qt_modules DBus XcbQpa)
    list(APPEND qt_plugins platforms/qxcb xcbglintegrations/qxcb-egl-integration
        xcbglintegrations/qxcb-glx-integration networkinformation/qnetworkmanager
        platforminputcontexts/composeplatforminputcontextplugin platforminputcontexts/ibusplatforminputcontextplugin
        multimedia/ffmpegmediaplugin)
    if(EXISTS "${qt_lib}/libQt6WaylandClient.so.6")
        list(APPEND qt_modules WaylandClient WaylandEglClientHwIntegration)
        list(APPEND qt_plugins platforms/qwayland-generic platforms/qwayland-egl
            wayland-graphics-integration-client/qt-plugin-wayland-egl
            wayland-shell-integration/xdg-shell wayland-decoration-client/bradient)
    endif()
    # Install each real file under its SONAME. Never leave symlinks into the SDK.
    file(GLOB qt_shared "${qt_lib}/libicudata.so.[0-9][0-9]" "${qt_lib}/libicui18n.so.[0-9][0-9]"
        "${qt_lib}/libicuuc.so.[0-9][0-9]")
    foreach(module IN LISTS qt_modules)
        list(APPEND qt_shared "${qt_lib}/libQt6${module}.so.6")
    endforeach()
    foreach(lib IN LISTS qt_shared)
        get_filename_component(soname "${lib}" NAME)
        file(REAL_PATH "${lib}" real_lib)
        install(FILES "${real_lib}" DESTINATION "${drop_dir}/lib" RENAME "${soname}")
    endforeach()
endif()

if(RIWODROP_WEBP_PLUGIN)
    install(FILES "${RIWODROP_WEBP_PLUGIN}" DESTINATION "${drop_dir}/${qt_plugin_dir}/imageformats"
        RENAME "${CMAKE_SHARED_MODULE_PREFIX}qwebp${CMAKE_SHARED_MODULE_SUFFIX}")
else()
    if(Qt6_VERSION VERSION_LESS 6.5.3)
        message(WARNING "Check the SDK qwebp for CVE-2023-4863 before deployment. See RIWODROP_WEBP_PLUGIN.")
    endif()
    list(APPEND qt_plugins imageformats/qwebp)
endif()
foreach(plugin IN LISTS qt_plugins)
    get_filename_component(group "${plugin}" DIRECTORY)
    get_filename_component(name "${plugin}" NAME)
    set(file "${CMAKE_SHARED_MODULE_PREFIX}${name}${CMAKE_SHARED_MODULE_SUFFIX}")
    install(FILES "${QT6_INSTALL_PREFIX}/${QT6_INSTALL_PLUGINS}/${group}/${file}"
        DESTINATION "${drop_dir}/${qt_plugin_dir}/${group}")
endforeach()

# Install the root modules without pulling in sibling controls, tools or debug DLLs.
foreach(module IN ITEMS QtQml QtQuick QtQuick/Controls)
    file(GLOB files "${qt_qml}/${module}/qmldir" "${qt_qml}/${module}/*.qmltypes"
        "${qt_qml}/${module}/*plugin${CMAKE_SHARED_MODULE_SUFFIX}")
    install(FILES ${files} DESTINATION "${drop_dir}/qml/${module}")
endforeach()
foreach(module IN ITEMS QtMultimedia QtQml/Base QtQml/Models QtQml/WorkerScript
        QtQuick/Controls/Basic QtQuick/Controls/impl QtQuick/Layouts QtQuick/Dialogs
        QtQuick/Effects QtQuick/Shapes QtQuick/Templates QtQuick/Window)
    install(DIRECTORY "${qt_qml}/${module}/" DESTINATION "${drop_dir}/qml/${module}"
        FILES_MATCHING PATTERN "qmldir" PATTERN "*.qml" PATTERN "*.qmltypes"
        PATTERN "*.js" PATTERN "*plugin${CMAKE_SHARED_MODULE_SUFFIX}")
endforeach()

# qt_<locale>.qm in the SDK is normally only a reference to other catalogs.
foreach(lang IN ITEMS zh_CN zh_TW ru ko ja de es fr it pt_BR tr)
    set(catalogs "")
    foreach(module IN ITEMS qtbase qtdeclarative qtmultimedia)
        if(EXISTS "${qt_translations}/${module}_${lang}.qm")
            list(APPEND catalogs "${qt_translations}/${module}_${lang}.qm")
        endif()
    endforeach()
    set(qm "${PROJECT_BINARY_DIR}/translations/qt_${lang}.qm")
    add_custom_command(OUTPUT "${qm}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${PROJECT_BINARY_DIR}/translations"
        COMMAND Qt6::lconvert -o "${qm}" ${catalogs}
        DEPENDS ${catalogs} VERBATIM)
    list(APPEND drop_catalogs "${qm}")
endforeach()
add_custom_target(drop_catalogs DEPENDS ${drop_catalogs})
add_dependencies(RiwoDrop drop_catalogs)
install(FILES ${drop_catalogs} DESTINATION "${drop_dir}/translations")
file(WRITE "${PROJECT_BINARY_DIR}/packaging/qt.conf" "[Paths]\nPrefix=.\nPlugins=${qt_plugin_dir}\n")
install(FILES "${PROJECT_BINARY_DIR}/packaging/qt.conf" DESTINATION "${drop_dir}")
