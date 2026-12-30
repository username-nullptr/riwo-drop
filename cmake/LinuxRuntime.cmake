# Native x86-64 release build. The build SDK and every private library must
# themselves run on glibc 2.27. Never ship a second libc or dynamic loader.
set(CPACK_RIWODROP_UBUNTU_1804 ON)
set(CPACK_DEBIAN_PACKAGE_DEPENDS "ca-certificates")
foreach(program IN ITEMS RiwoDrop RiwoUpdater)
    # Use the private directory for indirect dependencies as well (Riwo -> TLS,
    # Qt -> libstdc++). The OCR helper runs from the ocr/ subdirectory.
    target_link_options(${program} PRIVATE "LINKER:--disable-new-dtags")
endforeach()

function(drop_install_library path soname)
    if(NOT EXISTS "${path}" OR path MATCHES "[.]a$")
        install(CODE "message(FATAL_ERROR \"Missing shared runtime: ${soname} (${path})\")")
        return()
    endif()
    file(REAL_PATH "${path}" real_lib)
    install(FILES "${real_lib}" DESTINATION "${drop_dir}/lib" RENAME "${soname}")
endfunction()

foreach(soname IN ITEMS libstdc++.so.6 libgcc_s.so.1)
    execute_process(COMMAND "${CMAKE_CXX_COMPILER}" "-print-file-name=${soname}"
        OUTPUT_VARIABLE runtime OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
    drop_install_library("${runtime}" "${soname}")
endforeach()
find_library(DROP_NGHTTP2_SO NAMES nghttp2 libnghttp2.so.14 HINTS "${RIWO_NGHTTP2_INCLUDE_DIR}/../lib")
drop_install_library("${DROP_NGHTTP2_SO}" libnghttp2.so.14)
drop_install_library("${OPENSSL_SSL_LIBRARY}" libssl.so.3)
drop_install_library("${OPENSSL_CRYPTO_LIBRARY}" libcrypto.so.3)
# Qt 6.5 looks up unversioned OpenSSL names before scanning system directories.
# Use local relative aliases so it doesn't pick up the system's OpenSSL 1.1.
file(MAKE_DIRECTORY "${PROJECT_BINARY_DIR}/openssl-links")
foreach(alias IN ITEMS libssl.so libcrypto.so)
    file(CREATE_LINK "${alias}.3" "${PROJECT_BINARY_DIR}/openssl-links/${alias}" SYMBOLIC)
    install(FILES "${PROJECT_BINARY_DIR}/openssl-links/${alias}" DESTINATION "${drop_dir}/lib")
endforeach()
# The Qt 6.5.2 FFmpeg plugin imports libbz2.so.1. Debian only provides .so.1.0.
find_library(DROP_BZIP2_SO NAMES bz2 libbz2.so.1.0)
drop_install_library("${DROP_BZIP2_SO}" libbz2.so.1)
set(RIWODROP_RUNTIME_NOTICES "/usr/share/doc" CACHE PATH "Debian package copyright directory")
foreach(package IN ITEMS libgcc-s1 libstdc++6 libbz2-1.0)
    install(FILES "${RIWODROP_RUNTIME_NOTICES}/${package}/copyright"
        DESTINATION "${drop_dir}/licenses" RENAME "${package}.txt")
endforeach()
