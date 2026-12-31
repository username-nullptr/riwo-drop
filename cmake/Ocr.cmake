add_custom_target(ocr_runtime)
add_dependencies(RiwoDrop ocr_runtime)
if(TARGET window_test)
    add_dependencies(window_test ocr_runtime)
    target_compile_definitions(window_test PRIVATE RIWODROP_BUNDLE_OCR)
    add_test(NAME ocr_bundled COMMAND window_test -platform offscreen --ocr-bundled
        "${PROJECT_SOURCE_DIR}/test")
    set_tests_properties(ocr_bundled PROPERTIES TIMEOUT 60)
    if(windows_fonts)
        set_property(TEST ocr_bundled APPEND PROPERTY ENVIRONMENT "QT_QPA_FONTDIR=${windows_fonts}")
    endif()
endif()

if(RIWODROP_OCR_PADDLE)
    include("${CMAKE_CURRENT_LIST_DIR}/OcrDetection.cmake")
    return()
endif()

# Build the standalone OCR command separately so its compiler options,
# image codecs and install rules never leak into the desktop application.
message(STATUS "RiwoDrop OCR: bundled Tesseract")
include(ExternalProject)
set_property(SOURCE src/capture/ocr.cpp APPEND PROPERTY COMPILE_DEFINITIONS RIWODROP_BUNDLE_OCR)
if(POLICY CMP0177)
    cmake_policy(SET CMP0177 NEW)
endif()
set(RIWODROP_OCR_CACHE "${PROJECT_BINARY_DIR}/ocr-cache" CACHE PATH "Verified OCR source archives and models")
set(ocr_prefix "${PROJECT_BINARY_DIR}/ocr-build")
set(ocr_stage "${ocr_prefix}/stage")
set(ocr_options -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=OFF
    "-DCMAKE_INSTALL_PREFIX=${ocr_stage}" "-DCMAKE_MAKE_PROGRAM=${CMAKE_MAKE_PROGRAM}")
if(MSVC)
    list(APPEND ocr_options -DCMAKE_POLICY_DEFAULT_CMP0091=NEW -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded)
elseif(CPACK_RIWODROP_UBUNTU_1804)
    list(APPEND ocr_options "-DCMAKE_INSTALL_RPATH=$ORIGIN/../lib" "-DCMAKE_EXE_LINKER_FLAGS=-Wl,--disable-new-dtags")
endif()
if(POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
endif()

# Qt supplies raw PGM pixels on stdin. No optional codecs or network stack
# are needed by the OCR process.
ExternalProject_Add(ocr_leptonica
    PREFIX "${ocr_prefix}/lept"
    URL https://codeload.github.com/DanBloomberg/leptonica/tar.gz/refs/tags/1.87.0
    DOWNLOAD_NAME leptonica-1.87.0.tar.gz DOWNLOAD_DIR "${RIWODROP_OCR_CACHE}"
    URL_HASH SHA256=fa2b40c5caea96d1bb93a97486262aed8731b69ce25a84a6bf5d25323e33f631
    TLS_VERIFY ON
    CMAKE_ARGS ${ocr_options} -DSW_BUILD=OFF -DBUILD_PROG=OFF
        -DENABLE_ZLIB=OFF -DENABLE_PNG=OFF -DENABLE_JPEG=OFF -DENABLE_GIF=OFF
        -DENABLE_TIFF=OFF -DENABLE_WEBP=OFF -DENABLE_OPENJPEG=OFF
    BUILD_COMMAND "${CMAKE_COMMAND}" --build <BINARY_DIR> --config Release --parallel 6
    INSTALL_COMMAND "${CMAKE_COMMAND}" --install <BINARY_DIR> --config Release)
ExternalProject_Add(ocr_tesseract
    PREFIX "${ocr_prefix}/tess"
    DEPENDS ocr_leptonica
    URL https://codeload.github.com/tesseract-ocr/tesseract/tar.gz/refs/tags/5.5.6
    DOWNLOAD_NAME tesseract-5.5.6.tar.gz DOWNLOAD_DIR "${RIWODROP_OCR_CACHE}"
    URL_HASH SHA256=0344a7f4dee60cb59aa3898537db71e704657e7ed5d1ab3d4abf21f15c8a6cdd
    TLS_VERIFY ON
    CMAKE_ARGS ${ocr_options} "-DCMAKE_PREFIX_PATH=${ocr_stage}"
        -DCMAKE_CXX_FLAGS_INIT=-DTESSERACT_DISABLE_DEBUG_FONTS
        -DWIN32_MT_BUILD=ON -DBUILD_TRAINING_TOOLS=OFF -DDISABLED_LEGACY_ENGINE=ON
        -DGRAPHICS_DISABLED=ON -DENABLE_NATIVE=OFF -DDISABLE_TIFF=ON
        -DDISABLE_ARCHIVE=ON -DDISABLE_CURL=ON -DINSTALL_CONFIGS=OFF
    BUILD_COMMAND "${CMAKE_COMMAND}" --build <BINARY_DIR> --config Release --parallel 6
    INSTALL_COMMAND "${CMAKE_COMMAND}" --install <BINARY_DIR> --config Release)

set(ocr_bin "${ocr_stage}/bin/tesseract${CMAKE_EXECUTABLE_SUFFIX}")
add_custom_target(ocr_tesseract_runtime
    COMMAND "${CMAKE_COMMAND}" "-Dcache=${RIWODROP_OCR_CACHE}"
        "-Ddest=$<TARGET_FILE_DIR:RiwoDrop>/ocr" -P "${CMAKE_CURRENT_LIST_DIR}/OcrData.cmake"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${ocr_bin}" "$<TARGET_FILE_DIR:RiwoDrop>/ocr"
    DEPENDS ocr_tesseract VERBATIM)
add_dependencies(ocr_runtime ocr_tesseract_runtime)
install(PROGRAMS "${ocr_bin}" DESTINATION "${drop_dir}/ocr")
install(DIRECTORY "$<TARGET_FILE_DIR:RiwoDrop>/ocr/tessdata" DESTINATION "${drop_dir}/ocr")
install(FILES "${ocr_prefix}/lept/src/ocr_leptonica/leptonica-license.txt" DESTINATION "${drop_dir}/licenses")
install(FILES "${CMAKE_CURRENT_LIST_DIR}/OCR-notices.txt" DESTINATION "${drop_dir}/licenses")
set(CPACK_RIWODROP_BUNDLE_OCR ON)

option(RIWODROP_OCR_DETECTION "Prototype PP-OCRv5 text detection before Tesseract (Windows x64)" OFF)
if(RIWODROP_OCR_DETECTION)
    include("${CMAKE_CURRENT_LIST_DIR}/OcrDetection.cmake")
endif()
