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
# 设置交叉编译工具链（可选）
# -----------------------------
if(TARGET_ARCH STREQUAL "arm64")
    set(CMAKE_C_COMPILER /disk/yyl/yyl_work/J6M_SDK/D4L_build_202509252140_9581b48d/arm-gnu-toolchain-12.2.rel1-x86_64-aarch64-none-linux-gnu/bin/aarch64-none-linux-gnu-gcc)
    set(CMAKE_CXX_COMPILER /disk/yyl/yyl_work/J6M_SDK/D4L_build_202509252140_9581b48d/arm-gnu-toolchain-12.2.rel1-x86_64-aarch64-none-linux-gnu/bin/aarch64-none-linux-gnu-g++)
    
    # 指定 sysroot
    set(CMAKE_SYSROOT /disk/yyl/yyl_work/J6M_SDK/D4L_build_202509252140_9581b48d/sysroots)
    set(CMAKE_FIND_ROOT_PATH ${CMAKE_SYSROOT})
    
    # 强制链接器搜索 sysroot lib
    link_directories(${CMAKE_SYSROOT}/usr/lib)
    include_directories(${CMAKE_SYSROOT}/usr/include)
endif()

# -----------------------------
# 查找 Python
# -----------------------------
if(TARGET_ARCH STREQUAL "x64")
    find_package(Python3 COMPONENTS Development REQUIRED)
    set(PYTHON_INCLUDE_DIR ${Python3_INCLUDE_DIRS})
    set(PYTHON_LIBRARY ${Python3_LIBRARIES})
elseif(TARGET_ARCH STREQUAL "arm64")
    # ARM64 路径，可根据实际安装位置修改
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
# 目标：动态库
# -----------------------------
include_directories(${PYTHON_INCLUDE_DIR} ${PYBIND11_INCLUDE_DIR})
add_library(map_config_downloader SHARED map_config_file_downloader.cc)
target_link_libraries(map_config_downloader PUBLIC ${PYTHON_LIBRARY} pthread)
target_compile_options(map_config_downloader PRIVATE -Wno-attributes)

# -----------------------------
# 目标：测试程序
# -----------------------------
add_executable(test_downloader test_downloader.cc)
target_link_libraries(test_downloader PRIVATE map_config_downloader ${PYTHON_LIBRARY})

if(TARGET_ARCH STREQUAL "arm64")
    target_compile_options(test_downloader PRIVATE -fPIE)
    set_target_properties(test_downloader PROPERTIES LINK_FLAGS "-pie")
endif()
