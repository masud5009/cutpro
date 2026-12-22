include_guard(GLOBAL)

# Official MIT-licensed Microsoft.ML.OnnxRuntime.DirectML (1.24.4) + Microsoft.AI.DirectML (1.15.4)
# Windows x64 prebuilt binaries & headers.
# Avoids vcpkg's 60+ minute protobuf/abseil/onnxruntime source build (which also lacks DirectML).

set(CUTPRO_ORT_DML_VERSION "1.24.4")
set(CUTPRO_ORT_DML_SHA256  "57E9F11B73437BEF7A309496135D4C1F96B1A8E9DDBA60013FA27BFC1D788681")
set(CUTPRO_ORT_DML_URL     "https://api.nuget.org/v3-flatcontainer/microsoft.ml.onnxruntime.directml/${CUTPRO_ORT_DML_VERSION}/microsoft.ml.onnxruntime.directml.${CUTPRO_ORT_DML_VERSION}.nupkg")

set(CUTPRO_DIRECTML_VERSION "1.15.4")
set(CUTPRO_DIRECTML_SHA256  "4E7CB7DDCE8CF837A7A75DC029209B520CA0101470FCDF275C1F49736A3615B9")
set(CUTPRO_DIRECTML_URL     "https://api.nuget.org/v3-flatcontainer/microsoft.ai.directml/${CUTPRO_DIRECTML_VERSION}/microsoft.ai.directml.${CUTPRO_DIRECTML_VERSION}.nupkg")

if(WIN32)
    set(_cutpro_dev_cache_dir "D:/dev/cache/onnxruntime-dml")
    if(EXISTS "${_cutpro_dev_cache_dir}/ort-${CUTPRO_ORT_DML_VERSION}/build/native/include/onnxruntime_cxx_api.h" AND
       EXISTS "${_cutpro_dev_cache_dir}/dml-${CUTPRO_DIRECTML_VERSION}/include/DirectML.h")
        set(CUTPRO_ORT_ROOT "${_cutpro_dev_cache_dir}/ort-${CUTPRO_ORT_DML_VERSION}")
        set(CUTPRO_DML_ROOT "${_cutpro_dev_cache_dir}/dml-${CUTPRO_DIRECTML_VERSION}")
    else()
        set(_cutpro_ort_deps_dir "${CMAKE_BINARY_DIR}/_deps/onnxruntime-dml")
        file(MAKE_DIRECTORY "${_cutpro_ort_deps_dir}")

        set(_ort_archive "${_cutpro_ort_deps_dir}/ort-${CUTPRO_ORT_DML_VERSION}.zip")
        set(CUTPRO_ORT_ROOT "${_cutpro_ort_deps_dir}/ort-${CUTPRO_ORT_DML_VERSION}")
        if(NOT EXISTS "${CUTPRO_ORT_ROOT}/build/native/include/onnxruntime_cxx_api.h")
            message(STATUS "Downloading Microsoft.ML.OnnxRuntime.DirectML ${CUTPRO_ORT_DML_VERSION} (MIT)...")
            file(DOWNLOAD "${CUTPRO_ORT_DML_URL}" "${_ort_archive}"
                EXPECTED_HASH "SHA256=${CUTPRO_ORT_DML_SHA256}"
                TLS_VERIFY ON
            )
            file(ARCHIVE_EXTRACT INPUT "${_ort_archive}" DESTINATION "${CUTPRO_ORT_ROOT}")
        endif()

        set(_dml_archive "${_cutpro_ort_deps_dir}/dml-${CUTPRO_DIRECTML_VERSION}.zip")
        set(CUTPRO_DML_ROOT "${_cutpro_ort_deps_dir}/dml-${CUTPRO_DIRECTML_VERSION}")
        if(NOT EXISTS "${CUTPRO_DML_ROOT}/include/DirectML.h")
            message(STATUS "Downloading Microsoft.AI.DirectML ${CUTPRO_DIRECTML_VERSION} (MIT)...")
            file(DOWNLOAD "${CUTPRO_DIRECTML_URL}" "${_dml_archive}"
                EXPECTED_HASH "SHA256=${CUTPRO_DIRECTML_SHA256}"
                TLS_VERIFY ON
            )
            file(ARCHIVE_EXTRACT INPUT "${_dml_archive}" DESTINATION "${CUTPRO_DML_ROOT}")
        endif()
    endif()

    set(CUTPRO_ORT_INCLUDE_DIR "${CUTPRO_ORT_ROOT}/build/native/include")
    set(CUTPRO_DML_INCLUDE_DIR "${CUTPRO_DML_ROOT}/include")
    set(CUTPRO_ORT_IMPORT_LIB  "${CUTPRO_ORT_ROOT}/runtimes/win-x64/native/onnxruntime.lib")
    set(CUTPRO_DML_IMPORT_LIB  "${CUTPRO_DML_ROOT}/bin/x64-win/DirectML.lib")

    set(CUTPRO_ONNXRUNTIME_RUNTIME_DLLS
        "${CUTPRO_ORT_ROOT}/runtimes/win-x64/native/onnxruntime.dll"
        "${CUTPRO_ORT_ROOT}/runtimes/win-x64/native/onnxruntime_providers_shared.dll"
        "${CUTPRO_DML_ROOT}/bin/x64-win/DirectML.dll"
    )

    if(NOT TARGET cutpro::onnxruntime)
        add_library(cutpro_onnxruntime_interface INTERFACE)
        target_include_directories(cutpro_onnxruntime_interface SYSTEM INTERFACE
            "${CUTPRO_ORT_INCLUDE_DIR}"
            "${CUTPRO_DML_INCLUDE_DIR}"
        )
        target_link_libraries(cutpro_onnxruntime_interface INTERFACE
            "${CUTPRO_ORT_IMPORT_LIB}"
            "${CUTPRO_DML_IMPORT_LIB}"
        )
        add_library(cutpro::onnxruntime ALIAS cutpro_onnxruntime_interface)
    endif()

    install(FILES ${CUTPRO_ONNXRUNTIME_RUNTIME_DLLS} DESTINATION .)
endif()

function(cutpro_deploy_onnxruntime_dlls target_name)
    if(WIN32 AND CUTPRO_ONNXRUNTIME_RUNTIME_DLLS)
        add_custom_command(TARGET ${target_name} POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                ${CUTPRO_ONNXRUNTIME_RUNTIME_DLLS}
                "$<TARGET_FILE_DIR:${target_name}>"
            COMMENT "Deploying ONNX Runtime + DirectML runtime DLLs for ${target_name}"
            VERBATIM
        )
    endif()
endfunction()
