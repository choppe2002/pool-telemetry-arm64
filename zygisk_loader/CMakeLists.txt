# zygisk_loader/CMakeLists.txt
# CMake 3.22+ | Android NDK r25+ | arm64-v8a | C++20 | Zygisk v5 loader module
cmake_minimum_required(VERSION 3.22.1)
project(zygisk_pool_loader LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_ANDROID_ARCH_ABI STREQUAL "arm64-v8a" AND ANDROID)
    message(FATAL_ERROR "This Zygisk module targets arm64-v8a exclusively. Configure with -DANDROID_ABI=arm64-v8a.")
endif()

add_library(zygisk_arm64 SHARED
    src/zygisk_module.cpp
    src/elf_loader.cpp
    src/ipc_channel.cpp
)

set_target_properties(zygisk_arm64 PROPERTIES
    PREFIX ""
    OUTPUT_NAME "arm64-v8a"
)

target_include_directories(zygisk_arm64 PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_compile_options(zygisk_arm64 PRIVATE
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

target_link_options(zygisk_arm64 PRIVATE
    -Wl,--gc-sections
    -Wl,--exclude-libs,ALL
    -Wl,-z,max-page-size=16384
)

find_library(LOG_LIB log)

target_link_libraries(zygisk_arm64 PRIVATE
    ${LOG_LIB}
    dl
)
