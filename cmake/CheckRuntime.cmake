# CPack runs this against the staged tree, before writing each archive.
# Limit environment changes to the child process so later generators still
# have access to their own tools (e.g. makensis).
set(root "${CPACK_TEMPORARY_DIRECTORY}")
set(env --unset=QTDIR --unset=QT_PLUGIN_PATH --unset=QT_QPA_PLATFORM_PLUGIN_PATH
    --unset=QML_IMPORT_PATH --unset=QML2_IMPORT_PATH --unset=LD_LIBRARY_PATH
    --unset=QT_MEDIA_BACKEND QT_QUICK_BACKEND=software)
if(CMAKE_HOST_WIN32)
    set(executable "${root}/RiwoDrop.exe")
    set(ocr "${root}/ocr/tesseract.exe")
    list(APPEND env "QT_QPA_FONTDIR=$ENV{SystemRoot}/Fonts" "PATH=$ENV{SystemRoot}/System32")
else()
    set(executable "${root}${CPACK_PACKAGING_INSTALL_PREFIX}/bin/RiwoDrop")
    set(ocr "${root}${CPACK_PACKAGING_INSTALL_PREFIX}/lib/riwodrop/ocr/tesseract")
    if(CPACK_RIWODROP_UBUNTU_2404)
        # Check the bundled libraries as well as the launcher. A newer Riwo
        # build can raise the minimum glibc even if the executable did not.
        find_program(readelf readelf REQUIRED)
        set(app "${root}${CPACK_PACKAGING_INSTALL_PREFIX}/lib/riwodrop")
        file(GLOB_RECURSE libraries LIST_DIRECTORIES false "${app}/*.so" "${app}/*.so.*")
        if(CPACK_RIWODROP_BUNDLE_OCR)
            list(APPEND libraries "${ocr}")
        endif()
        execute_process(COMMAND "${readelf}" --version-info "${app}/RiwoDrop" "${app}/RiwoUpdater" ${libraries}
            OUTPUT_VARIABLE versions COMMAND_ERROR_IS_FATAL ANY)
        string(REGEX MATCHALL "GLIBC(XX)?_[0-9]+([.][0-9]+)+" symbols "${versions}")
        list(REMOVE_DUPLICATES symbols)
        foreach(symbol IN LISTS symbols)
            if(symbol MATCHES "^GLIBC_(.+)$")
                set(limit 2.39)
            elseif(symbol MATCHES "^GLIBCXX_(.+)$")
                set(limit 3.4.33)
            endif()
            if(CMAKE_MATCH_1 VERSION_GREATER limit)
                message(FATAL_ERROR "${symbol} exceeds the Ubuntu 24.04 baseline. Rebuild the application and libraries on the target system.")
            endif()
        endforeach()
    endif()
endif()
if(CPACK_RIWODROP_BUNDLE_OCR)
    message(STATUS "Checking packaged OCR engine and model checksums")
    get_filename_component(dest "${ocr}" DIRECTORY)
    execute_process(COMMAND "${CMAKE_COMMAND}" "-Ddest=${dest}" -Dverify_only=ON
        -P "${CMAKE_CURRENT_LIST_DIR}/OcrData.cmake" COMMAND_ERROR_IS_FATAL ANY)
    execute_process(COMMAND "${CMAKE_COMMAND}" -E env ${env} "${ocr}" --version
        WORKING_DIRECTORY "${dest}" TIMEOUT 10 COMMAND_ERROR_IS_FATAL ANY)
endif()
message(STATUS "Checking packaged runtime: ${executable}")
execute_process(COMMAND "${CMAKE_COMMAND}" -E env ${env} "${executable}" --check-runtime "${CMAKE_CURRENT_LIST_DIR}/../src"
    WORKING_DIRECTORY "${root}" TIMEOUT 30 COMMAND_ERROR_IS_FATAL ANY)
if(CMAKE_HOST_WIN32)
    # A successful default launch alone can hide a missing backup plugin.
    foreach(backend IN ITEMS ffmpeg windows)
        message(STATUS "Checking Qt Multimedia backend: ${backend}")
        execute_process(COMMAND "${CMAKE_COMMAND}" -E env ${env}
            "QT_MEDIA_BACKEND=${backend}" "${executable}" --check-runtime
            WORKING_DIRECTORY "${root}" TIMEOUT 30 COMMAND_ERROR_IS_FATAL ANY)
    endforeach()
endif()
