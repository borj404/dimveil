# SPDX-License-Identifier: Apache-2.0
# Copyright 2026 borj404

cmake_minimum_required(VERSION 3.16)
project(dimveil C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    add_compile_options(-Wall -Wextra -Wpedantic)
    set(CMAKE_C_FLAGS_RELEASE "-O3 -DNDEBUG -fomit-frame-pointer -flto -ffast-math")
    set(CMAKE_C_FLAGS_DEBUG "-O0 -g")
    set(CMAKE_EXE_LINKER_FLAGS_RELEASE "-flto")

    if(NOT CMAKE_CROSSCOMPILING)
        set(CMAKE_C_FLAGS_RELEASE "${CMAKE_C_FLAGS_RELEASE} -march=native -mtune=native")
    endif()
endif()

include(CheckCCompilerFlag)
check_c_compiler_flag("-msse2" HAS_SSE2)
check_c_compiler_flag("-mssse3" HAS_SSSE3)

find_package(PkgConfig REQUIRED)
pkg_check_modules(SDL2 REQUIRED sdl2)

option(ENABLE_SEGMENTATION "Enable human segmentation with ONNX Runtime" ON)

if(ENABLE_SEGMENTATION)
    find_library(ONNXRUNTIME_LIB onnxruntime
            HINTS /usr/local/lib /usr/lib
    )

    find_path(ONNXRUNTIME_INCLUDE onnxruntime_c_api.h
            HINTS
            /usr/local/include/onnxruntime
            /usr/local/include
            /usr/include
            PATH_SUFFIXES
            onnxruntime/core/session
            onnxruntime
    )

    if(NOT ONNXRUNTIME_LIB OR NOT ONNXRUNTIME_INCLUDE)
        set(ENABLE_SEGMENTATION OFF)
        message(STATUS "ONNX Runtime: Not found (install libonnxruntime-dev or run install.sh)")
        if(ONNXRUNTIME_LIB)
            message(STATUS "  Library found: ${ONNXRUNTIME_LIB}")
        endif()
        if(ONNXRUNTIME_INCLUDE)
            message(STATUS "  Include found: ${ONNXRUNTIME_INCLUDE}")
        endif()
    else()
        message(STATUS "ONNX Runtime library: ${ONNXRUNTIME_LIB}")
        message(STATUS "ONNX Runtime include: ${ONNXRUNTIME_INCLUDE}")
    endif()
endif()

set(SOURCES
        src/main.c
        src/cam_input.c
        src/cam_output.c
        src/glyphs.c
        src/pixel_convert.c
        src/preview.c
        src/segmentation.c
)

add_executable(${PROJECT_NAME} ${SOURCES})

target_include_directories(${PROJECT_NAME} PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/include
        ${SDL2_INCLUDE_DIRS}
)

target_link_libraries(${PROJECT_NAME} PRIVATE m ${SDL2_LIBRARIES})

target_compile_definitions(${PROJECT_NAME} PRIVATE _POSIX_C_SOURCE=200809L)

if(HAS_SSE2)
    target_compile_definitions(${PROJECT_NAME} PRIVATE HAVE_SSE2)
endif()
if(HAS_SSSE3)
    target_compile_definitions(${PROJECT_NAME} PRIVATE HAVE_SSSE3)
endif()

if(ENABLE_SEGMENTATION)
    target_include_directories(${PROJECT_NAME} SYSTEM PRIVATE ${ONNXRUNTIME_INCLUDE})
    target_link_libraries(${PROJECT_NAME} PRIVATE ${ONNXRUNTIME_LIB})
    target_compile_definitions(${PROJECT_NAME} PRIVATE
            HAS_SEGMENTATION
            DEFAULT_MODEL_PATH="/usr/local/share/dimveil/selfie_segmenter.onnx"
    )
endif()

install(TARGETS ${PROJECT_NAME} DESTINATION bin)
install(PROGRAMS reload_vcam.sh DESTINATION bin RENAME dimveil-reload-vcam)

message(STATUS "Build: ${CMAKE_BUILD_TYPE} | Segmentation: ${ENABLE_SEGMENTATION} | SSE2: ${HAS_SSE2} | SSSE3: ${HAS_SSSE3}")
