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
    if(CPACK_RIWODROP_UBUNTU_1804)
        set(app "${root}${CPACK_PACKAGING_INSTALL_PREFIX}/lib/riwodrop")
        include("${CMAKE_CURRENT_LIST_DIR}/CheckLinuxAbi.cmake")
    endif()
endif()
if(CPACK_RIWODROP_ORT_FILE)
    message(STATUS "Checking packaged CPU ONNX Runtime and PP-OCR model checksums")
    get_filename_component(dest "${ocr}" DIRECTORY)
    file(SHA256 "${dest}/${CPACK_RIWODROP_ORT_FILE}" actual)
    if(NOT actual STREQUAL CPACK_RIWODROP_ORT_HASH)
        message(FATAL_ERROR "Unexpected OCR runtime checksum")
    endif()
    set(verify_ocr_models ON)
    include("${CMAKE_CURRENT_LIST_DIR}/OcrModels.cmake")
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
