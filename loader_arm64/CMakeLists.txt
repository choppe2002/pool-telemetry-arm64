# loader_arm64/CMakeLists.txt
# CMake 3.22+ | Android NDK r25+ | arm64-v8a | C++20
cmake_minimum_required(VERSION 3.22.1)
project(pool_telemetry LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_ANDROID_ARCH_ABI STREQUAL "arm64-v8a" AND ANDROID)
    message(FATAL_ERROR "This native module targets arm64-v8a exclusively. Configure with -DANDROID_ABI=arm64-v8a.")
endif()

add_library(pool_telemetry SHARED
    src/entry.cpp
    src/memory_map.cpp
    src/offsets.cpp
    src/physics_sim.cpp
    src/hook_engine.cpp
    src/input_hook.cpp
    src/overlay_menu.cpp
    src/gl_overlay.cpp
)

target_include_directories(pool_telemetry PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_compile_options(pool_telemetry PRIVATE
    -O3
    -fvisibility=hidden
    -fvisibility-inlines-hidden
    -fno-rtti
    -ffunction-sections
    -fdata-sections
    -Wall
    -Wextra
    -Wno-unused-parameter
)

target_link_options(pool_telemetry PRIVATE
    -Wl,--gc-sections
    -Wl,--exclude-libs,ALL
    -Wl,-z,max-page-size=16384
)

find_library(LOG_LIB log)
find_library(ANDROID_LIB android)
find_library(EGL_LIB EGL)
find_library(GLESV2_LIB GLESv2)

target_link_libraries(pool_telemetry PRIVATE
    ${LOG_LIB}
    ${ANDROID_LIB}
    ${EGL_LIB}
    ${GLESV2_LIB}
    dl
)
