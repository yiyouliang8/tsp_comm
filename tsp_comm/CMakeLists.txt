cmake_minimum_required(VERSION 3.15)
project(MapConfigDownloader CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

# 默认目标架构为 x64
if(NOT DEFINED TARGET_ARCH)
    set(TARGET_ARCH x64)
endif()
message(STATUS "Target architecture: ${TARGET_ARCH}")

# -----------------------------
# 交叉编译工具链（仅 ARM64）
# -----------------------------
if(TARGET_ARCH STREQUAL "arm64")
    # 确保 ME_SDK 已设置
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

    # SDK 内 include/link 目录（Hobot / minieye）
    include_directories(${SYSROOT_HOBOT_SDK_INCLUDE_DIR} ${SYSROOT_MINIEYE_SDK_INCLUDE_DIR} ${MINIEYE_SDK_INCLUDE_DIR})
    link_directories(${SYSROOT_HOBOT_SDK_LIBRARY} ${SYSROOT_MINIEYE_SDK_LIBRARY} ${MINIEYE_SDK_LIBRARY})
endif()

# -----------------------------
# 查找 Python
# -----------------------------
if(TARGET_ARCH STREQUAL "x64")
    find_package(Python3 COMPONENTS Development REQUIRED)
    set(PYTHON_INCLUDE_DIR ${Python3_INCLUDE_DIRS})
    set(PYTHON_LIBRARY ${Python3_LIBRARIES})
elseif(TARGET_ARCH STREQUAL "arm64")
    # ARM64 使用固定的 sdk-aarch64-linux-gnu 目录
    set(PYTHON_INCLUDE_DIR ${CMAKE_SOURCE_DIR}/sdk-aarch64-linux-gnu/include/python3.11)
    set(PYTHON_LIBRARY ${CMAKE_SOURCE_DIR}/sdk-aarch64-linux-gnu/lib/libpython3.11.so.1.0)
endif()
message(STATUS "Python include: ${PYTHON_INCLUDE_DIR}")
message(STATUS "Python lib: ${PYTHON_LIBRARY}")

# -----------------------------
# 查找 pybind11
# -----------------------------
if(TARGET_ARCH STREQUAL "arm64")
    set(PYBIND11_INCLUDE_DIR ${CMAKE_SOURCE_DIR}/sdk-aarch64-linux-gnu/include/pybind11/pybind11/include)
else()
    find_path(PYBIND11_INCLUDE_DIR pybind11/pybind11.h)
endif()
if(NOT PYBIND11_INCLUDE_DIR)
    message(FATAL_ERROR "Please set PYBIND11_INCLUDE_DIR to your pybind11 include path")
endif()
message(STATUS "Pybind11 include: ${PYBIND11_INCLUDE_DIR}")

# -----------------------------
# 动态库
# -----------------------------
include_directories(${PYTHON_INCLUDE_DIR} ${PYBIND11_INCLUDE_DIR})
add_library(map_config_downloader SHARED map_config_file_downloader.cc)
target_link_libraries(map_config_downloader PUBLIC ${PYTHON_LIBRARY} pthread)
target_compile_options(map_config_downloader PRIVATE -Wno-attributes)

# -----------------------------
# 测试程序
# -----------------------------
add_executable(test_downloader test_downloader.cc)
target_link_libraries(test_downloader PRIVATE map_config_downloader ${PYTHON_LIBRARY})

if(TARGET_ARCH STREQUAL "arm64")
    target_compile_options(test_downloader PRIVATE -fPIE)
    set_target_properties(test_downloader PROPERTIES LINK_FLAGS "-pie")
endif()
