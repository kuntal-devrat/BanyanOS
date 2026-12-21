cmake_minimum_required(VERSION 3.22.1)

project("banyan_runtime" VERSION 0.4.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

# Disk images are far bigger than 2 GB, so off_t must be 64 bit on 32 bit ABIs too
add_compile_definitions(_FILE_OFFSET_BITS=64)

if(CMAKE_BUILD_TYPE STREQUAL "Debug")
    add_compile_options(
        -Wall -Wextra -Wpedantic -Wshadow
        -Wno-unused-parameter
        -Wno-gnu-zero-variadic-macro-arguments
        -fstack-protector-strong
        -DVINE_DEBUG=1
    )
else()
    add_compile_options(
        -Wall -Wextra
        -Wno-unused-parameter
        -O2
        -fstack-protector-strong
    )
endif()

if(ANDROID_PLATFORM_LEVEL LESS 26)
    message(FATAL_ERROR
        "BanyanOS requires Android API 26+ (minSdk=26). "
        "Current ANDROID_PLATFORM_LEVEL=${ANDROID_PLATFORM_LEVEL}")
endif()

find_library(log-lib log)
find_library(android-lib android)
find_library(z-lib z)
find_library(egl-lib EGL)
find_library(gles-lib GLESv2)

# Core native library for Banyan Engine: host probing and display decoding
add_library(vine_core STATIC
    utils/vine_utils.cpp
    diagnostics/host_probe.cpp
    display/pixel_convert.cpp
    display/vinefb_reader.cpp
)
target_include_directories(vine_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(vine_core PUBLIC ${log-lib} ${z-lib})
# Pixel conversion is hot: use -O3 and enable NEON on arm64
if(CMAKE_ANDROID_ARCH_ABI STREQUAL "arm64-v8a")
    set_source_files_properties(display/pixel_convert.cpp PROPERTIES COMPILE_FLAGS "-O3 -march=armv8-a+simd")
elseif(CMAKE_ANDROID_ARCH_ABI STREQUAL "armeabi-v7a")
    set_source_files_properties(display/pixel_convert.cpp PROPERTIES COMPILE_FLAGS "-O3 -mfpu=neon -mfloat-abi=softfp")
endif()

# Loaded into the app process: device probing, display bridge, Vulkan/GLES presenters
add_library(vine_runtime SHARED
    vine_runtime.cpp
    link/link_bridge.cpp
    display/display_bridge.cpp
    display/presenter.cpp
    display/software_presenter.cpp
    display/gles_presenter.cpp
    display/vulkan_presenter.cpp
)
target_link_libraries(vine_runtime PRIVATE vine_core ${android-lib} ${egl-lib} ${gles-lib} ${CMAKE_DL_LIBS})
target_link_options(vine_runtime PRIVATE -Wl,-z,max-page-size=16384)
# Hot display paths get -O3
if(CMAKE_BUILD_TYPE STREQUAL "Release" OR CMAKE_BUILD_TYPE STREQUAL "")
    set_source_files_properties(
        display/display_bridge.cpp
        display/gles_presenter.cpp
        display/vulkan_presenter.cpp
        display/vinefb_reader.cpp
        PROPERTIES COMPILE_FLAGS "-O3"
    )
endif()

# Banyan Engine rootless userland core (in-process seccomp trap gate + ELF loader + VFS)
if(CMAKE_ANDROID_ARCH_ABI STREQUAL "arm64-v8a" OR CMAKE_ANDROID_ARCH_ABI STREQUAL "x86_64")
    set_source_files_properties(userland/gate.c userland/loader.c userland/vfs.c PROPERTIES COMPILE_OPTIONS "-fno-stack-protector")
    add_executable(vine_uprobe userland/gate.c userland/loader.c userland/vfs.c userland/probe_main.c)
    add_executable(vine_urun userland/gate.c userland/loader.c userland/vfs.c userland/urun_main.cpp)
    target_link_libraries(vine_urun PRIVATE ${log-lib})
    set_source_files_properties(userland/urun_main.cpp PROPERTIES COMPILE_OPTIONS "-fno-stack-protector")
    foreach(userland_exe vine_uprobe vine_urun)
        target_link_options(${userland_exe} PRIVATE -pie -Wl,-z,max-page-size=16384)
        set_target_properties(${userland_exe} PROPERTIES PREFIX "lib" SUFFIX ".so" OUTPUT_NAME "${userland_exe}")
        if(CMAKE_LIBRARY_OUTPUT_DIRECTORY)
            set_target_properties(${userland_exe} PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_LIBRARY_OUTPUT_DIRECTORY}")
        endif()
    endforeach()
endif()

add_library(vine_ashmem SHARED shim/ashmem_shim.c)
set_target_properties(vine_ashmem PROPERTIES C_VISIBILITY_PRESET hidden)
target_link_options(vine_ashmem PRIVATE -Wl,-z,max-page-size=16384)

if(CMAKE_ANDROID_ARCH_ABI STREQUAL "arm64-v8a")
    target_compile_definitions(vine_core PUBLIC VINE_HOST_ARM64=1)
elseif(CMAKE_ANDROID_ARCH_ABI STREQUAL "armeabi-v7a")
    target_compile_definitions(vine_core PUBLIC VINE_HOST_ARM32=1)
elseif(CMAKE_ANDROID_ARCH_ABI STREQUAL "x86_64")
    target_compile_definitions(vine_core PUBLIC VINE_HOST_X86_64=1)
elseif(CMAKE_ANDROID_ARCH_ABI STREQUAL "x86")
    target_compile_definitions(vine_core PUBLIC VINE_HOST_X86=1)
endif()

option(VINE_BUILD_XLATE "Build cross-ABI translator experiments (host tests)" OFF)
if(VINE_BUILD_XLATE)
    file(GLOB VINE_XLATE_CORE_SOURCES CONFIGURE_DEPENDS xlate/core/*.cpp xlate/a32/*.cpp)
    add_library(vine_xlate STATIC ${VINE_XLATE_CORE_SOURCES})
    target_include_directories(vine_xlate PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/xlate/core ${CMAKE_CURRENT_SOURCE_DIR}/xlate/a32)
    target_compile_features(vine_xlate PUBLIC cxx_std_17)
    find_package(Threads REQUIRED)
    target_link_libraries(vine_xlate PUBLIC Threads::Threads)
    add_executable(vinex xlate/runner/vinex_run.cpp)
    target_link_libraries(vinex PRIVATE vine_xlate)
endif()

message(STATUS "BanyanOS native: ABI=${CMAKE_ANDROID_ARCH_ABI} API=${ANDROID_PLATFORM_LEVEL} BUILD=${CMAKE_BUILD_TYPE}")
