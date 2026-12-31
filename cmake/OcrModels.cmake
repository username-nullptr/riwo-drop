# Same pinned manifest for downloads and the staged-package audit.
function(ocr_model kind language original int8)
    set(name "${language}_PP-OCRv5_${kind}_mobile.onnx")
    set(mode fp32)
    set(digest "${original}")
    if(CPACK_RIWODROP_OCR_WEIGHTS STREQUAL "int8" OR
       (CPACK_RIWODROP_OCR_WEIGHTS STREQUAL "compact" AND kind STREQUAL "rec"))
        set(mode packed)
        set(digest "${int8}")
        if(CPACK_RIWODROP_OCR_WEIGHTS STREQUAL "compact" AND language STREQUAL "ch")
            set(mode mixed)
            set(digest "972cce5dc4783aadd34d4c328b3cb8d0767ee54382aa3040456814404d41589f")
        endif()
    endif()
    if(verify_ocr_models)
        file(SHA256 "${dest}/${name}" actual)
        if(NOT actual STREQUAL digest)
            message(FATAL_ERROR "Unexpected PP-OCR checksum for ${name}")
        endif()
    else()
        set(source "${RIWODROP_DETECT_CACHE}/${name}")
        set(path "${source}")
        if(NOT mode STREQUAL "fp32")
            set(path "${RIWODROP_DETECT_CACHE}/${mode}/${name}")
        endif()
        # A release builder can use just the verified final models, without
        # the original recognition weights or a Python installation.
        set(actual "")
        if(EXISTS "${path}")
            file(SHA256 "${path}" actual)
        endif()
        if(NOT actual STREQUAL digest)
            file(DOWNLOAD "https://www.modelscope.cn/models/RapidAI/RapidOCR/resolve/v3.10.0/onnx/PP-OCRv5/${kind}/${name}"
                "${source}" TLS_VERIFY ON TIMEOUT 180 EXPECTED_HASH SHA256=${original})
            if(NOT mode STREQUAL "fp32")
                find_package(Python3 3.9 REQUIRED COMPONENTS Interpreter)
                execute_process(COMMAND "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/tools/quantize-ocr.py"
                    "${mode}" "${source}" "${path}" RESULT_VARIABLE conversion_result)
                if(NOT conversion_result EQUAL 0)
                    message(FATAL_ERROR "Cannot convert ${name}. Install the build dependencies with \"${Python3_EXECUTABLE}\" -m pip install -r tools/ocr-requirements.txt")
                endif()
                file(SHA256 "${path}" actual)
                if(NOT actual STREQUAL digest)
                    message(FATAL_ERROR "Unexpected converted weights for ${name}. Check the pinned Python dependencies.")
                endif()
            endif()
        endif()
        set(detect_files ${detect_files} "${path}" PARENT_SCOPE)
    endif()
endfunction()

ocr_model(det ch
    4d97c44a20d30a81aad087d6a396b08f786c4635742afc391f6621f5c6ae78ae
    98e19a309ca1bfffb7cad2db7a7ba2589ccf781b45b6a5e11798bd714f0a3a80)
if(CPACK_RIWODROP_PADDLE)
    ocr_model(rec ch
        5825fc7ebf84ae7a412be049820b4d86d77620f204a041697b0494669b1742c5
        091653108c17da02acef76429fc5363b962dcc12763b805ff6008f0ba873073d)
    ocr_model(rec latin
        b20bd37c168a570f583afbc8cd7925603890efbcdc000a59e22c269d160b5f5a
        42e8c5d32a17dcd682f984470aa084aef2a1b858775a285afbd965b97e23499f)
    ocr_model(rec korean
        cd6e2ea50f6943ca7271eb8c56a877a5a90720b7047fe9c41a2e541a25773c9b
        f516576f534aa8fa0e33c1bbf9d462bc386973f3d41c71b5b95f23a810b0fc75)
    ocr_model(rec eslav
        08705d6721849b1347d26187f15a5e362c431963a2a62bfff4feac578c489aab
        3af1a9ee673883467e7cdca1b8bd8b16ddb3c93df0337bdaf938954626ae1ca6)
endif()
