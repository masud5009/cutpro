include_guard(GLOBAL)

# Enforce Visual Studio 2022 (MSVC 19.30+) minimum when building with MSVC
if(MSVC AND MSVC_VERSION LESS 1930)
    message(FATAL_ERROR
        "CutPro requires Visual Studio 2022 (MSVC 19.30+) for C++20 std::atomic<std::shared_ptr<T>> "
        "and full /std:c++20 support. Detected MSVC_VERSION=${MSVC_VERSION}.")
endif()

function(cutpro_set_project_warnings target_name)
    if(MSVC)
        target_compile_options(${target_name} PRIVATE
            /W4
            /permissive-
            /utf-8
            /Zc:__cplusplus
            /Zc:preprocessor
            /EHsc
        )
        target_compile_definitions(${target_name} PRIVATE
            NOMINMAX
            WIN32_LEAN_AND_MEAN
            UNICODE
            _UNICODE
        )
    elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
        target_compile_options(${target_name} PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Wconversion
            -Wsign-conversion
        )
    endif()
endfunction()
