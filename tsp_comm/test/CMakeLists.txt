cmake_minimum_required(VERSION 3.15)
project(tsp_comm CXX)

set(CMAKE_BUILD_TYPE Debug)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_VERBOSE_MAKEFILE ON)

# 默认目标架构为 x64
if(NOT DEFINED TARGET_ARCH)
    set(TARGET_ARCH arm64)
endif()
message(STATUS "Target architecture: ${TARGET_ARCH}")

# 必须先执行 source ../J6M_SDK/D4L_build_202509252140_9581b48d/make/env.sh
set(ME_SDK $ENV{SDKDIR})
message("ME_SDK : ${ME_SDK}")

set(PYTHON_LIBRARY  ${CMAKE_SOURCE_DIR}/lib/libpython3.11.so.1.0)

# -----------------------------
# 交叉编译工具链（仅 ARM64）
# -----------------------------
if(TARGET_ARCH STREQUAL "arm64")
    if(NOT DEFINED ME_SDK)
        message(FATAL_ERROR "Please set -DME_SDK=/path/to/J6M_SDK when building for ARM64")
    endif()

    include(${ME_SDK}/make/toolchain.cmake)

    set(CMAKE_SYSTEM_NAME Linux)
    set(CMAKE_SYSTEM_PROCESSOR aarch64)
    set(CMAKE_C_COMPILER ${TOOLCHAIN_PATH}/aarch64-none-linux-gnu-gcc)
    set(CMAKE_CXX_COMPILER ${TOOLCHAIN_PATH}/aarch64-none-linux-gnu-g++)
    set(CMAKE_SYSROOT ${SYSROOT})
    set(CMAKE_FIND_ROOT_PATH ${SYSROOT})

    # SDK 内 include/link 目录
    include_directories(${SYSROOT_HOBOT_SDK_INCLUDE_DIR} ${SYSROOT_MINIEYE_SDK_INCLUDE_DIR} ${MINIEYE_SDK_INCLUDE_DIR})
    link_directories(${SYSROOT_HOBOT_SDK_LIBRARY} ${SYSROOT_MINIEYE_SDK_LIBRARY} ${MINIEYE_SDK_LIBRARY})
endif()

link_directories(${CMAKE_SOURCE_DIR}/lib)
add_executable(callibration_para_test
    callibration_para_test.cc
)

target_link_libraries(callibration_para_test
    PRIVATE
    callibration_parameter_upload_download
    minieye_sysinfo
    nnmsg
    pthread
    glog
    ${PYTHON_LIBRARY}
)

